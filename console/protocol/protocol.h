// Protocolo LiteCast: WebSocket en ws://CONSOLA:8080/ws, con mensajes binarios. Enteros little-endian.
// De la consola al receptor, un LcHeader seguido de su contenido. Del receptor a la consola, LcInput:
// solo lo manda quien quiere jugar, y nada se acepta sin el código que muestra la consola.
#pragma once
#include <stdint.h>

#define LC_PORT        8080
#define LC_WEB_PORT    80           // El de los navegadores: en la TV basta con escribir la IP.
#define LC_MAX_VIEWERS 4

#define LC_VIDEO_MAX   0x54000u     // Mayor que el 0x32000 oficial: algunos fotogramas clave no caben ahí.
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
};

enum {
    LC_PLAYER_STARTING   = 0,  // Código correcto; la consola está creando el mando
    LC_PLAYER_READY      = 1,
    LC_PLAYER_BAD_CODE   = 2,
    LC_PLAYER_TOO_MANY   = 3,  // Demasiados códigos incorrectos: hay que esperar un minuto
    LC_PLAYER_BUSY       = 4,  // Ya juega otro dispositivo
    LC_PLAYER_WAITING    = 5,  // La consola está eligiendo mandos: el del móvil entra cuando pulse un botón
    LC_PLAYER_FAILED     = 6,  // No se pudo crear; `error` lleva el código Result
};

enum {
    LC_INPUT_JOIN  = 1,  // Pide ser el jugador 2, con `code`
    LC_INPUT_STATE = 2,  // Estado completo del mando: al cambiar, y al menos cada LC_INPUT_TIMEOUT_MS / 2
    LC_INPUT_LEAVE = 3,
};

#define LC_INPUT_TIMEOUT_MS 1000    // Sin noticias del jugador se sueltan todos sus botones.
#define LC_BUTTONS_MASK     0xFFFFu // A B X Y, sticks, L R ZL ZR, + -, cruceta. HOME y captura quedan fuera.

typedef struct __attribute__((packed)) {
    uint32_t type;
    uint32_t reserved;
    uint64_t timestamp_us;
} LcHeader;

typedef struct __attribute__((packed)) {
    uint32_t stream;  // LC_PKT_VIDEO o LC_PKT_AUDIO
    uint32_t code;    // Código Result de Horizon
} LcError;

typedef struct __attribute__((packed)) {
    uint32_t status;  // LC_PLAYER_*
    uint32_t error;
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

_Static_assert(sizeof(LcPlayer) == 8 && sizeof(LcInput) == 16, "LcInput");
_Static_assert(sizeof(LcHeader) == 16, "LcHeader");
_Static_assert(sizeof(LcError) == 8, "LcError");
