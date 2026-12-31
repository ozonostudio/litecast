#pragma once
// platform.h para el simulador: aquí lo que no se puede escribir en Swift (hilos y log variádico).
// La captura simulada está en mac/litecast-sim.

#include <stdbool.h>
#include <stdint.h>

extern uint32_t sim_code;       // El código de 8 números; si no se pone, sale de la dirección del Mac.
bool sim_take_key_request(void);  // ¿Ha pedido alguien un fotograma clave?
extern bool sim_one_player;     // El juego quita cualquier mando de más en cuanto llega.
extern int sim_choose_pads_ms;  // Si no es 0, un juego pide elegir mandos una vez, a los tantos milisegundos de conectarse.
