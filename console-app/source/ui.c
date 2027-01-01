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

// Lo que ocupa un texto, para centrarlo.
static int text_width(int size, int weight, const char *s) {
    const float scale = stbtt_ScaleForMappingEmToPixels(&font, size);
    int width = 0;
    while (*s) {
        int c = (unsigned char)*s++, advance;
        if (c >= 192 && *s) c = ((c & 31) << 6) | (*s++ & 63);
        stbtt_GetCodepointHMetrics(&font, c, &advance, NULL);
        width += (int)roundf(advance * scale) + weight;
    }
    return width;
}

static void centered(int x, int baseline, int size, unsigned color, int weight, const char *s) {
    text(x - text_width(size, weight, s) / 2, baseline, size, color, weight, s);
}

static void draw_header(const ConnectionScreen *s) {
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
}

static void start(uint32_t *buffer, int stride_bytes) {
    pixels = buffer;
    pitch = stride_bytes / sizeof(*buffer);
    box(0, 0, UI_WIDTH, UI_HEIGHT, 0, INK);
}

void ui_draw(uint32_t *buffer, int stride_bytes, const ConnectionScreen *s) {
    start(buffer, stride_bytes);
    if (s->code[0]) {
        for (int r = 430; r >= 250; r -= 60)
            box(992-r, 320-r, 2*r, 2*r, r, 0x14151e + ((430-r)/60)*0x030305);
    }
    draw_header(s);
    const bool active = s->running && s->address[0];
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
    if (s->running) {
        char players[32];
        snprintf(players, sizeof(players), s->playing ? "Jugadores  ·  %d" : "Jugadores", s->playing);
        key(454, "X", players);
        key(784, "Y", "Cambiar código");
    }
    key(1104, "+", "Salir");
}

// El mando de cada uno, del color con el que sale en el juego y en su móvil.
static void draw_pad(int x, int y, unsigned body, unsigned detail) {
    box(x-82, y-10, 52, 86, 26, body);
    box(x+30, y-10, 52, 86, 26, body);
    box(x-82, y-42, 164, 84, 38, body);
    box(x-57, y-24, 30, 30, 15, detail);
    box(x+17, y+4, 26, 26, 13, detail);
    box(x-33, y+4, 9, 27, 3, detail);
    box(x-42, y+13, 27, 9, 3, detail);
    static const signed char buttons[4][2] = { {47, -29}, {58, -18}, {36, -18}, {47, -7} };
    for (int i = 0; i < 4; i++) box(x+buttons[i][0]-5, y+buttons[i][1]-5, 11, 11, 5, detail);
}

static void draw_card(int i, const PlayerCard *card, bool chosen, bool asking) {
    static const unsigned colors[UI_PLAYERS] = { 0xe4002b, 0x0a78e6, 0x1eb446 };
    const int x = 64 + i*394, y = 206, w = 364, h = 316, middle = x + w/2;
    const bool here = card->state == PLAYER_HERE, busy = card->state != PLAYER_FREE;
    if (chosen) box(x-5, y-5, w+10, h+10, 33, asking ? RED : WHITE);
    box(x, y, w, h, 28, chosen ? 0x232532 : 0x191a24);
    if (asking) {
        char question[32];
        snprintf(question, sizeof(question), "¿Sacar al jugador %d?", i + 2);
        centered(middle, y+92, 31, WHITE, 1, question);
        centered(middle, y+142, 23, MUTED, 0, "Se desconecta su mando y no");
        centered(middle, y+174, 23, MUTED, 0, "vuelve hasta que le dejes.");
        box(x+54, y+226, 36, 36, 18, WHITE);
        text(x+64, y+252, 22, INK, 1, "A");
        text(x+101, y+253, 25, WHITE, 1, "Sacar");
        box(x+214, y+226, 36, 36, 18, WHITE);
        text(x+224, y+252, 22, INK, 1, "B");
        text(x+261, y+253, 25, WHITE, 1, "No");
        return;
    }
    draw_pad(middle, y+82, here ? colors[i] : 0x343644, here ? WHITE : 0x5a5d6e);
    char line[48];
    snprintf(line, sizeof(line), "Jugador %d", i + 2);
    centered(middle, y+206, 34, busy ? WHITE : MUTED, 1, line);
    centered(middle, y+246, 26, busy ? WHITE : 0x7d8092, 0, busy ? card->kind : "Libre");
    if (card->state == PLAYER_AWAY) snprintf(line, sizeof(line), "Se le cortó la conexión");
    else if (!here) line[0] = 0;
    else if (!card->minutes) snprintf(line, sizeof(line), "Acaba de entrar");
    else if (card->minutes < 60) snprintf(line, sizeof(line), "Lleva %u min", card->minutes);
    else snprintf(line, sizeof(line), "Lleva %u h %u min", card->minutes / 60, card->minutes % 60);
    centered(middle, y+284, 22, card->state == PLAYER_AWAY ? 0xffbf46 : MUTED, 0, line);
}

void ui_draw_players(uint32_t *buffer, int stride_bytes, const ConnectionScreen *s, const PlayerList *players, int chosen,
                     bool asking) {
    start(buffer, stride_bytes);
    draw_header(s);
    text(64, 168, 34, WHITE, 1, "Jugadores");
    if (s->code[0]) {
        char line[40];
        snprintf(line, sizeof(line), "Código para entrar:  %s", s->code);
        text(1216 - text_width(25, 0, line), 167, 25, MUTED, 0, line);
    }
    for (int i = 0; i < UI_PLAYERS; i++) draw_card(i, &players->card[i], i == chosen, asking && i == chosen);
    char line[96] = "";
    if (!players->ready) snprintf(line, sizeof(line), s->running ? "Preguntando quién juega..." : "Enciende la transmisión para jugar con otros.");
    else if (players->out) snprintf(line, sizeof(line), players->out == 1 ? "Has sacado a 1 jugador. No puede entrar hasta que pulses X."
                                    : "Has sacado a %d jugadores. No pueden entrar hasta que pulses X.", players->out);
    else if (players->watching) snprintf(line, sizeof(line), players->watching == 1 ? "1 dispositivo más está mirando."
                                         : "%d dispositivos más están mirando.", players->watching);
    else snprintf(line, sizeof(line), "La consola es siempre el jugador 1.");
    text(64, 574, 24, MUTED, 0, line);
    box(64, 612, 1152, 2, 0, 0x30313e);
    if (players->card[chosen].state != PLAYER_FREE) key(64, "A", asking ? "Sí, sacar" : "Sacar");
    key(300, "B", asking ? "No" : "Volver");
    if (players->out && !asking) key(530, "X", "Dejar volver a entrar");
    key(1104, "+", "Salir");
}
