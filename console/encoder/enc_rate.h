// Elige la calidad de cada fotograma para no pasar de lo que admite la red. No usa nada de la consola.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ENC_RATE_FPS 60
#define ENC_QP_MIN   22  // Mejor que esto no se nota, y un cambio brusco de imagen ocuparía demasiado
#define ENC_QP_MAX   46

typedef struct {
    float bitrate, max_bitrate;  // Bits por segundo: el de ahora y el deseado
    float ceiling;               // Hasta dónde se deja subir por ahora: lo que aguanta el wifi
    float cost, key_cost;        // Lo que ocuparía un fotograma con QP 0; el doble por cada 6 menos de QP
    float debt;                  // Bits gastados de más últimamente
    int qp;                      // El último de los normales
    uint32_t since_slow;         // Fotogramas desde la última bajada
} EncRate;

void enc_rate_init(EncRate *rate, uint32_t bitrate);
int enc_rate_qp(const EncRate *rate, bool key);
void enc_rate_done(EncRate *rate, bool key, int qp, uint32_t bits);
void enc_rate_limit(EncRate *rate, uint32_t bitrate);  // Cambia el máximo sin empezar de nuevo
void enc_rate_slow(EncRate *rate);  // Algún receptor no da abasto: baja un escalón. Después se recupera poco a poco.
