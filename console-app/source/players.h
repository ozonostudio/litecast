// Quién juega, preguntado al módulo por la red de la propia consola. Solo contesta a quien pregunta desde ella.
#pragma once
#include "ui.h"

// `order`: "jugadores" solo pregunta; "sacar?N" saca al jugador N; "perdonar" deja volver a todos;
// "soltar" quita los mandos de todos, para apagar el módulo.
// `address` es la de la consola en el wifi, por si la dirección interna no vale. Tarda menos de un segundo aunque no conteste.
bool players_ask(const char *order, const char *address, PlayerList *list);
