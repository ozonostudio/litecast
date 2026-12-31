#include "connect_code.h"

#include <stdbool.h>

// Siete cifras dicen la dirección y la clave, y la octava comprueba las demás. SPREAD y OFFSET solo sirven para que dos
// direcciones vecinas no tengan códigos parecidos. Si algo cambia aquí, hay que cambiarlo también en docs/index.html.
#define VALUES    10000000u
#define SPREAD    6180339u
#define OFFSET    3141592u

// Algoritmo de Damm: detecta cualquier cifra equivocada y cualquier par de cifras vecinas cambiadas de sitio.
static const char g_check[10][11] = {
    "0317598642", "7092154863", "4206871359", "1750983426", "6123045978",
    "3674209581", "5869720134", "8945362017", "9438617205", "2581436790",
};

// Redes de casa, cuántas direcciones tiene cada una y cuántas claves le caben a cada dirección
static const struct { uint32_t start, count, keys; } g_nets[] = {
    { 0xC0A80000, 0x10000, 100 },  // 192.168.x.x
    { 0x0A000000, 0x10000, 20 },   // 10.0.x.x
    { 0xAC100000, 0x100000, 1 },   // 172.16.x.x a 172.31.x.x
    { 0x0A010000, 0x100000, 1 },   // 10.1.x.x a 10.16.x.x
};

uint32_t connect_code(uint32_t ip, uint32_t key) {
    uint32_t index = 0;
    bool found = false;
    for (unsigned i = 0; i < sizeof(g_nets) / sizeof(g_nets[0]) && !found; i++) {
        found = ip - g_nets[i].start < g_nets[i].count;
        index += found ? (ip - g_nets[i].start) * g_nets[i].keys + key % g_nets[i].keys : g_nets[i].count * g_nets[i].keys;
    }
    if (!found)
        index += key % (VALUES - index);
    uint32_t payload = (uint32_t)(((uint64_t)index * SPREAD + OFFSET) % VALUES);
    int check = 0;
    for (uint32_t unit = VALUES / 10; unit; unit /= 10)
        check = g_check[check][payload / unit % 10] - '0';
    return payload * 10 + check;
}

void connect_code_text(uint32_t code, char out[10]) {
    for (int i = 8; i >= 0; i--) {
        if (i == 4) {
            out[i] = ' ';
            continue;
        }
        out[i] = (char)('0' + code % 10);
        code /= 10;
    }
    out[9] = 0;
}
