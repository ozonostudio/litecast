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

// Nadie mira: se puede soltar lo que ocupe la captura. Se llama desde el mismo hilo, varias veces por segundo.
void plat_capture_idle(LcStream stream);

// Peticiones de los receptores, desde cualquier hilo: un fotograma clave cuanto antes, o menos calidad porque la red de
// alguno no da abasto. Si la fuente del vídeo no lo admite, no hacen nada.
void plat_video_request_key(void);
void plat_video_congested(void);
uint32_t plat_video_kbps(void);        // Calidad de ahora; 0 si no se sabe
uint32_t plat_video_gap_ms(void);      // El mayor hueco entre dos imágenes desde la última pregunta
int plat_wifi_bars(void);              // Señal, de 0 a 3; -1 si no se sabe
void plat_video_limit(uint32_t kbps);  // Tope de calidad; 0 para el normal

// SPS+PPS en Annex B del vídeo en curso; devuelve los bytes escritos. Se llama desde el hilo de vídeo.
size_t plat_video_config(void *buf, size_t max);

// Captura la pantalla tal como se ve, en JPEG y sin la grabadora: vale en HOME, en los menús y en cualquier juego.
// Tarda unas decenas de milisegundos y carga la consola. Devuelve 0 si va bien o un código de error; con 0 y sin tamaño,
// ahora no toca.
uint32_t plat_screen_read(void *buf, size_t max, size_t *size);
void plat_screen_close(void);  // Hasta la próxima captura

enum { LC_THREAD_VIDEO, LC_THREAD_AUDIO, LC_THREAD_SENDER, LC_THREAD_SCREEN, LC_NUM_THREADS };

// Crea un hilo que dura toda la vida del proceso. Devuelve 0 si va bien.
uint64_t plat_now_us(void);  // El mismo reloj que timestamp_us
int plat_thread_start(int thread, void (*fn)(void *));

// Mandos virtuales de los jugadores a distancia: `player` va de 0 a LC_MAX_PLAYERS - 1. Abrir y cerrar no esperan:
// el avance se consulta con plat_pad_phase.
void plat_pad_open(int player);  // Si falló antes, lo intenta de nuevo.
void plat_pad_close(int player);
LcPadPhase plat_pad_phase(int player, uint32_t *error);
void plat_pad_set(int player, const LcPad *pad);

// Deja a la vista el código para conectarse, que cambia con la dirección de la consola. Se llama cada pocos segundos.
void plat_show_code(void);
uint32_t plat_code(void);              // El código de 8 números que hay que saber para jugar

void plat_sleep_ms(uint32_t ms);
uint32_t plat_now_ms(void);  // Reloj que nunca retrocede; da la vuelta cada 49 días.
void plat_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
size_t plat_log_copy(char *out, size_t max);  // Las últimas líneas; devuelve cuántos bytes
