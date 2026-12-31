#include "capture_nx.h"

#include <stdatomic.h>
#include <string.h>

#include "enc_rate.h"
#include "platform.h"
#include "screen_hw.h"

#define BITRATE        12000000
#define KEY_EVERY      240         // Fotogramas: 4 s. Con 15 s, a un móvil que pierde uno se le queda la imagen parada mucho rato
#define KEY_GAP        20          // Entre dos pedidos por los receptores
#define CAPTURE_NS     100000000   // Suele tardar 16 ms
#define CAPTURE_TRIES  5           // Medio segundo; después, capturas en JPEG
#define VSYNC_NS       50000000
#define MAX_FAILURES   10
#define FRAMES         3
#define FRAME_WAIT_NS  100000000
#define SAME_BITS      4000
#define STALL_US       300000      // Un trabajo del chip tarda 3 ms

// Con lo que trae la biblioteca se reservarían 8 MB solo para hablar con el chip.
u32 __nx_nv_transfermem_size = 0x100000;

static struct {
    bool open, nv, display, vsync;
    HwEngine enc, vic;
    HwEncoder encoder;
    HwConverter converter;
    HwScreen screen;
    ViDisplay vi;
    Event changed;       // La pantalla acaba de cambiar
    EncRate rate;
    u32 index, idr_id, failures;
    bool key;            // El próximo tiene que ser clave
} g_own;

// Un hilo captura y convierte, y el de vídeo codifica: así un fotograma lento no hace perder el siguiente cambio de pantalla.
static struct {
    Thread thread;
    bool running;
    atomic_bool stop;
    Mutex lock;
    CondVar ready;
    struct { HwBuffer image; u64 at_us; u32 capture_us, convert_us; } frames[FRAMES];
    u32 first, count;    // Listos para codificar. El primero sigue ocupado mientras se codifica.
    u32 lost;
    Result broken;       // El hilo terminó por este error
} g_screen;
static u8 g_stack[0x4000] __attribute__((aligned(0x1000)));

static atomic_uint g_kbps;   // La calidad de ahora, para enseñarla
static atomic_uint g_limit;  // Bits por segundo, 0 para el normal
static atomic_bool g_key_wanted, g_congested;

static struct { u32 frames, period, capture, convert, encode, longest, lost, same; u64 since; } g_times;

static atomic_bool g_troubled;  // Falla y se reintenta: solo se anota la primera vez.
static Mutex g_trying;          // Un reintento o una captura en JPEG, no los dos a la vez
// La consola conecta la memoria de la pantalla a la captura ella misma, y no lo hace al encenderse: hasta entonces rechaza las
// capturas en el acto. No hay que conectarla desde aquí: las tres veces que se hizo en una consola real, la captura acabó
// atascada hasta reiniciar.
#define REFUSED_US 20000
static atomic_bool g_unready;
static atomic_uint g_gap_us;    // El mayor hueco entre dos imágenes desde la última vez que se preguntó
static u64 g_last_at_us;
static bool g_lost;             // El chip no contestó nunca. Ya no se toca nada hasta reiniciar.

// En el servicio de captura solo cabe un programa además de la consola. Se coge cuando alguien mira y no se suelta hasta que
// se va el último: en una consola real, al soltarlo entre dos intentos se lo quedó otro (Remote Play) y no lo devolvió.
static bool g_service;

static Result take_service(void) {
    static bool told;
    if (g_service)
        return 0;
    const Result rc = capsscInitialize();
    g_service = R_SUCCEEDED(rc);
    if (R_FAILED(rc) != told)
        plat_log(told ? "servicio de captura: ya esta libre" : "servicio de captura: lo ocupa otro programa (0x%x)", rc);
    told = R_FAILED(rc);
    return rc;
}

static u32 since_us(u64 start) {
    return (u32)(armTicksToNs(armGetSystemTick() - start) / 1000);
}

static Result capture_screen(u32 *us) {
    const u64 start = armGetSystemTick();
    const Result rc = hw_screen_capture(SCREEN_SLOT, ViLayerStack_Default, CAPTURE_NS);
    *us = since_us(start);
    const bool unready = R_FAILED(rc) && *us < REFUSED_US;
    if (unready != atomic_load(&g_unready))
        plat_log(unready ? "pantalla: la consola aun no la ha preparado (0x%x)" : "pantalla: la consola ya la ha preparado (0x%x)", rc);
    atomic_store(&g_unready, unready);
    return rc;
}

static Result capture_one(u32 at) {
    Result rc = capture_screen(&g_screen.frames[at].capture_us);
    // La hora en que está lista: pedida tarde, espera al cambio siguiente, y la de empezar engañaría a los receptores.
    g_screen.frames[at].at_us = armTicksToNs(armGetSystemTick()) / 1000;
    if (R_SUCCEEDED(rc))
        rc = hw_screen_convert(&g_own.screen, &g_own.converter, &g_own.vic, SCREEN_SLOT, &g_screen.frames[at].image,
                               &g_screen.frames[at].convert_us);
    return rc;
}

