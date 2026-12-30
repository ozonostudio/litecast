#include "sim_platform.h"
#include "connect_code.h"
#include "platform.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

struct start { void (*fn)(void *); };

static void *trampoline(void *arg) {
    struct start s = *(struct start *)arg;
    free(arg);
    s.fn(NULL);
    return NULL;
}

int plat_thread_start(int index, void (*fn)(void *)) {
    (void)index;
    pthread_t thread;
    struct start *s = malloc(sizeof(*s));
    s->fn = fn;
    return pthread_create(&thread, NULL, trampoline, s);
}

void plat_show_code(void) {
    static uint32_t shown = NO_CONNECT_CODE;
    uint32_t code = NO_CONNECT_CODE;
    struct ifaddrs *list = NULL;
    getifaddrs(&list);
    for (struct ifaddrs *i = list; i && code == NO_CONNECT_CODE; i = i->ifa_next)
        if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP))
            code = connect_code(ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr));
    freeifaddrs(list);
    if (code == shown)
        return;
    shown = code;
    char text[10] = "sin red";
    if (code != NO_CONNECT_CODE)
        connect_code_text(code, text);
    plat_log("codigo para conectarse: %s", text);
}

void plat_sleep_ms(uint32_t ms) {
    usleep(ms * 1000);
}

uint32_t plat_now_ms(void) {
    return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
}

void plat_log(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    fputs("[consola] ", stdout);
    vprintf(fmt, args);
    putchar('\n');
    fflush(stdout);
    va_end(args);
}

// Mando simulado. Solo el del móvil, como cuando la consola ya tiene un mando 1.
static pthread_mutex_t g_pad_lock = PTHREAD_MUTEX_INITIALIZER;
static Pads g_pads;
static bool g_open;
static LcPadPhase g_phase;
static uint32_t g_error, g_choose_ms;
static LcPad g_phone, g_shown;
static bool g_attached;
int sim_choose_pads_ms;

static bool attach(int pad, uint32_t *error) {
    (void)pad;
    *error = 0;
    usleep(100000);
    if (sim_choose_pads_ms && !g_choose_ms)
        g_choose_ms = plat_now_ms() + (uint32_t)sim_choose_pads_ms;
    return g_attached = true;
}

static void detach(int pad) {
    (void)pad;
    g_attached = false;
}

static bool send_state(int pad, const LcPad *state, uint32_t *error) {
    (void)pad;
    *error = g_attached ? 0 : 0x1c24ca;  // Lo que devuelve la consola con un mando que ya quitó.
    if (g_attached && memcmp(&g_shown, state, sizeof(g_shown))) {
        g_shown = *state;
        plat_log("mando: botones=%04x izquierdo=%d,%d derecho=%d,%d", state->buttons, state->lx, state->ly,
                 state->rx, state->ry);
    }
    return g_attached;
}

// Un juego abre la pantalla de elegir mandos durante dos segundos; al aceptar, el sistema los quita todos.
static bool simulate_choosing(void) {
    static bool was;
    uint32_t since = plat_now_ms() - g_choose_ms;
    bool now = g_choose_ms && since < 2000;
    if (was && !now)
        g_attached = false;
    return was = now;
}

static void *pad_thread(void *arg) {
    static const PadHardware hardware = { attach, detach, send_state };
    bool active = false;
    for (;; usleep(5000)) {
        pthread_mutex_lock(&g_pad_lock);
        bool open = g_open;
        LcPad states[NUM_PADS] = { [PAD_PHONE] = g_phone };
        pthread_mutex_unlock(&g_pad_lock);
        if (open && !active)
            pads_start(&g_pads, &hardware);
        if (!open && active) {
            pads_stop(&g_pads);
            plat_log("mandos retirados");
        }
        active = open;
        if (!active)
            continue;
        uint32_t error;
        PadConsole console = { .choosing = simulate_choosing(), .controllers = 1 + g_attached };
        LcPadPhase phase = pads_update(&g_pads, states, &console, plat_now_ms(), &error);
        pthread_mutex_lock(&g_pad_lock);
        if (g_open) {
            g_phase = phase;
            g_error = error;
        }
        pthread_mutex_unlock(&g_pad_lock);
    }
    return arg;
}

void plat_pad_open(void) {
    static pthread_t thread;
    if (!thread)
        pthread_create(&thread, NULL, pad_thread, NULL);
    pthread_mutex_lock(&g_pad_lock);
    if (!g_open)
        g_phase = LcPadStarting;
    g_open = true;
    pthread_mutex_unlock(&g_pad_lock);
}

void plat_pad_close(void) {
    pthread_mutex_lock(&g_pad_lock);
    g_open = false;
    g_phase = LcPadOff;
    pthread_mutex_unlock(&g_pad_lock);
}

LcPadPhase plat_pad_phase(uint32_t *error) {
    pthread_mutex_lock(&g_pad_lock);
    LcPadPhase phase = g_phase;
    *error = g_error;
    pthread_mutex_unlock(&g_pad_lock);
    return phase;
}

void plat_pad_set(const LcPad *pad) {
    pthread_mutex_lock(&g_pad_lock);
    g_phone = *pad;
    pthread_mutex_unlock(&g_pad_lock);
}
