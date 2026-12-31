#include "enc_rate.h"

#include <math.h>
#include <string.h>

#define FIRST_QP    30
#define MIN_BITRATE 3000000.0f  // Con menos, un juego en movimiento se ve borroso y los cortes siguen: el wifi calla del todo
#define FIRST_BITRATE 6000000.0f // Medido: empezar al máximo atasca el wifi de la consola en los primeros segundos
#define ONCE_S      2          // Un corte cuenta una vez, aunque se note en varios fotogramas seguidos
#define KEY_FRAMES  4          // Cuántos fotogramas normales puede ocupar uno clave: uno enorme vuelve a atascar el wifi
#define RISE_S      60         // Lo que tarda en volver de cero al techo...
#define CEILING_S   120        // ...y el techo, en volver al máximo

static float between(float value, float low, float high) {
    return value < low ? low : value > high ? high : value;
}

void enc_rate_init(EncRate *rate, uint32_t bitrate) {
    memset(rate, 0, sizeof(*rate));
    rate->max_bitrate = rate->ceiling = (float)bitrate;
    rate->bitrate = between(FIRST_BITRATE, MIN_BITRATE, rate->max_bitrate);
    rate->since_slow = ONCE_S * ENC_RATE_FPS;
    rate->qp = FIRST_QP;
}

int enc_rate_qp(const EncRate *rate, bool key) {
    const float frame = rate->bitrate / ENC_RATE_FPS;
    // Lo gastado de más se devuelve en medio segundo.
    const float budget = key ? frame * KEY_FRAMES : between(frame - rate->debt / 30, frame * 0.3f, frame * 2);
    const float cost = key ? rate->key_cost : rate->cost;
    if (cost <= 0)
        return rate->qp;
    int qp = (int)ceilf(6 * log2f(cost / budget));
    if (!key && qp < rate->qp - 1)
        qp = rate->qp - 1;  // Mejora poco a poco y empeora de golpe: así no hay picos
    return qp < ENC_QP_MIN ? ENC_QP_MIN : qp > ENC_QP_MAX ? ENC_QP_MAX : qp;
}

void enc_rate_done(EncRate *rate, bool key, int qp, uint32_t bits) {
    const float frame = rate->bitrate / ENC_RATE_FPS;
    const float cost = (float)bits * exp2f(qp / 6.0f);
    if (key) {
        rate->key_cost = cost;
    } else {
        const float weight = cost > rate->cost ? 0.7f : 0.1f;
        rate->cost += (cost - rate->cost) * weight;
        rate->qp = qp;
    }
    rate->debt = between(rate->debt + (float)bits - frame, -frame * 10, frame * ENC_RATE_FPS);
    rate->since_slow++;
    rate->ceiling = between(rate->ceiling + rate->max_bitrate / (CEILING_S * ENC_RATE_FPS), MIN_BITRATE, rate->max_bitrate);
    rate->bitrate = between(rate->bitrate + rate->max_bitrate / (RISE_S * ENC_RATE_FPS), MIN_BITRATE, rate->ceiling);
}

void enc_rate_limit(EncRate *rate, uint32_t bitrate) {
    rate->max_bitrate = between((float)bitrate, MIN_BITRATE, (float)bitrate);
    rate->bitrate = rate->ceiling = rate->max_bitrate;
}

void enc_rate_slow(EncRate *rate) {
    if (rate->since_slow < ONCE_S * ENC_RATE_FPS)
        return;  // Aún no se ha notado la bajada anterior
    rate->since_slow = 0;
    // Con lo que se atascó no se vuelve a probar enseguida: si no, la imagen se pararía una y otra vez.
    rate->ceiling = between(rate->bitrate * 0.85f, MIN_BITRATE, rate->max_bitrate);
    rate->bitrate = between(rate->bitrate * 0.7f, MIN_BITRATE, rate->max_bitrate);
}
