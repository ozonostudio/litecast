// Captura de la pantalla sin la grabadora: el sistema la deja en su propia memoria y el conversor la lee de ahí.
#pragma once
#include "enc_hw.h"

#define SCREEN_SLOTS     7
#define SCREEN_SLOT_SIZE 0x3C0000u  // 1280x720 en color, con las filas redondeadas a 768
#define SCREEN_SLOT      6          // HOME dibuja en los sitios 2, 3 y 4. Aquí está el logotipo del arranque.

typedef struct {
    HwBuffer memory;
    bool caps;
} HwScreen;

Result hw_screen_open(HwScreen *screen, HwEngine *vic);
void hw_screen_close(HwScreen *screen, HwEngine *vic);
// Vuelve cuando la imagen está completa: unos 5 ms si se pide justo al cambiar la pantalla.
Result hw_screen_capture(u32 slot, ViLayerStack stack, u64 timeout_ns);
Result hw_screen_convert(HwScreen *screen, HwConverter *converter, HwEngine *vic, u32 slot, const HwBuffer *output, u32 *us);
