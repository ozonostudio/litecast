// Lo que server.c necesita del sistema. En la consola lo implementa platform_nx.c;
// en el Mac, el simulador.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include "../pads/pads.h"

typedef enum { LcStreamVideo = 0, LcStreamAudio = 1 } LcStream;

// Bloquea hasta tener datos. Devuelve 0 si va bien o un código de error.
// Se llama desde un hilo por stream. Los SPS/PPS no se devuelven aquí, sino en plat_video_config.
uint32_t plat_capture_read(LcStream stream, void *buf, size_t max, size_t *size, uint64_t *timestamp_us);

// SPS+PPS en Annex B del vídeo en curso; devuelve los bytes escritos. Se llama desde el hilo de vídeo.
size_t plat_video_config(void *buf, size_t max);

enum { LC_THREAD_VIDEO, LC_THREAD_AUDIO, LC_THREAD_SENDER, LC_NUM_THREADS };

// Crea un hilo que dura toda la vida del proceso. Devuelve 0 si va bien.
int plat_thread_start(int thread, void (*fn)(void *));

// Mando virtual del jugador 2. Abrir y cerrar no esperan: el avance se consulta con plat_pad_phase.
void plat_pad_open(void);  // Si falló antes, lo intenta de nuevo.
void plat_pad_close(void);
LcPadPhase plat_pad_phase(uint32_t *error);
void plat_pad_set(const LcPad *pad);

// Deja a la vista el código para conectarse, que cambia con la dirección de la consola. Se llama cada pocos segundos.
void plat_show_code(void);

void plat_sleep_ms(uint32_t ms);
uint32_t plat_now_ms(void);  // Reloj que nunca retrocede; da la vuelta cada 49 días.
void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
