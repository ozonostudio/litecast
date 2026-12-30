#include "sps.h"

#include <string.h>

#define MAX_SPS 128

typedef struct {
    uint8_t data[MAX_SPS];
    size_t bits, at;
    bool failed;
} Bits;

static uint32_t get(Bits *b, int count) {
    uint32_t value = 0;
    while (count--) {
        if (b->at >= b->bits) {
            b->failed = true;
            return 0;
        }
        value = value << 1 | (b->data[b->at / 8] >> (7 - b->at % 8) & 1);
        b->at++;
    }
    return value;
}

// Los enteros de longitud variable de H.264 (Exp-Golomb)
static uint32_t get_ue(Bits *b) {
    int zeros = 0;
    while (!get(b, 1))
        if (b->failed || ++zeros > 31) {
            b->failed = true;
            return 0;
        }
    return (1u << zeros) - 1 + get(b, zeros);
}

static void put(Bits *b, uint32_t value, int count) {
    while (count--) {
        if (b->bits >= MAX_SPS * 8) {
            b->failed = true;
            return;
        }
        uint8_t mask = 0x80 >> b->bits % 8;
        if (value >> count & 1)
            b->data[b->bits / 8] |= mask;
        else
            b->data[b->bits / 8] &= (uint8_t)~mask;
        b->bits++;
    }
}

static void put_ue(Bits *b, uint32_t value) {
    int bits = 0;
    while ((value + 1) >> (bits + 1))
        bits++;
    put(b, 0, bits);
    put(b, value + 1, bits + 1);
}

static void skip_hrd(Bits *b) {
    uint32_t count = get_ue(b) + 1;
    get(b, 8);
    for (uint32_t i = 0; i < count && !b->failed; i++) {
        get_ue(b);
        get_ue(b);
        get(b, 1);
    }
    get(b, 20);
}

size_t sps_low_delay(const uint8_t *sps, size_t size, bool trusted, uint8_t *out, size_t max) {
    static const uint8_t start_code[] = { 0, 0, 0, 1 };
    if (size < 8 || size > MAX_SPS || memcmp(sps, start_code, 4) || (sps[4] & 0x1F) != 7)
        return 0;
    Bits b = {0};
    size_t bytes = 0;
    for (size_t i = 5; i < size; i++)  // Sin los bytes 03 que evitan falsos códigos de inicio
        if (!(sps[i] == 3 && i >= 7 && !sps[i - 1] && !sps[i - 2]))
            b.data[bytes++] = sps[i];
    b.bits = bytes * 8;

    uint32_t profile = get(&b, 8);
    get(&b, 16);
    get_ue(&b);
    if (profile == 100 || profile == 110 || profile == 122 || profile == 244) {
        if (get_ue(&b) == 3)
            get(&b, 1);
        get_ue(&b);
        get_ue(&b);
        get(&b, 1);
        if (get(&b, 1))
            return 0;  // Matrices de escala: no las usa la consola
    } else if (profile != 66 && profile != 77) {
        return 0;
    }
    get_ue(&b);
    uint32_t order = get_ue(&b);
    if (order == 0)
        get_ue(&b);
    if (order == 1 || (order != 2 && !trusted))
        return 0;
    uint32_t refs = get_ue(&b);
    get(&b, 1);
    get_ue(&b);
    get_ue(&b);
    if (!get(&b, 1))
        get(&b, 1);
    get(&b, 1);
    if (get(&b, 1))
        for (int i = 0; i < 4; i++)
            get_ue(&b);

    size_t vui = b.at;
    if (get(&b, 1)) {
        if (get(&b, 1) && get(&b, 8) == 255)
            get(&b, 32);
        if (get(&b, 1))
            get(&b, 1);
        if (get(&b, 1)) {
            get(&b, 4);
            if (get(&b, 1))
                get(&b, 24);
        }
        if (get(&b, 1)) {
            get_ue(&b);
            get_ue(&b);
        }
        if (get(&b, 1)) {
            get(&b, 32);
            get(&b, 32);
            get(&b, 1);
        }
        bool nal = get(&b, 1);
        if (nal)
            skip_hrd(&b);
        bool vcl = get(&b, 1);
        if (vcl)
            skip_hrd(&b);
        if (nal || vcl)
            get(&b, 1);
        get(&b, 1);
        b.bits = b.at;
    } else {
        b.bits = vui;
        put(&b, 0x100, 9);  // Hay VUI, sin ninguno de sus otros campos
    }
    if (b.failed)
        return 0;

    put(&b, 3, 2);  // bitstream_restriction
    put_ue(&b, 0);
    put_ue(&b, 0);
    put_ue(&b, 16);
    put_ue(&b, 16);
    put_ue(&b, 0);  // max_num_reorder_frames
    put_ue(&b, refs ? refs : 1);
    put(&b, 1, 1);
    while (b.bits % 8 && !b.failed)
        put(&b, 0, 1);
    if (b.failed || max < 5)
        return 0;

    memcpy(out, sps, 5);
    size_t len = 5;
    for (size_t i = 0, zeros = 0; i < b.bits / 8; i++) {
        if (zeros >= 2 && b.data[i] <= 3) {
            if (len >= max)
                return 0;
            out[len++] = 3;
            zeros = 0;
        }
        if (len >= max)
            return 0;
        out[len++] = b.data[i];
        zeros = b.data[i] ? 0 : zeros + 1;
    }
    return len;
}
