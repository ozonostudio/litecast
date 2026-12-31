// Parte común del codificador propio: prepara las órdenes del chip y comprueba su resultado.
// No usa nada de la consola, así que se prueba también en el ordenador.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ENC_W            1280
#define ENC_H            720
#define ENC_BLOCK_GOBS   2         // Altura de bloque de la imagen de entrada, en GOB de 8 líneas
#define ENC_LUMA_ROWS    736       // Donde la grabadora de la consola pone el color, contado en líneas
#define ENC_CHROMA_ROWS  384
#define ENC_LUMA_SIZE    (ENC_W * ENC_LUMA_ROWS)
#define ENC_NV12_SIZE    (ENC_LUMA_SIZE + ENC_W * ENC_CHROMA_ROWS)
#define ENC_REF_LUMA     (ENC_W * ENC_H)
#define ENC_REF_SIZE     (ENC_REF_LUMA + ENC_W * 368)  // 360 líneas de color redondeadas a 16
#define ENC_BLOCKS       (ENC_W / 16 * (ENC_H / 16))
#define ENC_HISTORY_SIZE 706560    // Lo que pide el chip a 1280x720: con menos se queda parado.
#define ENC_SETUP_SIZE   0x1000
#define ENC_STATUS_SIZE  0x1000

typedef struct {
    bool idr;
    uint32_t index;          // Fotogramas desde el último IDR
    uint32_t idr_id;
    int qp;                  // 0 (mejor) a 51 (peor)
    uint32_t bitstream_size;
} EncFrame;

typedef struct {
    uint32_t error, ucode_error, bits, cycles, intra, inter, qp;
} EncStatus;

// Rellena ENC_SETUP_SIZE bytes, alineados a 256.
void enc_setup(void *out, const EncFrame *frame);
EncStatus enc_status(const void *status);
// ¿Salió bien el fotograma?
bool enc_ok(const EncStatus *status);
// SPS y PPS a juego con enc_setup(). Devuelve su tamaño.
size_t enc_headers(uint8_t *out, size_t max);

// Posición de un byte en una imagen por bloques. `pitch` en bytes, múltiplo de 64.
size_t bl_offset(uint32_t x, uint32_t y, uint32_t pitch, uint32_t block_gobs);

// Imagen de prueba: formas de color sobre un degradado que se mueve con `t`.
void test_rgba(uint32_t x, uint32_t y, uint32_t t, uint8_t rgba[4]);
void test_yuv(uint32_t x, uint32_t y, uint32_t t, uint8_t yuv[3]);
void test_nv12(uint8_t *out, uint32_t t);
// Parecido (PSNR, en centésimas de dB) entre la imagen que reconstruyó el chip y la de prueba.
int enc_match(const uint8_t *reference, uint32_t t);

// Configuración del conversor de imagen (VIC): de RGBA a NV12 por bloques de ENC_W x ENC_H.
#define VIC_CONFIG_SIZE 0x1000
typedef struct {
    uint32_t width, height, pitch, rows;  // `rows`: líneas en memoria
    bool linear;                          // En filas seguidas, sin bloques
    uint32_t block_gobs_log2;
    uint32_t cache_width;                 // Forma de los trozos que lee de memoria: 1: 32x8, 2: 64x4, 3: 128x2 bytes
    uint32_t format;                      // 31: A8B8G8R8, 32: A8R8G8B8
    bool to_yuv;                          // Convierte el color; si no, copia los componentes tal cual
} VicSource;
size_t vic_setup(void *out, const VicSource *source);
