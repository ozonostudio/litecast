#include "pads.h"

#include <string.h>

#define RETRY_MS      500   // Entre dos intentos de conectar el mismo mando
#define STABLE_MS     5000  // Si aguanta este tiempo, sus pérdidas anteriores ya no cuentan
#define SETTLE_MS     500   // Al poner o quitar un mando, la cuenta de la consola tarda un poco en cuadrar
#define MAX_ATTEMPTS  10
#define MAX_LOSSES    4     // Un juego que solo admite un mando quita los demás en cuanto llegan

void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void detach(Pads *pads, int pad) {
    if (pads->slots[pad].attached)
        pads->hardware->detach(pad);
    pads->slots[pad].attached = false;
}

static void wait_for_press(PadSlot *slot, const LcPad *state) {
    slot->waiting = true;
    slot->released = !state->buttons;
    slot->refused = 0;
}

void pads_start(Pads *pads, const PadHardware *hardware) {
    memset(pads, 0, sizeof(*pads));
    pads->hardware = hardware;
}

void pads_stop(Pads *pads) {
    for (int i = NUM_PADS - 1; i >= 0; i--)
        detach(pads, i);
}

static void lost(Pads *pads, int pad, const LcPad *state, uint32_t now_ms, uint32_t error) {
    PadSlot *slot = &pads->slots[pad];
    plat_log("mando %d perdido: 0x%x", pad + 1, (unsigned)error);
    detach(pads, pad);
    uint32_t lasted = now_ms - slot->attached_ms;
    slot->losses = lasted > STABLE_MS ? 1 : slot->losses + 1;
    slot->retry_ms = lasted > RETRY_MS ? now_ms : slot->attached_ms + RETRY_MS;
    if (slot->losses > MAX_LOSSES) {
        plat_log("mando %d: la consola no lo acepta, espera a que se pulse un boton", pad + 1);
        wait_for_press(slot, state);
        slot->refused = error;
    }
}

// Devuelve false si ya no merece la pena seguir intentándolo.
static bool update_slot(Pads *pads, int pad, const LcPad *state, uint32_t now_ms, uint32_t *error) {
    PadSlot *slot = &pads->slots[pad];
    if (slot->waiting) {
        if (!state->buttons) {
            slot->released = true;
        } else if (slot->released) {
            slot->waiting = false;
            slot->losses = slot->failures = 0;
            slot->retry_ms = now_ms;
        }
        if (slot->waiting)
            return true;
    }
    if (!slot->attached) {
        if ((int32_t)(now_ms - slot->retry_ms) < 0)
            return true;
        if (!pads->hardware->attach(pad, error)) {
            plat_log("mando %d no se pudo conectar: 0x%x", pad + 1, (unsigned)*error);
            slot->retry_ms = now_ms + RETRY_MS;
            return ++slot->failures < MAX_ATTEMPTS;
        }
        plat_log("mando %d conectado", pad + 1);
        slot->attached = true;
        slot->attached_ms = now_ms;
        slot->failures = 0;
    }
    if (!pads->hardware->send(pad, state, error))
        lost(pads, pad, state, now_ms, *error);
    return true;
}

static void look_for_others(Pads *pads, const PadConsole *console, uint32_t now_ms) {
    int ours = 0;
    for (int i = 0; i < NUM_PADS; i++)
        ours += pads->slots[i].attached;
    bool others = console->controllers > ours;
    if (pads->started && others == pads->others) {
        pads->others_ms = now_ms;
    } else if (!pads->started || now_ms - pads->others_ms >= SETTLE_MS) {
        pads->others = others;
        pads->others_ms = now_ms;
        plat_log("otros mandos conectados: %s", others ? "si" : "no");
    }
    pads->started = true;
}

static void set_active(Pads *pads, int pad, bool active, const LcPad *state, uint32_t now_ms) {
    PadSlot *slot = &pads->slots[pad];
    if (slot->active == active)
        return;
    detach(pads, pad);
    *slot = (PadSlot){ .active = active, .retry_ms = now_ms };
    if (active && pads->choosing)
        wait_for_press(slot, state);
}

void pads_update(Pads *pads, const LcPad states[NUM_PADS], const bool wanted[LC_MAX_PLAYERS], const PadConsole *console,
                 uint32_t now_ms, PadResult results[LC_MAX_PLAYERS]) {
    PadSlot *lite = &pads->slots[PAD_LITE];
    look_for_others(pads, console, now_ms);

    bool opened = console->choosing && !pads->choosing;
    if (console->choosing != pads->choosing) {
        pads->choosing = console->choosing;
        plat_log("pantalla de elegir mandos: %s", pads->choosing ? "abierta" : "cerrada");
    }
    bool any = false;
    for (int i = 0; i < LC_MAX_PLAYERS; i++) {
        any |= wanted[i];
        if (!wanted[i])
            pads->failed[i] = false;
        set_active(pads, PAD_PHONE + i, wanted[i] && !pads->failed[i], &states[PAD_PHONE + i], now_ms);
    }
    set_active(pads, PAD_LITE, any, &states[PAD_LITE], now_ms);
    // Como con mandos de verdad, juega quien pulsa. Si entraran solos, los juegos de un jugador
    // verían uno de más y volverían a abrir la pantalla.
    for (int i = NUM_PADS - 1; opened && i >= 0; i--) {
        detach(pads, i);
        wait_for_press(&pads->slots[i], &states[i]);
    }

    // Fuera de esa pantalla, un mando que quite el sistema vuelve solo. El de la consola va antes que
    // los de los móviles porque el orden de llegada decide el número de jugador.
    // Con un mando de verdad en juego, los controles integrados no se copian: serían un jugador de más.
    bool use_lite = any && (lite->attached || (console->lite && !pads->others));
    uint32_t lite_error = 0;
    bool lite_failed = use_lite && !update_slot(pads, PAD_LITE, &states[PAD_LITE], now_ms, &lite_error);
    bool lite_pending = use_lite && !lite->attached && !lite->waiting;
    for (int i = 0; i < LC_MAX_PLAYERS; i++) {
        PadSlot *slot = &pads->slots[PAD_PHONE + i];
        PadResult *result = &results[i];
        *result = (PadResult){ LcPadOff, 0 };
        if (!slot->active) {
            if (wanted[i])
                result->phase = LcPadFailed;
            continue;
        }
        bool failed = lite_failed;
        result->error = lite_error;
        if (!failed && (!lite_pending || slot->attached))
            failed = !update_slot(pads, PAD_PHONE + i, &states[PAD_PHONE + i], now_ms, &result->error);
        if (failed) {
            pads->failed[i] = true;
            set_active(pads, PAD_PHONE + i, false, NULL, now_ms);
            result->phase = LcPadFailed;
            continue;
        }
        slot->was_ready |= slot->attached;
        if (slot->waiting)
            result->error = slot->refused;
        result->phase = slot->waiting ? LcPadWaiting : slot->was_ready ? LcPadReady : LcPadStarting;
    }
}
