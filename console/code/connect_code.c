#include "connect_code.h"

// Siete cifras dicen la dirección y la octava comprueba las demás. SPREAD y OFFSET solo sirven para que dos
// direcciones vecinas no tengan códigos parecidos. Si algo cambia aquí, hay que cambiarlo también en docs/index.html.
#define ADDRESSES 10000000u
#define SPREAD    6180339u
#define OFFSET    3141592u

// Algoritmo de Damm: detecta cualquier cifra equivocada y cualquier par de cifras vecinas cambiadas de sitio.
static const char g_check[10][11] = {
    "0317598642", "7092154863", "4206871359", "1750983426", "6123045978",
    "3674209581", "5869720134", "8945362017", "9438617205", "2581436790",
};

uint32_t connect_code(uint32_t ip) {
    uint32_t index;
    if (ip >> 16 == 0xC0A8)
        index = ip & 0xFFFF;
    else if (ip >> 20 == 0xAC1)
        index = 0x10000 + (ip & 0xFFFFF);
    else if (ip >> 23 == 10 << 1)
        index = 0x110000 + (ip & 0x7FFFFF);
    else
        return NO_CONNECT_CODE;
    uint32_t payload = (uint32_t)(((uint64_t)index * SPREAD + OFFSET) % ADDRESSES);
    int check = 0;
    for (uint32_t unit = ADDRESSES / 10; unit; unit /= 10)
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
