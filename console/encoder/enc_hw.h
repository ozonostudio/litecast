// Parte del codificador propio que habla con el chip de vídeo de la consola.
#pragma once
#include <switch.h>

#include "enc_setup.h"

typedef struct {
    NvMap map;
    void *data;     // NULL si la memoria es de otro proceso
    void *owned;
    u32 enc, vic;   // Dirección para cada motor, 0 si no se ha pedido
} HwBuffer;

typedef struct {
    NvChannel channel;
    u32 syncpt;
    u32 host_class;
    HwBuffer commands;
    u32 words;
    bool dead;      // No respondió: no se le manda nada más
} HwEngine;

Result hw_open(HwEngine *engine, const char *device, u32 host_class);
void hw_close(HwEngine *engine);

Result hw_alloc(HwBuffer *buffer, size_t size, bool blocks);
Result hw_import(HwBuffer *buffer, u32 nvmap_id);
Result hw_map(HwEngine *engine, HwBuffer *buffer, u32 *address);
void hw_free(HwBuffer *buffer, HwEngine *enc, HwEngine *vic);

void hw_begin(HwEngine *engine);
void hw_method(HwEngine *engine, u32 method, u32 value);
// Lanza las órdenes y espera a que terminen. `us` recibe lo que tardó.
Result hw_run(HwEngine *engine, u32 *us);

typedef struct {
    HwBuffer setup, status, history, coloc[2], mepred[2], rc, ref[2], bitstream;
    u32 last;       // Cuál de las dos referencias es la última
} HwEncoder;

#define HW_BITSTREAM_SIZE 0x100000

Result hw_encoder_init(HwEncoder *e, HwEngine *engine);
void hw_encoder_exit(HwEncoder *e, HwEngine *engine);
Result hw_encode(HwEncoder *e, HwEngine *engine, const HwBuffer *input, const EncVariant *variant,
                 const EncFrame *frame, EncStatus *status, u32 *us);

typedef struct {
    HwBuffer config;
} HwConverter;

Result hw_convert(HwConverter *c, HwEngine *engine, const HwBuffer *input, u32 input_offset, const VicSource *source,
                  const HwBuffer *output, u32 *us);
