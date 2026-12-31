// El único código de LiteCast, de 8 números. Lleva dentro la dirección de la consola en la red de casa, así que la
// página (docs/index.html) la recupera sin preguntar a ningún servidor, y una clave que inventa la consola: con el
// código entero, además, se puede jugar.
#pragma once
#include <stdint.h>

#define CONNECT_PAGE "ozonostudio.github.io/litecast"
#define NO_CONNECT_CODE UINT32_MAX

// `ip` con el primer número en el byte más alto. En 192.168.x.x caben 100 claves y en 10.0.x.x, 20; en 172.16-31.x.x y
// de 10.1.x.x a 10.16.x.x solo cabe la dirección. Con cualquier otra (o 0, sin red) el código solo sirve para jugar.
uint32_t connect_code(uint32_t ip, uint32_t key);
// "1234 5678"
void connect_code_text(uint32_t code, char out[10]);