static void capture_thread(void *arg) {
    (void)arg;
    u32 failures = 0;
    while (!atomic_load(&g_screen.stop)) {
        // La consola entrega cada captura en un momento fijo del refresco, se pida cuando se pida. El aviso solo sirve para no
        // hacer dos en el mismo; si ya está pendiente no hay que borrarlo: medido, se pierde una imagen de cada dos.
        if (g_own.vsync)
            eventWait(&g_own.changed, VSYNC_NS);
        mutexLock(&g_screen.lock);
        const bool full = g_screen.count == FRAMES;
        const u32 at = (g_screen.first + g_screen.count) % FRAMES;
        g_screen.lost += full;
        mutexUnlock(&g_screen.lock);
        if (full) {
            svcSleepThread(2000000);
            continue;
        }
        const Result rc = capture_one(at);
        if (R_FAILED(rc)) {
            // Al cambiar de juego o al despertar puede fallar alguna suelta.
            if (++failures < CAPTURE_TRIES && !g_own.vic.dead && !atomic_load(&g_unready)) {
                svcSleepThread(5000000);
                continue;
            }
            g_screen.broken = rc;
        }
        failures = 0;
        mutexLock(&g_screen.lock);
        g_screen.count += R_SUCCEEDED(rc);
        condvarWakeOne(&g_screen.ready);
        mutexUnlock(&g_screen.lock);
        if (R_FAILED(rc))
            return;
    }
}

static Result open_nv(void) {
    Result rc = nvInitialize();
    if (R_SUCCEEDED(rc) && R_FAILED(rc = nvMapInit()))
        nvExit();
    if (R_SUCCEEDED(rc) && R_FAILED(rc = nvFenceInit())) {
        nvMapExit();
        nvExit();
    }
    g_own.nv = R_SUCCEEDED(rc);
    return rc;
}

// Sin el aviso de la pantalla también se puede: la propia captura espera al siguiente cambio.
static void open_display(void) {
    if (R_FAILED(viInitialize(ViServiceType_Default)))
        return;
    g_own.display = true;
    Result rc = viOpenDefaultDisplay(&g_own.vi);
    if (R_SUCCEEDED(rc))
        rc = viGetDisplayVsyncEvent(&g_own.vi, &g_own.changed);
    g_own.vsync = R_SUCCEEDED(rc);
    if (R_FAILED(rc))
        plat_log("captura propia: sin aviso de pantalla: 0x%x", rc);
}

static Result open_all(void) {
    const u64 start = armGetSystemTick();
    memset(&g_own, 0, sizeof(g_own));
    memset(&g_screen, 0, sizeof(g_screen));
    g_own.open = true;
    const char *step = "chip";
    Result rc = open_nv();
    if (R_SUCCEEDED(rc)) {
        step = "conversor";
        rc = hw_open(&g_own.vic, "/dev/nvhost-vic", 0x5D);
    }
    if (R_SUCCEEDED(rc)) {
        step = "codificador";
        rc = hw_open(&g_own.enc, "/dev/nvhost-msenc", 0x21);
        if (R_SUCCEEDED(rc))
            rc = hw_encoder_init(&g_own.encoder, &g_own.enc);
    }
    if (R_SUCCEEDED(rc)) {
        step = "memoria";
        for (u32 i = 0; i < FRAMES && R_SUCCEEDED(rc); i++) {
            HwBuffer *image = &g_screen.frames[i].image;
            rc = hw_alloc(image, ENC_NV12_SIZE, true);
            if (R_SUCCEEDED(rc))
                rc = hw_map(&g_own.vic, image, &image->vic);
            if (R_SUCCEEDED(rc))
                rc = hw_map(&g_own.enc, image, &image->enc);
        }
    }
    if (R_SUCCEEDED(rc)) {
        step = "pantalla";
        rc = hw_screen_open(&g_own.screen, &g_own.vic);
    }
    if (R_SUCCEEDED(rc)) {
        step = "hilo";
        open_display();
        rc = threadCreate(&g_screen.thread, capture_thread, NULL, g_stack, sizeof(g_stack), 0x2B, 3);
        if (R_SUCCEEDED(rc) && R_FAILED(rc = threadStart(&g_screen.thread)))
            threadClose(&g_screen.thread);
        g_screen.running = R_SUCCEEDED(rc);
    }
    if (R_FAILED(rc)) {
        if (!g_troubled)
            plat_log("captura propia: no se pudo abrir (%s): 0x%x", step, rc);
        return rc;
    }
    enc_rate_init(&g_own.rate, BITRATE);
    g_own.key = true;
    memset(&g_times, 0, sizeof(g_times));
    g_times.period = 10;
    g_times.since = armGetSystemTick();
    if (!g_troubled)
        plat_log("captura propia: lista en %u ms", since_us(start) / 1000);
    return 0;
}

