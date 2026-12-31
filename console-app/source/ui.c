#include <stdio.h>
#include <math.h>
#include "ui.h"
#include "qr.h"
#include "connect_code.h"
#include "protocol.h"

// stb_truetype 1.26 (nothings/stb, f0569113). Solo lee la fuente compartida del sistema.
#define STB_TRUETYPE_IMPLEMENTATION
#include "../third_party/stb_truetype.h"

#define WHITE 0xffffff
#define MUTED 0xb5b7c7
#define INK 0x101117
#define RED 0xff3859

static stbtt_fontinfo font;
static uint32_t *pixels;
static int pitch;

bool ui_init(const unsigned char *system_font) {
    int offset = stbtt_GetFontOffsetForIndex(system_font, 0);
    return offset >= 0 && stbtt_InitFont(&font, system_font, offset);
}

// Los colores de diseño son RGB, el framebuffer guarda R, G, B, A en ese orden.
static uint32_t rgba(unsigned rgb) {
    return 0xff000000 | (rgb & 255) << 16 | (rgb & 0xff00) | (rgb >> 16);
}

static void pixel(int x, int y, unsigned rgb, unsigned alpha) {
    if ((unsigned)x >= UI_WIDTH || (unsigned)y >= UI_HEIGHT || !alpha) return;
    uint32_t *p = pixels + y * pitch + x;
    alpha += alpha >> 7;
    unsigned fg = rgba(rgb), bg = *p, inv = 256 - alpha;
    unsigned rb = ((fg & 0xff00ff) * alpha + (bg & 0xff00ff) * inv + 0x800080) >> 8;
    unsigned g = ((fg & 0xff00) * alpha + (bg & 0xff00) * inv + 0x8000) >> 8;
    *p = 0xff000000 | (rb & 0xff00ff) | (g & 0xff00);
}

static void box(int x, int y, int w, int h, int r, unsigned rgb) {
    for (int i = 0; i < h; i++) {
        if ((unsigned)(y+i) >= UI_HEIGHT) continue;
        float d = r - .5f - (i < h/2 ? i : h-1-i);
        float inset = d > 0 ? r - sqrtf(r*r - d*d) : 0;
        int edge = (int)ceilf(inset);
        if (edge) {
            pixel(x+edge-1, y+i, rgb, (edge-inset)*255);
            pixel(x+w-edge, y+i, rgb, (edge-inset)*255);
        }
        uint32_t *line = pixels + (y+i)*pitch + x;
        for (int j = edge; j < w-edge && x+j < UI_WIDTH; j++) line[j] = rgba(rgb);
    }
}

// Solo se muestran textos de la aplicación (ASCII y caracteres latinos de dos bytes).
static int text(int x, int baseline, int size, unsigned color, int weight, const char *s) {
    float scale = stbtt_ScaleForMappingEmToPixels(&font, size);
    while (*s) {
        int c = (unsigned char)*s++;
        if (c >= 192 && *s) c = ((c & 31) << 6) | (*s++ & 63);
        int advance, w, h, dx, dy;
        stbtt_GetCodepointHMetrics(&font, c, &advance, NULL);
        unsigned char *bitmap = stbtt_GetCodepointBitmap(&font, scale, scale, c, &w, &h, &dx, &dy);
        if (bitmap) {
            for (int i = 0; i < h; i++)
                for (int j = 0; j < w; j++)
                    for (int k = 0; k <= weight; k++)
                        pixel(x+dx+j+k, baseline+dy+i, color, bitmap[i*w+j]);
            stbtt_FreeBitmap(bitmap, NULL);
        }
        x += (int)roundf(advance * scale) + weight;
    }
    return x;
}

static void key(int x, const char *letter, const char *action) {
    box(x, 648, 36, 36, 18, WHITE);
    text(x+10, 674, 22, INK, 1, letter);
    text(x+49, 675, 24, WHITE, 0, action);
}

static void draw_qr(const char *url) {
    uint8_t qr[QR_SIZE][QR_SIZE];
    if (!qr_encode(url, qr)) return;
    // Cuatro módulos blancos completos, incluso junto a las esquinas redondeadas.
    const int step = 11, size = (QR_SIZE + 8) * step;
    int x = 992 - size/2, y = 320 - size/2;
    box(x, y, size, size, 30, WHITE);
    for (int i = 0; i < QR_SIZE; i++)
        for (int j = 0; j < QR_SIZE; j++)
            if (qr[i][j]) box(x+(j+4)*step, y+(i+4)*step, step, step, 0, INK);
    text(854, 568, 26, WHITE, 1, "Escanea con tu móvil");
}

void ui_draw(uint32_t *buffer, int stride_bytes, const ConnectionScreen *s) {
    pixels = buffer;
    pitch = stride_bytes / sizeof(*buffer);
    box(0, 0, UI_WIDTH, UI_HEIGHT, 0, INK);
    if (s->code[0]) {
        for (int r = 430; r >= 250; r -= 60)
            box(992-r, 320-r, 2*r, 2*r, r, 0x14151e + ((430-r)/60)*0x030305);
    }
    box(64, 54, 48, 36, 7, WHITE);
    box(68, 58, 40, 28, 3, INK);
    box(64, 66, 25, 24, 0, INK);
    for (int y = 0; y <= 20; y++)
        for (int x = 0; x <= 20; x++) {
            float d = sqrtf(x*x+y*y);
            if (d < 4 || fabsf(d-11) < 2 || fabsf(d-19) < 2) pixel(64+x, 90-y, RED, 255);
        }
    text(129, 88, 44, WHITE, 2, "LiteCast");
    bool active = s->running && s->address[0];
    box(936, 64, 16, 16, 8, !s->running ? RED : active ? 0x46df96 : 0xffbf46);
    text(967, 81, 23, WHITE, 0, !s->running ? "Transmisión apagada" : active ? "Transmisión activa" : "Sin conexión wifi");

    if (active) {
        text(64, 199, 28, MUTED, 0, "Código de conexión");
        if (s->code[0]) {
            text(59, 317, 112, WHITE, 4, s->code);
            draw_qr(s->url);
        } else text(64, 293, 44, WHITE, 1, "Preparando el código...");
        box(65, 389, 32, 22, 4, MUTED);
        box(68, 392, 26, 16, 1, INK);
        box(73, 414, 16, 3, 1, MUTED);
        text(111, 412, 25, MUTED, 0, "TV o computadora");
        text(64, 464, 34, WHITE, 1, CONNECT_PAGE);
        char address[96];
        snprintf(address, sizeof(address), "En la misma red wifi  ·  %s:%d", s->address, LC_PORT);
        text(64, 512, 24, MUTED, 0, address);
    } else {
        text(64, 317, 54, WHITE, 2, s->running ? "Sin conexión wifi" : "Transmisión apagada");
        text(64, 376, 28, MUTED, 0, s->running ? "Conecta la consola a la red wifi para continuar."
            : "Pulsa A para encenderla y ver el código de conexión.");
    }
    if (s->error) {
        char message[128];
        snprintf(message, sizeof(message), "Error 0x%x. Revisa la carpeta atmosphere.", s->error);
        text(64, 573, 23, 0xff8294, 0, message);
    }
    box(64, 612, 1152, 2, 0, 0x30313e);
    key(64, "A", s->running ? "Apagar transmisión" : "Encender transmisión");
    if (s->running) key(806, "Y", "Cambiar código");
    key(1104, "+", "Salir");
}
