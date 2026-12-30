// Mandos virtuales de la consola. Adaptado de PhantomCtrl (KazekiKitten y su continuación para
// Switch Lite): el servicio HDLS crea mandos que los juegos ven como si estuvieran emparejados.
//
// En cuanto hay un segundo mando, los juegos dejan de atender a los controles integrados. Por eso
// en modo portátil se crean dos: uno que copia esos controles (jugador 1) y el del móvil (jugador 2).
// Cuándo se conecta y se recupera cada uno lo decide pads.c.
#include "platform.h"

#include <string.h>
#include <switch.h>

#define PERIOD_NS           5000000ULL
#define CHECK_EVERY         20     // Envíos entre comprobaciones de que sigue conectado: 100 ms
#define ATTACH_WAIT_MS      500
#define WATCH_MS            250
#define STALE_MS            250
#define CONTROLLER_APPLET   0x0100000000001003ULL  // «Cambiar modo de sujeción», también cuando la abre un juego

// Entre el hilo principal, que pide y consulta, y el de los mandos.
static Mutex g_lock;
static u32 g_wanted;       // 0 = sin mandos; cada petición de crearlos usa un número nuevo
static LcPadPhase g_phase;
static Result g_error;
static LcPad g_phone;

// Solo del hilo de los mandos.
static HiddbgHdlsHandle g_handles[NUM_PADS];
static u32 g_sends[NUM_PADS];
static HiddbgHdlsSessionId g_session;
static bool g_can_watch;
static u8 g_work_buffer[0x1000] __attribute__((aligned(0x1000)));

static Thread g_thread;
static bool g_thread_ready;
static u8 g_stack[0x4000] __attribute__((aligned(0x1000)));

// Solo se inicia si alguien pide jugar: quien solo mira no toca los mandos de la consola.
static Result init_services(void) {
    static bool hid_ready, debug_ready, buffer_ready;
    Result rc = 0;
    if (hosversionBefore(7, 0, 0))
        return MAKERESULT(Module_Libnx, LibnxError_IncompatSysVer);
    if (!hid_ready) {
        if (R_FAILED(rc = hidInitialize()))
            return rc;
        hidInitializeNpad();
        // Todos los números de jugador y tipos de mando, para que el sistema no descarte ninguno por nuestra culpa.
        const HidNpadIdType ids[] = { HidNpadIdType_No1, HidNpadIdType_No2, HidNpadIdType_No3, HidNpadIdType_No4,
            HidNpadIdType_No5, HidNpadIdType_No6, HidNpadIdType_No7, HidNpadIdType_No8, HidNpadIdType_Handheld };
        if (R_FAILED(rc = hidSetSupportedNpadIdType(ids, sizeof(ids) / sizeof(ids[0]))) ||
            R_FAILED(rc = hidSetSupportedNpadStyleSet(HidNpadStyleSet_NpadStandard | HidNpadStyleTag_NpadSystemExt)))
            return rc;
        Result watch = pmdmntInitialize();
        g_can_watch = R_SUCCEEDED(watch);
        if (!g_can_watch)
            plat_log("no se puede vigilar la pantalla de mandos: 0x%x", watch);
        hid_ready = true;
    }
    if (!debug_ready && R_FAILED(rc = hiddbgInitialize()))
        return rc;
    debug_ready = true;
    if (!buffer_ready && R_FAILED(rc = hiddbgAttachHdlsWorkBuffer(&g_session, g_work_buffer, sizeof(g_work_buffer))))
        return rc;
    buffer_ready = true;
    return 0;
}

static bool attach(int pad, uint32_t *error) {
    const u32 body = pad == PAD_LITE ? 0xFF2D2D2D : 0xFF2B00E4;
    const HiddbgHdlsDeviceInfo info = {
        .deviceType         = HidDeviceType_FullKey15,  // Mando Pro
        .npadInterfaceType  = HidNpadInterfaceType_Bluetooth,
        .singleColorBody    = body,
        .singleColorButtons = 0xFFE6E6E6,
        .colorLeftGrip      = body,
        .colorRightGrip     = body,
    };
    *error = hiddbgAttachHdlsVirtualDevice(&g_handles[pad], &info);
    if (R_FAILED(*error))
        return false;
    bool attached = false;
    for (int waited = 0; waited < ATTACH_WAIT_MS && !attached; waited += 20) {
        plat_sleep_ms(20);
        if (R_FAILED(hiddbgIsHdlsVirtualDeviceAttached(g_session, g_handles[pad], &attached)))
            attached = false;
    }
    return true;
}

static void detach(int pad) {
    hiddbgDetachHdlsVirtualDevice(g_handles[pad]);
}

// HOME y captura usan los mismos bits que dos direcciones del stick: LC_BUTTONS_MASK las quita.
static bool send(int pad, const LcPad *state, uint32_t *error) {
    const HiddbgHdlsState hdls = {
        .battery_level  = 4,
        .flags          = BIT(0),
        .buttons        = state->buttons & LC_BUTTONS_MASK,
        .analog_stick_l = { state->lx, state->ly },
        .analog_stick_r = { state->rx, state->ry },
    };
    *error = hiddbgSetHdlsState(g_handles[pad], &hdls);
    if (R_FAILED(*error))
        return false;
    bool attached = true;
    if (++g_sends[pad] % CHECK_EVERY == 0 &&
        R_FAILED(hiddbgIsHdlsVirtualDeviceAttached(g_session, g_handles[pad], &attached)))
        attached = true;  // No se pudo preguntar: no es motivo para quitarlo.
    return attached;
}

