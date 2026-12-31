#include "sim_platform.h"
#include "connect_code.h"
#include "log_tail.h"
#include "platform.h"

#include <stdatomic.h>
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

// La calidad del simulador es fija.
void plat_capture_idle(LcStream stream) {
    (void)stream;
}

static atomic_bool g_key_wanted;

void plat_video_request_key(void) {
    atomic_store(&g_key_wanted, true);
}

bool sim_take_key_request(void) {
    return atomic_exchange(&g_key_wanted, false);
}

void plat_video_congested(void) {
    static atomic_uint last_ms;
    const uint32_t now = plat_now_ms();
    if (now - atomic_load(&last_ms) < 500)
        return;
    atomic_store(&last_ms, now);
    plat_log("el wifi se atasca: baja la calidad");
}

uint32_t plat_video_kbps(void) {
    return 0;
}

uint32_t plat_video_gap_ms(void) {
    return 0;
}

int plat_wifi_bars(void) {
    return -1;
}

void plat_video_limit(uint32_t kbps) {
    plat_log("tope de calidad: %u kbps", kbps);
}

uint32_t sim_code = NO_CONNECT_CODE;

uint32_t plat_code(void) {
    return sim_code;
}

void plat_show_code(void) {
    static bool shown;
    if (shown)
        return;
    shown = true;
    if (sim_code == NO_CONNECT_CODE) {
        struct ifaddrs *list = NULL;
        uint32_t ip = 0;
        getifaddrs(&list);
        for (struct ifaddrs *i = list; i && (!ip || ip >> 24 == 127); i = i->ifa_next)
            if (i->ifa_addr && i->ifa_addr->sa_family == AF_INET && (i->ifa_flags & IFF_UP))
                ip = ntohl(((struct sockaddr_in *)i->ifa_addr)->sin_addr.s_addr);
        freeifaddrs(list);
        sim_code = connect_code(ip, arc4random());
    }
    char text[10];
    connect_code_text(sim_code, text);
    plat_log("codigo: %s", text);
}

void plat_sleep_ms(uint32_t ms) {
    usleep(ms * 1000);
}

uint64_t plat_now_us(void) {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000;
}

uint32_t plat_now_ms(void) {
    return (uint32_t)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / 1000000);
}

static pthread_mutex_t g_log_lock = PTHREAD_MUTEX_INITIALIZER;

void plat_log(const char *fmt, ...) {
    char line[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(line, sizeof(line) - 1, fmt, args);
    va_end(args);
    strcat(line, "\n");
    pthread_mutex_lock(&g_log_lock);
    printf("[consola] %s", line);
    fflush(stdout);
    log_tail_add(line, strlen(line));
    pthread_mutex_unlock(&g_log_lock);
}

size_t plat_log_copy(char *out, size_t max) {
    pthread_mutex_lock(&g_log_lock);
    const size_t len = g_tail_len < max ? g_tail_len : max;
    memcpy(out, g_tail, len);
    pthread_mutex_unlock(&g_log_lock);
    return len;
}

// Mando simulado. Solo el del móvil, como cuando la consola ya tiene un mando 1.
static pthread_mutex_t g_pad_lock = PTHREAD_MUTEX_INITIALIZER;
static Pads g_pads;
static bool g_wanted[LC_MAX_PLAYERS], g_attached[NUM_PADS];
static PadResult g_results[LC_MAX_PLAYERS];
static LcPad g_phones[LC_MAX_PLAYERS], g_shown[NUM_PADS];
static uint32_t g_choose_ms;
int sim_choose_pads_ms;
bool sim_one_player;

static bool attach(int pad, uint32_t *error) {
    *error = 0;
    usleep(100000);
    if (sim_choose_pads_ms && !g_choose_ms)
        g_choose_ms = plat_now_ms() + (uint32_t)sim_choose_pads_ms;
    return g_attached[pad] = true;
}

static void detach(int pad) {
    g_attached[pad] = false;
}

static bool send_state(int pad, const LcPad *state, uint32_t *error) {
    if (sim_one_player)
        g_attached[pad] = false;
    *error = g_attached[pad] ? 0 : 0x1c24ca;  // Lo que devuelve la consola con un mando que ya quitó.
    if (g_attached[pad] && memcmp(&g_shown[pad], state, sizeof(*state))) {
        g_shown[pad] = *state;
        plat_log("mando %d: botones=%04x izquierdo=%d,%d derecho=%d,%d", pad + 1, state->buttons, state->lx, state->ly,
                 state->rx, state->ry);
    }
    return g_attached[pad];
}

// Un juego abre la pantalla de elegir mandos durante dos segundos; al aceptar, el sistema los quita todos.
static bool simulate_choosing(void) {
    static bool was;
    uint32_t since = plat_now_ms() - g_choose_ms;
    bool now = g_choose_ms && since < 2000;
    if (was && !now)
        memset(g_attached, 0, sizeof(g_attached));
    return was = now;
}

// Los controles de la propia consola no se simulan: aquí solo hay un mando de verdad, que siempre está.
static void *pad_thread(void *arg) {
    static const PadHardware hardware = { attach, detach, send_state };
    bool active = false;
    for (;; usleep(5000)) {
        bool wanted[LC_MAX_PLAYERS], any = false;
        LcPad states[NUM_PADS] = {0};
        PadResult results[LC_MAX_PLAYERS];
        pthread_mutex_lock(&g_pad_lock);
        for (int i = 0; i < LC_MAX_PLAYERS; i++) {
            any |= wanted[i] = g_wanted[i];
            states[PAD_PHONE + i] = g_phones[i];
        }
        pthread_mutex_unlock(&g_pad_lock);
        if (any && !active)
            pads_start(&g_pads, &hardware);
        if (!any && active) {
            pads_stop(&g_pads);
            plat_log("mandos retirados");
        }
        active = any;
        if (!active)
            continue;
        PadConsole console = { .choosing = simulate_choosing(), .controllers = 1 };
        for (int i = 0; i < NUM_PADS; i++)
            console.controllers += g_attached[i];
        pads_update(&g_pads, states, wanted, &console, plat_now_ms(), results);
        pthread_mutex_lock(&g_pad_lock);
        for (int i = 0; i < LC_MAX_PLAYERS; i++)
            if (wanted[i] && g_wanted[i])
                g_results[i] = results[i];
        pthread_mutex_unlock(&g_pad_lock);
    }
    return arg;
}

void plat_pad_open(int player) {
    static pthread_t thread;
    if (!thread)
        pthread_create(&thread, NULL, pad_thread, NULL);
    pthread_mutex_lock(&g_pad_lock);
    if (!g_wanted[player])
        g_results[player] = (PadResult){ LcPadStarting, 0 };
    g_wanted[player] = true;
    pthread_mutex_unlock(&g_pad_lock);
}

void plat_pad_close(int player) {
    pthread_mutex_lock(&g_pad_lock);
    g_wanted[player] = false;
    g_results[player] = (PadResult){ LcPadOff, 0 };
    pthread_mutex_unlock(&g_pad_lock);
}

LcPadPhase plat_pad_phase(int player, uint32_t *error) {
    pthread_mutex_lock(&g_pad_lock);
    PadResult result = g_results[player];
    pthread_mutex_unlock(&g_pad_lock);
    *error = result.error;
    return result.phase;
}

void plat_pad_set(int player, const LcPad *pad) {
    pthread_mutex_lock(&g_pad_lock);
    g_phones[player] = *pad;
    pthread_mutex_unlock(&g_pad_lock);
}
