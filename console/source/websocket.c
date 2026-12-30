#include "websocket.h"

#include <string.h>

static uint32_t rol(uint32_t v, int n) {
    return v << n | v >> (32 - n);
}

static void sha1_block(uint32_t h[5], const uint8_t *p) {
    uint32_t w[80];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 | (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
    for (int i = 16; i < 80; i++)
        w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);

    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; i++) {
        uint32_t f, k;
        if (i < 20)      { f = (b & c) | (~b & d);          k = 0x5A827999; }
        else if (i < 40) { f = b ^ c ^ d;                   k = 0x6ED9EBA1; }
        else if (i < 60) { f = (b & c) | (b & d) | (c & d); k = 0x8F1BBCDC; }
        else             { f = b ^ c ^ d;                   k = 0xCA62C1D6; }
        uint32_t t = rol(a, 5) + f + e + k + w[i];
        e = d; d = c; c = rol(b, 30); b = a; a = t;
    }
    h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
}

void ws_accept_key(const char *key, char out[29]) {
    static const char guid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    uint8_t msg[128] = {0};  // La clave mide 24 caracteres: con el GUID, siempre dos bloques.
    size_t key_len = strnlen(key, 24);
    size_t len = key_len + sizeof(guid) - 1;
    memcpy(msg, key, key_len);
    memcpy(msg + key_len, guid, sizeof(guid) - 1);
    msg[len] = 0x80;
    size_t total = len + 9 <= 64 ? 64 : 128;
    msg[total - 2] = (uint8_t)(len * 8 >> 8);
    msg[total - 1] = (uint8_t)(len * 8);

    uint32_t h[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    for (size_t i = 0; i < total; i += 64)
        sha1_block(h, msg + i);

    static const char b64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t digest[21] = {0};
    for (int i = 0; i < 20; i++)
        digest[i] = (uint8_t)(h[i / 4] >> (24 - i % 4 * 8));
    for (int i = 0; i < 7; i++) {
        uint32_t v = (uint32_t)digest[i * 3] << 16 | (uint32_t)digest[i * 3 + 1] << 8 | digest[i * 3 + 2];
        for (int j = 0; j < 4; j++)
            out[i * 4 + j] = b64[v >> (18 - j * 6) & 63];
    }
    out[27] = '=';
    out[28] = '\0';
}

uint8_t *ws_prepend_header(uint8_t *payload, size_t size) {
    uint8_t *p;
    if (size < 126) {
        p = payload - 2;
        p[1] = (uint8_t)size;
    } else if (size < 65536) {
        p = payload - 4;
        p[1] = 126;
        p[2] = (uint8_t)(size >> 8);
        p[3] = (uint8_t)size;
    } else {
        p = payload - 10;
        p[1] = 127;
        for (int i = 0; i < 8; i++)
            p[2 + i] = (uint8_t)((uint64_t)size >> (56 - i * 8));
    }
    p[0] = 0x82;  // Mensaje completo, binario.
    return p;
}

int ws_parse(uint8_t *data, size_t len, int *opcode, uint8_t **payload, size_t *size) {
    if (len < 2)
        return 0;
    *size = data[1] & 0x7F;
    if (!(data[0] & 0x80) || !(data[1] & 0x80) || *size > 125)
        return -1;
    if (len < 6 + *size)
        return 0;
    *opcode = data[0] & 0x0F;
    *payload = data + 6;
    for (size_t i = 0; i < *size; i++)
        (*payload)[i] ^= data[2 + i % 4];
    return (int)(6 + *size);
}
