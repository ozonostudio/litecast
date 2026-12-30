#pragma once
#include <stddef.h>
#include <stdint.h>

#define WS_HEADER_MAX 10

// Respuesta a Sec-WebSocket-Key (RFC 6455): base64(sha1(key + GUID)), 28 caracteres más el nulo.
void ws_accept_key(const char *key, char out[29]);

// Escribe la cabecera de un mensaje binario justo antes de `payload`, que debe tener
// WS_HEADER_MAX bytes libres delante. Devuelve dónde empieza el mensaje.
uint8_t *ws_prepend_header(uint8_t *payload, size_t size);

// Saca el primer mensaje de un cliente que haya en `data` y lo deja descifrado en `*payload`.
// Devuelve los bytes que ocupa, 0 si todavía no está entero o -1 si no es uno de los que se
// admiten: cifrados, en una sola pieza y de hasta 125 bytes.
int ws_parse(uint8_t *data, size_t len, int *opcode, uint8_t **payload, size_t *size);
