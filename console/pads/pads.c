#include "pads.h"

#include <string.h>

#define RETRY_MS      500   // Entre dos intentos de conectar el mismo mando
#define STABLE_MS     5000  // Si aguanta este tiempo, sus pérdidas anteriores ya no cuentan
#define SETTLE_MS     500   // Al poner o quitar un mando, la cuenta de la consola tarda un poco en cuadrar
#define MAX_ATTEMPTS  10

void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static void detach(Pads *pads, int pad) {
    if (pads->slots[pad].attached)
        pads->hardware->detach(pad);
    pads->slots[pad].attached = false;
}

static void wait_for_press(PadSlot *slot, const LcPad *state) {
    slot->waiting = true;
    slot->released = !state->buttons;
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
    if (slot->losses > MAX_ATTEMPTS) {
        plat_log("mando %d: la consola no lo acepta, espera a que se pulse un boton", pad + 1);
        wait_for_press(slot, state);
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
    bool others = console->controllers > pads->slots[PAD_LITE].attached + pads->slots[PAD_PHONE].attached;
    if (pads->started && others == pads->others) {
        pads->others_ms = now_ms;
    } else if (!pads->started || now_ms - pads->others_ms >= SETTLE_MS) {
        pads->others = others;
        pads->others_ms = now_ms;
        plat_log("otros mandos conectados: %s", others ? "si" : "no");
    }
    pads->started = true;
}

LcPadPhase pads_update(Pads *pads, const LcPad states[NUM_PADS], const PadConsole *console, uint32_t now_ms, uint32_t *error) {
    PadSlot *lite = &pads->slots[PAD_LITE], *phone = &pads->slots[PAD_PHONE];
    *error = 0;
    look_for_others(pads, console, now_ms);

    if (console->choosing != pads->choosing) {
        pads->choosing = console->choosing;
        plat_log("pantalla de elegir mandos: %s", pads->choosing ? "abierta" : "cerrada");
        // Como con mandos de verdad, juega quien pulsa. Si entraran solos, los juegos de un jugador
        // verían uno de más y volverían a abrir la pantalla.
        for (int i = NUM_PADS - 1; pads->choosing && i >= 0; i--) {
            detach(pads, i);
            wait_for_press(&pads->slots[i], &states[i]);
        }
    }

    // Fuera de esa pantalla, un mando que quite el sistema vuelve solo. El de la consola va antes que
    // el del móvil porque el orden de llegada decide el número de jugador.
    // Con un mando de verdad en juego, los controles integrados no se copian: serían un jugador de más.
    bool use_lite = lite->attached || (console->lite && !pads->others);
    if (use_lite && !update_slot(pads, PAD_LITE, &states[PAD_LITE], now_ms, error))
        return LcPadFailed;
    bool lite_pending = use_lite && !lite->attached && !lite->waiting;
    if (!lite_pending || phone->attached) {
        if (!update_slot(pads, PAD_PHONE, &states[PAD_PHONE], now_ms, error))
            return LcPadFailed;
    }
    pads->was_ready |= phone->attached;
    return phone->waiting ? LcPadWaiting : pads->was_ready ? LcPadReady : LcPadStarting;
}
