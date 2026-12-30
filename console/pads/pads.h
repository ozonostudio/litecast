// Decide cuándo se conectan los mandos virtuales y cuándo se recuperan. No llama al sistema:
// la consola (pads_nx.c), el simulador y las pruebas ponen las tres funciones de PadHardware.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "../protocol/protocol.h"

enum { PAD_LITE, PAD_PHONE, NUM_PADS };  // La copia de los controles integrados y el mando del móvil

typedef enum { LcPadOff, LcPadStarting, LcPadReady, LcPadWaiting, LcPadFailed } LcPadPhase;

typedef struct {
    bool (*attach)(int pad, uint32_t *error);  // Vuelve cuando el sistema ya lo da por conectado
    void (*detach)(int pad);
    bool (*send)(int pad, const LcPad *state, uint32_t *error);  // false si el sistema ya no lo tiene
} PadHardware;

// Lo que se ve de la consola en cada momento
typedef struct {
    bool choosing;    // Está abierta la pantalla de elegir mandos
    bool lite;        // Los controles integrados se pueden leer
    int controllers;  // Mandos con número de jugador, contando los nuestros
} PadConsole;

typedef struct {
    bool attached;
    bool waiting;       // No se conecta hasta que su dueño pulse un botón...
    bool released;      // ...y antes tiene que haberlos soltado todos
    uint32_t attached_ms, retry_ms;
    int losses, failures;
} PadSlot;

typedef struct {
    const PadHardware *hardware;
    PadSlot slots[NUM_PADS];
    bool started, choosing, was_ready;
    bool others;         // Hay algún mando de verdad
    uint32_t others_ms;  // Última vez que lo que se ve coincidía con `others`
} Pads;

void pads_start(Pads *pads, const PadHardware *hardware);
void pads_stop(Pads *pads);

// Hay que llamarla cada pocos milisegundos. Devuelve cómo está el mando del móvil.
LcPadPhase pads_update(Pads *pads, const LcPad states[NUM_PADS], const PadConsole *console, uint32_t now_ms, uint32_t *error);
