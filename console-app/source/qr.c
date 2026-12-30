// Solo la versión 3-L en modo byte (ISO/IEC 18004), con la máscara 0.
#include "qr.h"

#include <stdlib.h>
#include <string.h>

#define DATA_LEN 55
#define EC_LEN   15
#define FORMAT   0x77C4  // Nivel L y máscara 0, ya con su código corrector.

static uint8_t gf_mul(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1) {
        if (b & 1)
            r ^= a;
        a = (uint8_t)(a << 1 ^ (a & 0x80 ? 0x1D : 0));
    }
    return r;
}

// Deja en ec los EC_LEN bytes de Reed-Solomon de data.
static void reed_solomon(const uint8_t *data, uint8_t *ec) {
    uint8_t gen[EC_LEN + 1] = {1};  // Producto de (x - 2^i), del grado mayor al menor.
    for (uint8_t i = 0, root = 1; i < EC_LEN; i++, root = gf_mul(root, 2))
        for (int j = i + 1; j > 0; j--)
            gen[j] ^= gf_mul(gen[j - 1], root);
    memset(ec, 0, EC_LEN);
    for (int i = 0; i < DATA_LEN; i++) {
        uint8_t factor = data[i] ^ ec[0];
        memmove(ec, ec + 1, EC_LEN - 1);
        ec[EC_LEN - 1] = 0;
        for (int j = 0; j < EC_LEN; j++)
            ec[j] ^= gf_mul(gen[j + 1], factor);
    }
}

// Cuadrados concéntricos: radio 3 para las tres esquinas (más su borde blanco), 2 para el de alineación.
static void draw_square(uint8_t out[QR_SIZE][QR_SIZE], uint8_t fixed[QR_SIZE][QR_SIZE], int row, int col, int radius) {
    int reach = radius == 3 ? 4 : 2;
    for (int dy = -reach; dy <= reach; dy++)
        for (int dx = -reach; dx <= reach; dx++) {
            int y = row + dy, x = col + dx;
            if (y < 0 || x < 0 || y >= QR_SIZE || x >= QR_SIZE)
                continue;
            int ring = abs(dy) > abs(dx) ? abs(dy) : abs(dx);
            out[y][x] = ring != radius - 1 && ring != 4;
            fixed[y][x] = 1;
        }
}

static void draw_format(uint8_t out[QR_SIZE][QR_SIZE], uint8_t fixed[QR_SIZE][QR_SIZE]) {
    for (int i = 0; i < 15; i++) {
        uint8_t bit = FORMAT >> i & 1;
        // Una copia rodea la esquina superior izquierda, saltándose la línea de puntos...
        int y = i < 6 ? i : i < 8 ? i + 1 : 8;
        int x = i < 8 ? 8 : i == 8 ? 7 : 14 - i;
        out[y][x] = bit;
        fixed[y][x] = 1;
        // ...y la otra se reparte entre las otras dos esquinas.
        y = i < 8 ? 8 : QR_SIZE - 15 + i;
        x = i < 8 ? QR_SIZE - 1 - i : 8;
        out[y][x] = bit;
        fixed[y][x] = 1;
    }
    out[QR_SIZE - 8][8] = 1;
    fixed[QR_SIZE - 8][8] = 1;
}

bool qr_encode(const char *text, uint8_t out[QR_SIZE][QR_SIZE]) {
    size_t len = strlen(text);
    if (len > QR_MAX_TEXT)
        return false;

    // Modo byte (0100), longitud, texto y cuatro ceros: todo queda desplazado medio byte.
    uint8_t code[DATA_LEN + EC_LEN];
    code[0] = (uint8_t)(0x40 | len >> 4);
    code[1] = (uint8_t)(len << 4);
    for (size_t i = 0; i < len; i++) {
        code[i + 1] |= (uint8_t)text[i] >> 4;
        code[i + 2] = (uint8_t)(text[i] << 4);
    }
    for (size_t i = len + 2, pad = 0xEC; i < DATA_LEN; i++, pad ^= 0xEC ^ 0x11)
        code[i] = (uint8_t)pad;
    reed_solomon(code, code + DATA_LEN);

    uint8_t fixed[QR_SIZE][QR_SIZE] = {0};
    memset(out, 0, QR_SIZE * QR_SIZE);
    for (int i = 0; i < QR_SIZE; i++) {
        out[6][i] = out[i][6] = i % 2 == 0;
        fixed[6][i] = fixed[i][6] = 1;
    }
    draw_square(out, fixed, 3, 3, 3);
    draw_square(out, fixed, 3, QR_SIZE - 4, 3);
    draw_square(out, fixed, QR_SIZE - 4, 3, 3);
    draw_square(out, fixed, QR_SIZE - 7, QR_SIZE - 7, 2);
    draw_format(out, fixed);

    // Los datos suben y bajan en columnas de dos, de derecha a izquierda.
    size_t bit = 0;
    for (int right = QR_SIZE - 1, up = 1; right > 0; right -= 2, up = !up) {
        if (right == 6)
            right--;
        for (int i = 0; i < QR_SIZE; i++)
            for (int x = right; x > right - 2; x--) {
                int y = up ? QR_SIZE - 1 - i : i;
                if (fixed[y][x])
                    continue;
                uint8_t value = bit < sizeof(code) * 8 ? code[bit / 8] >> (7 - bit % 8) & 1 : 0;
                out[y][x] = value ^ ((y + x) % 2 == 0);
                bit++;
            }
    }
    return true;
}
