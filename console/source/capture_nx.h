// Imagen de la pantalla capturada y codificada por LiteCast, sin la grabadora de la consola: a 60 fps, y también en HOME.
#pragma once
#include <switch.h>

// Todo se usa desde el hilo de vídeo, salvo las dos peticiones.
Result own_video_read(void *buf, size_t max, size_t *size, u64 *timestamp_us);  // Espera al siguiente fotograma
size_t own_video_config(void *buf, size_t max);
void own_video_close(void);
// Para que una captura en JPEG no se cruce con un reintento. Devuelve false si hay uno en marcha.
bool own_video_pause(void);
void own_video_resume(void);
bool own_video_troubled(void);
bool own_video_unready(void);  // La consola aún no ha preparado la captura
u32 own_video_gap_ms(void);  // El mayor hueco entre dos imágenes desde la última vez que se preguntó  // La última lectura falló: se está reintentando
void own_video_request_key(void);
void own_video_congested(void);
u32 own_video_kbps(void);
void own_video_limit(u32 kbps);  // 0: el normal