void own_video_close(void) {
    g_last_at_us = 0;
    if (!g_own.open || g_lost)
        return;
    if (g_screen.running) {
        atomic_store(&g_screen.stop, true);
        threadWaitForExit(&g_screen.thread);
        threadClose(&g_screen.thread);
    }
    if (g_own.nv) {
        hw_screen_close(&g_own.screen, &g_own.vic);
        for (u32 i = 0; i < FRAMES; i++)
            hw_free(&g_screen.frames[i].image, &g_own.enc, &g_own.vic);
        hw_free(&g_own.converter.config, NULL, &g_own.vic);
        hw_encoder_exit(&g_own.encoder, &g_own.enc);
        hw_close(&g_own.enc);
        hw_close(&g_own.vic);
        nvFenceExit();
        nvMapExit();
        nvExit();
    }
    if (g_own.vsync)
        eventClose(&g_own.changed);
    if (g_own.display) {
        viCloseDisplay(&g_own.vi);
        viExit();
    }
    memset(&g_own, 0, sizeof(g_own));
    memset(&g_screen, 0, sizeof(g_screen));
}

void own_video_idle(void) {
    own_video_close();
    if (g_service)
        capsscExit();
    g_service = false;
}

void own_video_request_key(void) {
    atomic_store(&g_key_wanted, true);
}

u32 own_video_kbps(void) {
    return atomic_load(&g_kbps);
}

void own_video_limit(u32 kbps) {
    atomic_store(&g_limit, kbps > BITRATE / 1000 ? BITRATE : kbps * 1000);
}

void own_video_congested(void) {
    atomic_store(&g_congested, true);
}

// Deja en el registro cuánto tarda cada paso: a los 10 s y después cada minuto.
// Una imagen igual a la anterior ocupa casi nada. Con un juego de 60 en movimiento, las repetidas son las que no llegó a dibujar.
static void count_times(u32 capture, u32 convert, u32 encode, u32 bits) {
    const u32 total = capture + convert + encode;
    g_times.frames++;
    g_times.capture += capture;
    g_times.convert += convert;
    g_times.encode += encode;
    g_times.same += bits < SAME_BITS;
    g_times.longest = total > g_times.longest ? total : g_times.longest;
    const u32 elapsed = since_us(g_times.since) / 1000;
    if (elapsed < g_times.period * 1000)
        return;
    plat_log("captura propia: %u img en %u s, %u perdidas, %u repetidas; capturar %u us, convertir %u, codificar %u, max. %u; QP %d, %u kbps",
             g_times.frames, elapsed / 1000, g_screen.lost - g_times.lost, g_times.same, g_times.capture / g_times.frames,
             g_times.convert / g_times.frames, g_times.encode / g_times.frames, g_times.longest, g_own.rate.qp,
             (u32)(g_own.rate.bitrate / 1000));
    memset(&g_times, 0, sizeof(g_times));
    g_times.lost = g_screen.lost;
    g_times.period = 60;
    g_times.since = armGetSystemTick();
}

// Espera a que haya una imagen lista y devuelve cuál es.
static Result next_frame(u32 *at) {
    mutexLock(&g_screen.lock);
    Result rc = 0;
    // El hilo de captura siempre acaba dando una imagen o un error, aunque el chip se pare un rato.
    while (!g_screen.count && R_SUCCEEDED(rc)) {
        rc = g_screen.broken;
        if (R_SUCCEEDED(rc))
            condvarWaitTimeout(&g_screen.ready, &g_screen.lock, FRAME_WAIT_NS);
    }
    *at = g_screen.first;
    mutexUnlock(&g_screen.lock);
    return rc;
}

static void free_frame(void) {
    mutexLock(&g_screen.lock);
    g_screen.first = (g_screen.first + 1) % FRAMES;
    g_screen.count--;
    mutexUnlock(&g_screen.lock);
}

