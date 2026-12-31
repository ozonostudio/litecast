// Sonido del juego sin la grabadora de la consola. Todo se llama desde el hilo de sonido.
#pragma once
#include <switch.h>

// Bloquea hasta tener un bloque de sonido. Sin juego abierto, espera un poco y devuelve 0 bytes.
Result own_sound_read(void *buf, size_t max, size_t *size, u64 *timestamp_us);
void own_sound_close(void);
