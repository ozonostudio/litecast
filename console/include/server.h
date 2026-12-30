#pragma once
#include <stdint.h>

// Arranca los hilos de captura y atiende receptores. No retorna salvo que falle el arranque.
// `web_port` es opcional: si es 0 o el sistema no deja abrirlo, se sigue solo con `port`.
// `player_code` (0-9999) es lo que debe mandar un receptor para poder jugar.
int server_run(uint16_t port, uint16_t web_port, uint16_t player_code);