static Result encode_frame(u32 at, void *buf, size_t max, size_t *size) {
    const u32 limit = atomic_load(&g_limit) ? atomic_load(&g_limit) : BITRATE;
    if ((u32)g_own.rate.max_bitrate != limit)
        enc_rate_limit(&g_own.rate, limit);
    if (atomic_exchange(&g_congested, false))
        enc_rate_slow(&g_own.rate);
    if (g_own.index >= KEY_GAP && atomic_exchange(&g_key_wanted, false))
        g_own.key = true;
    const bool key = g_own.key || g_own.index >= KEY_EVERY;
    if (key) {
        g_own.index = 0;
        g_own.idr_id++;
        atomic_store(&g_key_wanted, false);
    }
    atomic_store(&g_kbps, (u32)(g_own.rate.bitrate / 1000));
    const int qp = enc_rate_qp(&g_own.rate, key);
    u32 encode = 0;
    const EncFrame frame = { .idr = key, .index = g_own.index, .idr_id = g_own.idr_id, .qp = qp,
                             .bitstream_size = HW_BITSTREAM_SIZE };
    EncStatus status = { 0 };
    Result rc = hw_encode(&g_own.encoder, &g_own.enc, &g_screen.frames[at].image, &frame, &status, &encode);
    if (R_FAILED(rc))
        return rc;
    if (encode > STALL_US)
        plat_log("el codificador estuvo parado %u ms", encode / 1000);
    const size_t bytes = (status.bits + 7) / 8;
    if (!enc_ok(&status) || !bytes || bytes > max || bytes > HW_BITSTREAM_SIZE) {
        // Lo normal es que no quepa: el siguiente será clave y con menos calidad.
        enc_rate_done(&g_own.rate, key, qp, (u32)max * 16);
        g_own.key = true;
        return enc_ok(&status) ? 0 : MAKERESULT(Module_Libnx, LibnxError_BadInput);
    }
    memcpy(buf, g_own.encoder.bitstream.data, bytes);
    *size = bytes;
    g_own.key = false;
    g_own.index++;
    enc_rate_done(&g_own.rate, key, qp, status.bits);
    count_times(g_screen.frames[at].capture_us, g_screen.frames[at].convert_us, encode, status.bits);
    return 0;
}

static void check_chip(void) {
    g_lost = g_own.enc.dead || g_own.vic.dead;
    if (!g_lost)
        return;
    atomic_store(&g_screen.stop, true);
    plat_log("el chip de video no contesta: no se usa mas hasta reiniciar la consola");
}

// Preguntar no cuesta nada mientras las rechaza en el acto: no hace falta encender el chip para saberlo.
static Result still_unready(void) {
    if (g_own.open || !atomic_load(&g_unready))
        return 0;
    u32 us;
    return capture_screen(&us);
}

static Result first_or_next(u32 *at) {
    Result rc = take_service();
    if (R_FAILED(rc))
        return rc;
    if (R_FAILED(still_unready()) && atomic_load(&g_unready))
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    rc = g_own.open ? 0 : open_all();
    if (R_SUCCEEDED(rc))
        rc = next_frame(at);
    if (R_SUCCEEDED(rc))
        return 0;
    if (!g_troubled)
        plat_log("captura propia: error 0x%x; se reintenta", rc);
    g_troubled = true;
    check_chip();
    own_video_close();
    return rc;
}

Result own_video_read(void *buf, size_t max, size_t *size, u64 *timestamp_us) {
    *size = 0;
    if (g_lost)
        return MAKERESULT(Module_LibnxNvidia, LibnxNvidiaError_Timeout);
    u32 at = 0;
    const bool retry = g_troubled;
    if (retry)
        mutexLock(&g_trying);
    Result rc = first_or_next(&at);
    if (retry)
        mutexUnlock(&g_trying);
    if (R_FAILED(rc))
        return rc;
    *timestamp_us = g_screen.frames[at].at_us;
    rc = encode_frame(at, buf, max, size);
    free_frame();
    if (R_SUCCEEDED(rc)) {
        g_own.failures = 0;
        if (g_troubled)
            plat_log("captura propia: vuelve a funcionar");
        g_troubled = false;
        const u32 gap = g_last_at_us ? (u32)(*timestamp_us - g_last_at_us) : 0;
        if (gap > atomic_load(&g_gap_us))
            atomic_store(&g_gap_us, gap);
        g_last_at_us = *timestamp_us;
        return 0;
    }
    g_own.key = true;
    if (++g_own.failures < MAX_FAILURES && !g_own.enc.dead)
        return 0;
    if (!g_troubled)
        plat_log("captura propia: el codificador falla: 0x%x; se reintenta", rc);
    g_troubled = true;
    check_chip();
    own_video_close();
    return rc;
}

bool own_video_pause(void) {
    return mutexTryLock(&g_trying);
}

void own_video_resume(void) {
    mutexUnlock(&g_trying);
}

bool own_video_troubled(void) {
    return g_troubled;
}

size_t own_video_config(void *buf, size_t max) {
    return enc_headers(buf, max);
}

u32 own_video_gap_ms(void) {
    return atomic_exchange(&g_gap_us, 0) / 1000;
}

bool own_video_unready(void) {
    return atomic_load(&g_unready);
}
