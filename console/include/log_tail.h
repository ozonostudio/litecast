// Las últimas líneas del registro, en memoria, para leerlas por wifi en http://IP/registro. Quien lo use pone el cerrojo.
#pragma once
#include <string.h>

#define LOG_TAIL_MAX 8192

static char g_tail[LOG_TAIL_MAX];
static size_t g_tail_len;

// `line` acaba en salto de línea y es mucho más corta que LOG_TAIL_MAX.
static inline void log_tail_add(const char *line, size_t len) {
    if (g_tail_len + len > LOG_TAIL_MAX) {
        const char *next = memchr(g_tail + LOG_TAIL_MAX / 4, '\n', g_tail_len - LOG_TAIL_MAX / 4);
        const size_t drop = next ? (size_t)(next + 1 - g_tail) : g_tail_len;
        memmove(g_tail, g_tail + drop, g_tail_len -= drop);
    }
    memcpy(g_tail + g_tail_len, line, len);
    g_tail_len += len;
}
