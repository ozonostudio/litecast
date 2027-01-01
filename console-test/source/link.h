// Banco de pruebas por wifi: mientras la app está abierta, el Mac (scripts/run-test.py) puede mandarle una versión nueva,
// que se abre sola, y pedirle la prueba. El informe y los archivos vuelven por la misma conexión.
// Solo obedece a quien sepa la clave que sale en pantalla.
#pragma once
#include <stdbool.h>
#include <stddef.h>

typedef enum { LINK_NOTHING, LINK_CHANGED, LINK_RUN, LINK_RUN_SOUND, LINK_RUN_DELAY, LINK_RUN_SESSIONS, LINK_RELOAD } LinkEvent;

bool link_start(void);
void link_stop(void);
const char *link_address(void);
const char *link_key(void);
bool link_listening(void);
bool link_connected(void);
void link_let_go(void);                 // Pide a LiteCast que quite los mandos; hay que hacerlo antes de apagarlo
LinkEvent link_poll(void);              // No espera
void link_text(const char *text);
void link_folder(const char *folder);   // Manda todos los archivos de la carpeta y avisa de que la prueba terminó
