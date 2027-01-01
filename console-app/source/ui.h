#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UI_WIDTH 1280
#define UI_HEIGHT 720

#define UI_PLAYERS 3  // Los que se conectan: 2, 3 y 4. El 1 es la consola.

typedef struct {
    enum { PLAYER_FREE, PLAYER_HERE, PLAYER_AWAY } state;
    unsigned minutes;
    char kind[24];
} PlayerCard;

typedef struct {
    bool ready;         // El módulo ha contestado
    int watching;       // Los que miran sin jugar
    int out;            // A cuántos se ha sacado
    PlayerCard card[UI_PLAYERS];
} PlayerList;

typedef struct {
    bool running;
    int playing;        // Cuántos juegan, para el botón
    uint32_t error;
    char address[16];
    char code[10];
    char url[64];
} ConnectionScreen;

bool ui_init(const unsigned char *system_font);
void ui_draw(uint32_t *buffer, int stride_bytes, const ConnectionScreen *screen);
// `chosen`: la tarjeta señalada; `asking`: se está preguntando si sacarlo.
void ui_draw_players(uint32_t *buffer, int stride_bytes, const ConnectionScreen *screen, const PlayerList *players, int chosen,
                     bool asking);
