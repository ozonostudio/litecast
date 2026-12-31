// Imagen de la pantalla capturada y codificada por LiteCast, sin la grabadora de la consola: a 60 fps, y también en HOME.
#pragma once
#include <switch.h>

// Todo se usa desde el hilo de vídeo, salvo las dos peticiones.
Result own_video_read(void *buf, size_t max, size_t *size, u64 *timestamp_us);  // Espera al siguiente fotograma
size_t own_video_config(void *buf, size_t max);
void own_video_close(void);
void own_video_request_key(void);
void own_video_congested(void);
u32 own_video_kbps(void);
void own_video_limit(u32 kbps);  // 0: el normal
