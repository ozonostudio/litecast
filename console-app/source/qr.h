// Genera un código QR pequeño, justo lo que hace falta para la dirección de la consola y el código para jugar.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define QR_SIZE     29  // Versión 3
#define QR_MAX_TEXT 53  // Bytes que caben con corrección de errores de nivel L

// out[fila][columna] = 1 si el módulo es negro. Devuelve false si el texto no cabe.
bool qr_encode(const char *text, uint8_t out[QR_SIZE][QR_SIZE]);
