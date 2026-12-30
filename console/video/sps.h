// Cabecera H.264 (SPS) de baja latencia: lo mismo en la consola, el simulador y las pruebas.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Copia un SPS (con su código de inicio 00 00 00 01) declarando que no se reordenan fotogramas. Sin eso, muchos
// decodificadores retienen varios antes de mostrar el primero. Devuelve el tamaño, o 0 si no se puede: entonces
// hay que usar el original. Con `trusted` a false, solo lo hace si el propio SPS ya descarta el reordenado.
size_t sps_low_delay(const uint8_t *sps, size_t size, bool trusted, uint8_t *out, size_t max);
