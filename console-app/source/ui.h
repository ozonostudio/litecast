#pragma once
#include <stdbool.h>
#include <stdint.h>

#define UI_WIDTH 1280
#define UI_HEIGHT 720

typedef struct {
    bool running;
    uint32_t error;
    char address[16];
    char code[10];
    char url[64];
} ConnectionScreen;

bool ui_init(const unsigned char *system_font);
void ui_draw(uint32_t *buffer, int stride_bytes, const ConnectionScreen *screen);
