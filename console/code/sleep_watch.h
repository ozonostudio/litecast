// Decide si la consola duerme sin dar por sabido qué significa cada estado: en una Switch Lite real, despierta es el 3.
// Dormida no suena ningún juego, así que un estado en el que llega sonido es de estar despierta. Hasta aprender uno, nunca
// se dice que duerme, y si alguna vez se equivoca, el propio sonido lo corrige en un segundo.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define SLEEP_LEARN_MS 1000  // Al dormirse aún llega el último sonido: solo cuenta si el estado lleva este tiempo

typedef struct {
    uint32_t awake;  // Un bit por cada estado en el que se ha oído sonido
    uint32_t state, since_ms;
    bool known;
} SleepWatch;

// `sound`: acaba de llegar sonido. Devuelve si duerme.
bool sleep_watch(SleepWatch *watch, uint32_t state, bool sound, uint32_t now_ms);
