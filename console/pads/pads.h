// Decide cuándo se conectan los mandos virtuales y cuándo se recuperan. No llama al sistema:
// la consola (pads_nx.c), el simulador y las pruebas ponen las tres funciones de PadHardware.
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "../protocol/protocol.h"

// La copia de los controles integrados y, detrás, un mando por cada jugador a distancia
enum { PAD_LITE, PAD_PHONE, NUM_PADS = PAD_PHONE + LC_MAX_PLAYERS };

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
    bool active;        // Alguien lo usa. El de los controles integrados, siempre que juegue algún móvil
    bool attached;
    bool waiting;       // No se conecta hasta que su dueño pulse un botón...
    bool released;      // ...y antes tiene que haberlos soltado todos
    uint32_t attached_ms, retry_ms;
    bool was_ready;
    int losses, failures;
    uint32_t refused;   // Error con el que la consola lo quitó una y otra vez, 0 si no lo ha hecho
} PadSlot;

typedef struct {
    const PadHardware *hardware;
    PadSlot slots[NUM_PADS];
    bool failed[LC_MAX_PLAYERS];  // No se pudo crear su mando
    bool started, choosing;
    bool others;         // Hay algún mando de verdad
    uint32_t others_ms;  // Última vez que lo que se ve coincidía con `others`
} Pads;

void pads_start(Pads *pads, const PadHardware *hardware);
void pads_stop(Pads *pads);

typedef struct {
    LcPadPhase phase;
    uint32_t error;     // En LcPadWaiting, distinto de 0 si no se elige mando: es el juego el que no lo acepta
} PadResult;

// Hay que llamarla cada pocos milisegundos. `wanted` dice qué móviles juegan, y `results` recibe cómo está el mando de
// cada uno; los dos van por jugador. Uno que falla se deja de intentar hasta que se quite de `wanted` y se vuelva a poner.
void pads_update(Pads *pads, const LcPad states[NUM_PADS], const bool wanted[LC_MAX_PLAYERS], const PadConsole *console,
                 uint32_t now_ms, PadResult results[LC_MAX_PLAYERS]);
