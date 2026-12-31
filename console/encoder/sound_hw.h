// Copia del sonido final de un programa, sin la grabadora: el servicio audrec:u de la consola.
#pragma once
#include <switch.h>

#define SOUND_BLOCK  0x1000  // 1024 muestras estéreo de 16 bits a 48 kHz: unos 21 ms
#define SOUND_BLOCKS 6

typedef struct {
    Service manager, recorder;
    Event released;
    u8 *memory;
    u64 done[SOUND_BLOCKS];  // Bloques que ya entregó el sistema y aún no se han leído
    u32 done_count, done_next;
    struct { u32 rate, channels, format, state; } info;
} HwSound;

Result hw_sound_open(HwSound *sound, u64 process_id);  // De qué programa
void hw_sound_close(HwSound *sound);
Result hw_sound_read(HwSound *sound, void *block, u64 timeout_ns);
