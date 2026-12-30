// El código de 8 números con el que un dispositivo encuentra la consola. Lleva dentro su dirección en la red de
// casa, así que la página (docs/index.html) la recupera sin preguntar a ningún servidor.
#pragma once
#include <stdint.h>

#define CONNECT_PAGE "ozonostudio.github.io/litecast"
#define NO_CONNECT_CODE UINT32_MAX

// `ip` con el primer número en el byte más alto. Hay código para las redes domésticas: 192.168.x.x, 172.16-31.x.x
// y de 10.0.x.x a 10.127.x.x. Con cualquier otra devuelve NO_CONNECT_CODE.
uint32_t connect_code(uint32_t ip);
// "1234 5678"
void connect_code_text(uint32_t code, char out[10]);
