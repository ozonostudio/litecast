// Protocolo LiteCast: WebSocket en ws://CONSOLA:8080/ws, con mensajes binarios. Enteros little-endian.
// De la consola al receptor, un LcHeader seguido de su contenido. Del receptor a la consola, LcInput:
// solo lo manda quien quiere jugar, y nada se acepta sin el código que muestra la consola.
#pragma once
#include <stdint.h>

#define LC_PORT        8080
#define LC_WEB_PORT    80           // El de los navegadores: en la TV basta con escribir la IP.
#define LC_MAX_VIEWERS 4
#define LC_MAX_PLAYERS 3          // Mandos a distancia a la vez. Con la consola suman cuatro jugadores.

#define LC_VIDEO_MAX   0x54000u     // Mayor que el 0x32000 oficial: algunos fotogramas clave no caben ahí.
#define LC_SCREEN_MAX  0x80000u     // Lo que reserva la propia consola para una captura.
#define LC_AUDIO_MAX   0x1000u      // 1024 muestras estéreo de 16 bits a 48 kHz (~21 ms).

enum {
    LC_PKT_VIDEO  = 1,  // Una unidad NAL H.264 (Annex B), 1280x720 a 30 o 60 fps: el ritmo va en timestamp_us. Empieza en
                        // un fotograma clave, y salta a otro si el receptor se retrasa mucho.
    LC_PKT_AUDIO  = 2,  // PCM s16le estéreo a 48 kHz
    LC_PKT_CONFIG = 3,  // SPS + PPS (Annex B), antes de cada fotograma clave
    LC_PKT_PING   = 4,  // Sin contenido, uno por segundo
    LC_PKT_ERROR  = 5,  // LcError
    LC_PKT_FULL   = 6,  // Ya hay LC_MAX_VIEWERS receptores; la consola cierra a continuación
    LC_PKT_PLAYER = 7,  // LcPlayer, solo a quien pidió jugar: en respuesta y cada vez que cambia
    LC_PKT_SCREEN = 8,  // La pantalla entera en JPEG, mientras no hay vídeo: HOME, menús y juegos que no dejan grabar.
                        // Deja de valer en cuanto llega un LC_PKT_VIDEO, que entonces es siempre un fotograma clave.
    LC_PKT_CLOCK  = 9,  // Respuesta a LC_INPUT_CLOCK: su mismo número (u32), y en timestamp_us la hora de la consola
};

enum {
    LC_PLAYER_STARTING   = 0,  // Código correcto; la consola está creando el mando
    LC_PLAYER_READY      = 1,
    LC_PLAYER_BAD_CODE   = 2,
    LC_PLAYER_TOO_MANY   = 3,  // Demasiados códigos incorrectos: hay que esperar un minuto
    LC_PLAYER_BUSY       = 4,  // Todos los puestos ocupados, u otro dispositivo se quedó con el suyo
    LC_PLAYER_WAITING    = 5,  // La consola está eligiendo mandos: el del móvil entra cuando pulse un botón
    LC_PLAYER_FAILED     = 6,  // No se pudo crear; `error` lleva el código Result
    LC_PLAYER_KICKED     = 7,  // Lo han sacado desde la consola, y no puede volver hasta que allí le dejen
};

enum {
    LC_INPUT_JOIN  = 1,  // Pide jugar, con el código de 8 números (lc_input_code). En pad.buttons va un número que el dispositivo repite siempre, para
                         // recuperar su puesto tras un corte; 0 si no lo usa.
    LC_INPUT_STATE = 2,  // Estado completo del mando: al cambiar, y al menos cada LC_INPUT_TIMEOUT_MS / 2
    LC_INPUT_LEAVE = 3,
    LC_INPUT_MEDIA = 4,  // `code` 0: no quiere imagen ni sonido, solo hacer de mando. 1: los quiere. No necesita código.
    LC_INPUT_CLOCK = 5,   // Pregunta la hora de la consola, la misma con la que se marcan imagen y sonido. Con ella el
                          // receptor sabe cuánto tarda de verdad en enseñar cada cosa. En pad.buttons, un número suyo.
    LC_INPUT_REPORT = 6,  // Ese retraso, para poder verlo en /estado: en `code` el de la imagen, en pad.lx el del sonido y
                          // en pad.ly la reserva, en milisegundos (0: no se sabe); en pad.rx, las imágenes que enseñó en el último segundo.
                          // En pad.ry, la mayor pausa entre dos imágenes del último segundo, y en pad.buttons la mayor
                          // pausa sin que llegara nada (16 bits bajos) y lo que tarda una pregunta en ir y volver.
    LC_INPUT_QUALITY = 7, // Con el código (lc_input_code): tope de calidad en kbps (pad.buttons), 0 para el normal.
    LC_INPUT_PAUSE = 9,   // La imagen se ha parado: en `code` cuántos ms, y para saber por qué, en pad.lx los ms que le
                          // quedaban guardados, en pad.ly los que pasó sin recibir imagen, en pad.rx los que hace de la
                          // última completa, y en pad.buttons los que hace que borró lo ya visto (16 bits bajos) y que saltó.
    LC_INPUT_KEY = 8,     // Se ha quedado atrás y necesita una imagen completa para ponerse al día. No necesita código.
};

#define LC_ASLEEP 0xFFFFFFFFu     // En LcError.code: la consola duerme y no hay imagen hasta que despierte. Uno por segundo.
#define LC_TAKEN  0xFFFFFFFEu     // Otro programa de la consola tiene ocupada la captura de la pantalla. Se repite igual.

#define LC_INPUT_TIMEOUT_MS 1000    // Sin noticias del jugador se sueltan todos sus botones.
#define LC_BUTTONS_MASK     0xFFFFu // A B X Y, sticks, L R ZL ZR, + -, cruceta. HOME y captura quedan fuera.

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp_us;
} LcHeader;

typedef struct __attribute__((packed)) {
    uint32_t stream;  // LC_PKT_VIDEO, LC_PKT_AUDIO o LC_PKT_SCREEN
    uint32_t code;    // Código Result de Horizon
} LcError;

typedef struct __attribute__((packed)) {
    uint32_t status;  // LC_PLAYER_*
    uint32_t error;
    uint32_t number;  // Qué jugador es: 2, 3 o 4. 0 si no tiene puesto.
} LcPlayer;

typedef struct __attribute__((packed)) {
    uint32_t buttons;         // Los bits de HidNpadButton
    int16_t lx, ly, rx, ry;   // ±32767; positivo es derecha y arriba
} LcPad;

typedef struct __attribute__((packed)) {
    uint16_t type;  // LC_INPUT_*
    uint16_t code;
    LcPad pad;
} LcInput;

// El código no cabe en 16 bits: los bajos van en `code` y los altos en pad.lx.
static inline uint32_t lc_input_code(const LcInput *input) {
    return input->code | (uint32_t)(uint16_t)input->pad.lx << 16;
}

_Static_assert(sizeof(LcPlayer) == 12 && sizeof(LcInput) == 16, "LcInput");
_Static_assert(sizeof(LcHeader) == 16, "LcHeader");
_Static_assert(sizeof(LcError) == 8, "LcError");