static const PadHardware g_hardware = { attach, detach, send };

static bool read_lite(LcPad *out) {
    static u64 last_sample;
    static u32 last_ms;
    HidNpadHandheldState state;
    *out = (LcPad){0};
    if (!hidGetNpadStatesHandheld(HidNpadIdType_Handheld, &state, 1))
        return false;
    u32 now = plat_now_ms();
    if (state.sampling_number != last_sample) {
        last_sample = state.sampling_number;
        last_ms = now;
    } else if (now - last_ms > STALE_MS) {
        return false;  // Lecturas paradas: repetir la última dejaría un botón pulsado para siempre.
    }
    *out = (LcPad){ (u32)state.buttons & LC_BUTTONS_MASK, (s16)state.analog_stick_l.x, (s16)state.analog_stick_l.y,
                    (s16)state.analog_stick_r.x, (s16)state.analog_stick_r.y };
    return (state.attributes & HidNpadAttribute_IsConnected) || hidGetNpadStyleSet(HidNpadIdType_Handheld);
}

static PadConsole look_at_console(LcPad *lite) {
    static u32 last_ms, seen[6];
    static bool choosing;
    PadConsole console = { .lite = read_lite(lite) };
    u32 current[6] = { console.lite, hidGetNpadStyleSet(HidNpadIdType_Handheld) };
    for (int i = 0; i < 8; i++) {
        u32 style = hidGetNpadStyleSet((HidNpadIdType)(HidNpadIdType_No1 + i));
        console.controllers += style != 0;
        if (i < 4)
            current[2 + i] = style;
    }
    u32 now = plat_now_ms();
    if (now - last_ms >= WATCH_MS) {
        last_ms = now;
        u64 pid;
        choosing = g_can_watch && R_SUCCEEDED(pmdmntGetProcessId(&pid, CONTROLLER_APPLET));
        if (memcmp(seen, current, sizeof(seen))) {
            memcpy(seen, current, sizeof(seen));
            plat_log("la consola ve: integrados=%x/%x j1=%x j2=%x j3=%x j4=%x",
                     seen[0], seen[1], seen[2], seen[3], seen[4], seen[5]);
        }
    }
    console.choosing = choosing;
    return console;
}

static void publish(u32 request, LcPadPhase phase, Result error) {
    mutexLock(&g_lock);
    if (g_wanted == request) {
        g_phase = phase;
        g_error = error;
    }
    mutexUnlock(&g_lock);
}

static Result open_pads(Pads *pads) {
    Result rc = init_services();
    if (R_FAILED(rc))
        return rc;
    // Recién iniciado, el servicio tarda un poco en dar la primera lectura. Se espera para que
    // los controles de la consola lleguen antes que el móvil y sean el jugador 1.
    LcPad lite;
    for (int waited = 0; waited < 1000 && !read_lite(&lite); waited += 20)
        plat_sleep_ms(20);
    pads_start(pads, &g_hardware);
    return 0;
}

static void pad_thread(void *arg) {
    (void)arg;
    static Pads pads;
    u32 opened = 0;
    bool active = false;
    for (;;) {
        mutexLock(&g_lock);
        u32 wanted = g_wanted;
        LcPad states[NUM_PADS] = { [PAD_PHONE] = g_phone };
        mutexUnlock(&g_lock);

        if (wanted != opened) {
            if (active)
                pads_stop(&pads);
            opened = wanted;
            Result rc = wanted ? open_pads(&pads) : 0;
            active = wanted && R_SUCCEEDED(rc);
            if (R_FAILED(rc)) {
                plat_log("mandos no disponibles: 0x%x", rc);
                publish(wanted, LcPadFailed, rc);
            }
        }
        if (!active) {
            plat_sleep_ms(50);
            continue;
        }

        uint32_t error;
        PadConsole console = look_at_console(&states[PAD_LITE]);
        LcPadPhase phase = pads_update(&pads, states, &console, plat_now_ms(), &error);
        publish(opened, phase, error);
        if (phase == LcPadFailed) {
            pads_stop(&pads);
            active = false;
        }
        svcSleepThread(PERIOD_NS);
    }
}

static Result start_thread(void) {
    if (g_thread_ready)
        return 0;
    Result rc = threadCreate(&g_thread, pad_thread, NULL, g_stack, sizeof(g_stack), 0x2B, 3);
    if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&g_thread)))
        threadClose(&g_thread);
    g_thread_ready = R_SUCCEEDED(rc);
    return rc;
}

void plat_pad_open(void) {
    static u32 requests;
    Result rc = start_thread();
    mutexLock(&g_lock);
    if (R_FAILED(rc)) {
        g_phase = LcPadFailed;
        g_error = rc;
    } else if (g_phase == LcPadOff || g_phase == LcPadFailed) {
        g_phase = LcPadStarting;
        g_error = 0;
        g_wanted = ++requests;
    }
    mutexUnlock(&g_lock);
}

void plat_pad_close(void) {
    mutexLock(&g_lock);
    g_wanted = 0;
    g_phase = LcPadOff;
    mutexUnlock(&g_lock);
}

LcPadPhase plat_pad_phase(uint32_t *error) {
    mutexLock(&g_lock);
    LcPadPhase phase = g_phase;
    *error = g_error;
    mutexUnlock(&g_lock);
    return phase;
}

void plat_pad_set(const LcPad *pad) {
    mutexLock(&g_lock);
    g_phone = *pad;
    mutexUnlock(&g_lock);
}
