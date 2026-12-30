// Servidor de la consola: entrega el reproductor web en / y el vídeo por WebSocket en /ws.
#include "server.h"
#include "platform.h"
#include "protocol.h"
#include "websocket.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define MAX_CONNS          (LC_MAX_VIEWERS + 4)
#define STALL_MS           3000   // Un receptor que no termina ni un paquete en este tiempo ya no está.
#define LATE_MS            400    // Con más retraso que esto, salta al último fotograma clave si ya lo hay.
#define BURST_MS           20     // Una ráfaga acaba cuando pasa esto sin llegar otro fotograma.
#define QUEUE_BYTES        0xC0000u  // Cerca de un segundo de vídeo y sonido
#define QUEUE_PACKETS      256u      // Potencia de dos: los números de paquete dan la vuelta.
#define REQUEST_TIMEOUT_MS 10000  // Los navegadores abren conexiones de reserva y tardan en usarlas.
#define PING_INTERVAL_MS   1000
#define SUSPEND_GAP_MS     10000
#define MAX_LISTENERS      2
#define PLAYER_GRACE_MS    60000  // Si el jugador se desconecta, su mando espera este tiempo antes de quitarse.
#define MAX_BAD_CODES      5
#define BAD_CODES_WAIT_MS  60000

#ifdef __clang__
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static const uint8_t g_page[] = {
#embed "../web/player.html"
};

typedef enum { CONN_FREE, CONN_REQUEST, CONN_CLOSING, CONN_VIEWER, CONN_DEAD } ConnState;  // CLOSING: termina de enviar y se cierra

typedef struct {
    ConnState state;
    int fd;
    bool viewer;  // Cuenta en g_viewers
    uint32_t since_ms;
    size_t len;
    char request[2048];

    // Lo que falta por enviarle: primero lo suyo (respuestas y avisos), después la página y después la cola común.
    uint8_t own[512];
    size_t own_len, own_sent;
    const uint8_t *body;
    size_t body_left;
    uint32_t next;     // Paquete de la cola por el que va
    size_t sent;       // Bytes ya enviados de ese paquete
    bool synced;       // Ya recibió un fotograma clave
    bool blocked;      // No admite más por ahora: lo sigue el hilo de envío
    bool stalled;      // No termina de recibir ningún paquete desde `stalled_ms`
    uint32_t stalled_ms;
    unsigned skips;    // Veces que saltó por ir con retraso
} Conn;

// El hilo principal abre y cierra conexiones; los demás solo envían y marcan CONN_DEAD.
// Todo acceso a g_conns y a la cola se hace con g_lock tomado, y ningún envío espera con él tomado.
static Conn g_conns[MAX_CONNS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_blocked = PTHREAD_COND_INITIALIZER;
static atomic_int g_viewers;

// Cola común: cada paquete se guarda una vez, ya listo para enviar, y cada receptor lo lee a su ritmo.
// El que se queda atrás pierde imágenes él solo; los demás no lo notan.
typedef struct {
    uint32_t offset, size, at_ms;
    bool video, key;
} Packet;

static struct {
    uint8_t data[QUEUE_BYTES];
    Packet packets[QUEUE_PACKETS];
    uint32_t first, end;  // Paquetes guardados: desde `first` hasta antes de `end`
    uint32_t write;       // Dónde va el siguiente en `data`
    uint32_t key;         // El CONFIG que precede al último fotograma clave
    bool has_key;
    bool burst;           // Está llegando de golpe lo que la consola tenía guardado: aún no se envía nada
    uint32_t burst_ms;
} g_queue;

// Quién juega. Todo esto lo usa solo el hilo principal.
static struct {
    uint16_t code;
    Conn *conn;             // NULL si no hay nadie
    bool pad_open;
    LcPadPhase told_phase;  // Lo último que se le dijo al jugador
    bool released;          // Ya se soltaron los botones por falta de noticias
    uint32_t last_input_ms, left_ms;
    int bad_codes;
    uint32_t bad_code_ms;
} g_player;

// Reserva para la cabecera WebSocket + LcHeader delante del contenido, y así enviar sin copiar.
#define PREFIX (WS_HEADER_MAX + sizeof(LcHeader))
static uint8_t g_video[PREFIX + LC_VIDEO_MAX];
static uint8_t g_audio[PREFIX + LC_AUDIO_MAX];

// MARK: Envío

static bool before(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) < 0;
}

static Packet *packet(uint32_t number) {
    return &g_queue.packets[number % QUEUE_PACKETS];
}

static bool key_available(void) {
    return g_queue.has_key && !before(g_queue.key, g_queue.first);
}

// Lo que ocupa en la cola lo que aún no ha recibido.
static uint32_t backlog(const Conn *c) {
    if (c->next == g_queue.end)
        return 0;
    uint32_t offset = packet(c->next)->offset;
    return g_queue.write > offset ? g_queue.write - offset : g_queue.write + QUEUE_BYTES - offset;
}

// Deja en c->next el siguiente paquete que le toca. Devuelve false si está al día.
static bool find_packet(Conn *c) {
    if (c->sent) {
        if (!before(c->next, g_queue.first))
            return true;
        c->state = CONN_DEAD;  // Se quedó a medias de un paquete que ya no está: la conexión no sirve.
        return false;
    }
    if (g_queue.burst && plat_now_ms() - g_queue.burst_ms < BURST_MS)
        return false;
    if (before(c->next, g_queue.first)) {
        c->next = g_queue.first;
        c->synced = false;
    }
    if (c->next == g_queue.end)
        return false;
    bool late = plat_now_ms() - packet(c->next)->at_ms > LATE_MS;
    if ((late || !c->synced) && key_available() && before(c->next, g_queue.key)) {
        c->skips += c->synced;
        c->next = g_queue.key;
    }
    if (backlog(c) > QUEUE_BYTES / 2) {
        // Se suelta el atraso y espera al próximo fotograma clave. La otra mitad de la cola es el margen
        // para que un paquete a medio enviar no se borre antes de terminar.
        c->skips += c->synced;
        c->next = g_queue.end;
        c->synced = false;
    }
    for (; c->next != g_queue.end; c->next++) {
        const Packet *p = packet(c->next);
        c->synced |= p->key;
        if (!p->video || c->synced)
            return true;
    }
    return false;
}

// Envía todo lo que el receptor admita sin esperar. Con g_lock tomado.
static void push(Conn *c) {
    c->blocked = false;
    while (c->state == CONN_VIEWER || c->state == CONN_CLOSING) {
        const uint8_t *data;
        size_t left;
        if (!c->sent && c->own_len) {
            data = c->own + c->own_sent;
            left = c->own_len - c->own_sent;
        } else if (c->body_left) {
            data = c->body;
            left = c->body_left;
        } else if (c->state == CONN_CLOSING) {
            shutdown(c->fd, SHUT_WR);
            c->state = CONN_DEAD;
            return;
        } else if (find_packet(c)) {
            data = g_queue.data + packet(c->next)->offset + c->sent;
            left = packet(c->next)->size - c->sent;
        } else {
            return;
        }
        ssize_t n = send(c->fd, data, left, 0);
        if (n < 0 && errno == EINTR)
            continue;
        uint32_t now = plat_now_ms();
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!c->stalled)
                c->stalled_ms = now;
            c->stalled = true;
            if (now - c->stalled_ms > STALL_MS) {
                c->state = CONN_DEAD;
                return;
            }
            c->blocked = true;
            pthread_cond_signal(&g_blocked);
            return;
        }
        if (n <= 0) {
            c->state = CONN_DEAD;
            return;
        }
        if (!c->sent && c->own_len) {
            c->own_sent += (size_t)n;
            if (c->own_sent < c->own_len)
                continue;
            c->own_len = c->own_sent = 0;
            c->stalled = false;
        } else if (c->body_left) {
            c->body += n;
            c->body_left -= (size_t)n;
            c->stalled = false;
        } else if ((c->sent += (size_t)n) == packet(c->next)->size) {
            c->sent = 0;
            c->next++;
            c->stalled = false;
        }
    }
}

// Sigue a los receptores que no admitían más, para que los hilos de captura no los esperen.
static void sender_thread(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_lock);
    for (;;) {
        struct pollfd fds[MAX_CONNS];
        int count = 0;
        for (int i = 0; i < MAX_CONNS; i++) {
            const Conn *c = &g_conns[i];
            if (c->blocked && (c->state == CONN_VIEWER || c->state == CONN_CLOSING))
                fds[count++] = (struct pollfd){ .fd = c->fd, .events = POLLOUT };
        }
        if (!count) {
            pthread_cond_wait(&g_blocked, &g_lock);
            continue;
        }
        pthread_mutex_unlock(&g_lock);
        if (poll(fds, count, 20) < 0)
            plat_sleep_ms(5);
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_CONNS; i++)
            if (g_conns[i].blocked)
                push(&g_conns[i]);
    }
}

// Añade algo solo para este receptor. Con g_lock tomado.
static void send_own(Conn *c, const void *data, size_t size) {
    if (c->own_len + size > sizeof(c->own)) {
        c->state = CONN_DEAD;  // Lleva demasiado sin leer nada.
        return;
    }
    memcpy(c->own + c->own_len, data, size);
    c->own_len += size;
}

static void send_own_packet(Conn *c, uint32_t type, const void *content, size_t size) {
    uint8_t buf[PREFIX + 16];
    LcHeader header = { .type = type };
    memcpy(buf + WS_HEADER_MAX, &header, sizeof(header));
    if (size)
        memcpy(buf + PREFIX, content, size);
    uint8_t *start = ws_prepend_header(buf + WS_HEADER_MAX, sizeof(header) + size);
    send_own(c, start, (size_t)(buf + PREFIX + size - start));
}

static void drop_oldest(void) {
    g_queue.first++;
}

// Guarda sitio seguido para un paquete, a costa de los más antiguos.
static uint8_t *make_room(uint32_t size) {
    if (g_queue.write + size > QUEUE_BYTES) {
        while (g_queue.first != g_queue.end && packet(g_queue.first)->offset >= g_queue.write)
            drop_oldest();
        g_queue.write = 0;
    }
    while (g_queue.first != g_queue.end) {
        const Packet *p = packet(g_queue.first);
        bool overlaps = p->offset < g_queue.write + size && g_queue.write < p->offset + p->size;
        if (!overlaps && g_queue.end - g_queue.first < QUEUE_PACKETS)
            break;
        drop_oldest();
    }
    return g_queue.data + g_queue.write;
}

// Manda lo mismo a todos. `buf` empieza con PREFIX bytes libres. Con g_lock tomado.
static void broadcast(uint32_t type, bool key, uint8_t *buf, size_t size, uint64_t ts) {
    if (!atomic_load(&g_viewers))
        return;
    LcHeader header = { .type = type, .timestamp_us = ts };
    memcpy(buf + WS_HEADER_MAX, &header, sizeof(header));
    uint8_t *start = ws_prepend_header(buf + WS_HEADER_MAX, sizeof(header) + size);
    uint32_t total = (uint32_t)(buf + PREFIX + size - start);
    memcpy(make_room(total), start, total);
    *packet(g_queue.end) = (Packet){ .offset = g_queue.write, .size = total, .at_ms = plat_now_ms(),
                                     .video = type == LC_PKT_VIDEO, .key = key };
    if (type == LC_PKT_CONFIG) {
        g_queue.key = g_queue.end;
        g_queue.has_key = true;
    }
    g_queue.write += total;
    g_queue.end++;
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i].state == CONN_VIEWER && !g_conns[i].blocked)
            push(&g_conns[i]);
}

static void broadcast_error(uint32_t stream, uint32_t code) {
    uint8_t buf[PREFIX + sizeof(LcError)];
    LcError error = { .stream = stream, .code = code };
    memcpy(buf + PREFIX, &error, sizeof(error));
    pthread_mutex_lock(&g_lock);
    broadcast(LC_PKT_ERROR, false, buf, sizeof(error), 0);
    pthread_mutex_unlock(&g_lock);
}

static void broadcast_ping(void) {
    uint8_t buf[PREFIX];
    pthread_mutex_lock(&g_lock);
    broadcast(LC_PKT_PING, false, buf, 0, 0);
    pthread_mutex_unlock(&g_lock);
}

// MARK: Captura

static bool is_keyframe(const uint8_t *data, size_t size) {
    size_t start = size > 4 && data[2] == 0 ? 4 : 3;  // Código de inicio 00 00 00 01 o 00 00 01
    return size > start && (data[start] & 0x1F) == 5;
}

// Anota a qué velocidad llega el vídeo: a los 10 s de empezar y después cada minuto.
static void count_frame(size_t size, bool key) {
    static uint32_t start_ms, last_ms, frames, keys, period;
    static uint64_t bytes;
    uint32_t now = plat_now_ms();
    if (!last_ms || now - last_ms > 1000) {  // Primera vez, o el juego estuvo parado
        start_ms = now + 1000;  // Al principio llega de golpe lo que la consola tenía guardado.
        period = 10000;
        frames = keys = 0;
        bytes = 0;
    }
    last_ms = now;
    if (before(now, start_ms))
        return;
    uint32_t elapsed = now - start_ms;
    if (elapsed >= period) {
        plat_log("video: %u.%u fps, %u kbps, %u fotogramas clave en %u s", (unsigned)(frames * 1000ull / elapsed),
                 (unsigned)(frames * 10000ull / elapsed % 10), (unsigned)(bytes * 8 / elapsed), (unsigned)keys,
                 (unsigned)(elapsed / 1000));
        start_ms = now;
        frames = keys = 0;
        bytes = 0;
        period = 60000;
    }
    frames++;
    keys += key;
    bytes += size;
}

static void send_video(size_t size, uint64_t ts, bool burst) {
    bool key = is_keyframe(g_video + PREFIX, size);
    count_frame(size, key);
    pthread_mutex_lock(&g_lock);
    g_queue.burst = burst;
    g_queue.burst_ms = plat_now_ms();
    if (key) {
        // La consola solo emite SPS/PPS al abrir el juego: se repiten aquí para quien llegue después.
        uint8_t config[PREFIX + 256];
        size_t config_size = plat_video_config(config + PREFIX, sizeof(config) - PREFIX);
        broadcast(LC_PKT_CONFIG, false, config, config_size, ts);
    }
    broadcast(LC_PKT_VIDEO, key, g_video, size, ts);
    pthread_mutex_unlock(&g_lock);
}

static void send_audio(size_t size, uint64_t ts, bool burst) {
    (void)burst;
    pthread_mutex_lock(&g_lock);
    broadcast(LC_PKT_AUDIO, false, g_audio, size, ts);
    pthread_mutex_unlock(&g_lock);
}

static void capture_loop(LcStream stream, uint8_t *buf, size_t max, void (*deliver)(size_t, uint64_t, bool)) {
    const uint32_t kind = stream == LcStreamVideo ? LC_PKT_VIDEO : LC_PKT_AUDIO;
    const char *name = stream == LcStreamVideo ? "video" : "audio";
    uint32_t failing = 0, since_ms = 0, logged_ms = 0, reported_ms = 0;
    bool logged = false, burst = true;
    for (;;) {
        if (!atomic_load(&g_viewers)) {
            burst = true;
            plat_sleep_ms(50);
            continue;
        }
        size_t size = 0;
        uint64_t ts = 0;
        uint32_t asked_ms = plat_now_ms();
        uint32_t rc = plat_capture_read(stream, buf + PREFIX, max, &size, &ts);
        uint32_t now = plat_now_ms();
        if (now - asked_ms > 3)
            burst = false;  // Ha tenido que esperar: ya no queda nada atrasado.
        if (!rc) {
            if (failing && logged)
                plat_log("captura de %s: vuelve tras %u ms", name, (unsigned)(now - since_ms));
            failing = 0;
            if (size)
                deliver(size, ts, burst);
            continue;
        }
        if (rc != failing) {
            if (!failing)
                since_ms = now;
            // Como mucho uno cada 5 s, para no llenar el registro si va y viene.
            logged = !logged_ms || now - logged_ms >= 5000;
            if (logged) {
                logged_ms = now;
                plat_log("captura de %s: error 0x%x", name, (unsigned)rc);
            }
        }
        failing = rc;
        if (now - reported_ms >= 1000) {
            reported_ms = now;
            broadcast_error(kind, rc);
        }
        plat_sleep_ms(20);
    }
}

static void video_thread(void *arg) {
    (void)arg;
    capture_loop(LcStreamVideo, g_video, LC_VIDEO_MAX, send_video);
}

static void audio_thread(void *arg) {
    (void)arg;
    capture_loop(LcStreamAudio, g_audio, LC_AUDIO_MAX, send_audio);
}

// MARK: HTTP

static bool get_header(const char *request, const char *name, char *out, size_t max) {
    size_t name_len = strlen(name);
    for (const char *line = strstr(request, "\r\n"); line; line = strstr(line, "\r\n")) {
        line += 2;
        if (strncasecmp(line, name, name_len) || line[name_len] != ':')
            continue;
        const char *value = line + name_len + 1;
        value += strspn(value, " \t");
        size_t len = strcspn(value, "\r\n");
        if (len >= max)
            return false;
        memcpy(out, value, len);
        out[len] = '\0';
        return true;
    }
    return false;
}

// Impide que una web cualquiera abierta en un navegador de la casa se conecte a la consola:
// solo vale la dirección IP tal cual, y el WebSocket solo desde nuestra propia página.
static bool request_allowed(const char *request) {
    char host[64], origin[80];
    if (!get_header(request, "Host", host, sizeof(host)))
        return false;
    if (strspn(host, "0123456789.:") != strlen(host) && strcmp(host, "localhost") && strncmp(host, "localhost:", 10))
        return false;
    if (!get_header(request, "Origin", origin, sizeof(origin)))
        return strstr(request, "\r\nOrigin:") == NULL;  // Las apps nativas no lo mandan.
    return !strncmp(origin, "http://", 7) && !strcmp(origin + 7, host);
}

static void reply(Conn *c, const char *status, const char *type, const uint8_t *body, size_t size) {
    char head[256];
    int len = snprintf(head, sizeof(head),
                       "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                       "Cache-Control: no-store\r\nConnection: close\r\n\r\n", status, type, size);
    c->state = CONN_CLOSING;
    send_own(c, head, (size_t)len);
    c->body = body;
    c->body_left = size;
    push(c);
}

static void upgrade(Conn *c, const char *key) {
    char accept_key[29], head[160];
    ws_accept_key(key, accept_key);
    int len = snprintf(head, sizeof(head),
                       "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\n"
                       "Connection: Upgrade\r\nSec-WebSocket-Accept: %s\r\n\r\n", accept_key);
    send_own(c, head, (size_t)len);
    if (atomic_load(&g_viewers) >= LC_MAX_VIEWERS) {
        c->state = CONN_CLOSING;
        send_own_packet(c, LC_PKT_FULL, NULL, 0);
        push(c);
        return;
    }
    c->state = CONN_VIEWER;
    c->len = 0;
    c->synced = false;
    // Si ya hay alguien mirando, empieza por el último fotograma clave en vez de esperar al siguiente.
    c->next = atomic_load(&g_viewers) && key_available() ? g_queue.key : g_queue.end;
    c->viewer = true;
    atomic_fetch_add(&g_viewers, 1);
    push(c);
    plat_log("receptor conectado (%d)", atomic_load(&g_viewers));
}

static void handle_request(Conn *c) {
    static const uint8_t none[1];
    char key[32];
    if (!request_allowed(c->request))
        reply(c, "403 Forbidden", "text/plain", none, 0);
    else if (!strncmp(c->request, "GET / ", 6) || !strncmp(c->request, "GET /?", 6))
        reply(c, "200 OK", "text/html; charset=utf-8", g_page, sizeof(g_page));
    else if (!strncmp(c->request, "GET /ws ", 8) && get_header(c->request, "Sec-WebSocket-Key", key, sizeof(key)))
        upgrade(c, key);
    else
        reply(c, "404 Not Found", "text/plain", none, 0);
}

// MARK: Jugador (hilo principal)

static void tell_player(Conn *c, uint32_t status, uint32_t error) {
    LcPlayer player = { .status = status, .error = error };
    pthread_mutex_lock(&g_lock);
    if (c->state == CONN_VIEWER) {
        send_own_packet(c, LC_PKT_PLAYER, &player, sizeof(player));
        if (!c->blocked)
            push(c);
    }
    pthread_mutex_unlock(&g_lock);
}

static void release_buttons(void) {
    plat_pad_set(&(LcPad){0});
    g_player.released = true;
}

static void player_join(Conn *c, uint16_t code) {
    uint32_t now = plat_now_ms();
    if (g_player.bad_codes >= MAX_BAD_CODES) {
        if (now - g_player.bad_code_ms < BAD_CODES_WAIT_MS) {
            tell_player(c, LC_PLAYER_TOO_MANY, 0);
            return;
        }
        g_player.bad_codes = 0;
    }
    if (code != g_player.code) {
        g_player.bad_codes++;
        g_player.bad_code_ms = now;
        plat_log("codigo de jugador incorrecto");
        tell_player(c, LC_PLAYER_BAD_CODE, 0);
        return;
    }
    g_player.bad_codes = 0;
    // Si el anterior lleva un rato callado, será el mismo jugador, que vuelve tras un corte.
    if (g_player.conn && g_player.conn != c && now - g_player.last_input_ms <= LC_INPUT_TIMEOUT_MS) {
        tell_player(c, LC_PLAYER_BUSY, 0);
        return;
    }
    if (g_player.conn && g_player.conn != c)
        tell_player(g_player.conn, LC_PLAYER_BUSY, 0);
    plat_log("jugador 2 conectado");
    g_player.conn = c;
    g_player.pad_open = true;
    g_player.told_phase = LcPadOff;  // Obliga a contarle cómo está el mando.
    g_player.last_input_ms = now;
    release_buttons();
    plat_pad_open();
}

static void player_leave(bool close_pad) {
    if (g_player.conn)
        plat_log("jugador 2 desconectado");
    g_player.conn = NULL;
    g_player.left_ms = plat_now_ms();
    release_buttons();
    if (close_pad) {
        plat_pad_close();
        g_player.pad_open = false;
    }
}

static void handle_input(Conn *c, const LcInput *input) {
    if (input->type == LC_INPUT_JOIN) {
        player_join(c, input->code);
    } else if (c != g_player.conn) {
        return;
    } else if (input->type == LC_INPUT_LEAVE) {
        player_leave(true);
    } else if (input->type == LC_INPUT_STATE) {
        LcPad pad = input->pad;
        pad.buttons &= LC_BUTTONS_MASK;
        g_player.last_input_ms = plat_now_ms();
        g_player.released = false;
        plat_pad_set(&pad);
    }
}

static void update_player(void) {
    uint32_t now = plat_now_ms();
    if (!g_player.conn) {
        // Un corte breve de wifi no debe quitar el mando a media partida.
        if (g_player.pad_open && now - g_player.left_ms > PLAYER_GRACE_MS)
            player_leave(true);
        return;
    }
    if (!g_player.released && now - g_player.last_input_ms > LC_INPUT_TIMEOUT_MS)
        release_buttons();
    uint32_t error = 0;
    LcPadPhase phase = plat_pad_phase(&error);
    if (phase == g_player.told_phase || phase == LcPadOff)
        return;
    g_player.told_phase = phase;
    static const uint32_t status[] = {
        [LcPadStarting] = LC_PLAYER_STARTING, [LcPadReady] = LC_PLAYER_READY,
        [LcPadWaiting] = LC_PLAYER_WAITING, [LcPadFailed] = LC_PLAYER_FAILED,
    };
    tell_player(g_player.conn, status[phase], error);
}

// Lee lo que manda un receptor. Sin g_lock, para que un envío de vídeo lento no retrase los botones:
// solo este hilo lee y cierra conexiones. Devuelve false si hay que cerrarla.
static bool read_viewer(Conn *c) {
    ssize_t n = recv(c->fd, c->request + c->len, sizeof(c->request) - c->len, 0);
    if (n <= 0)
        return n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK);
    c->len += (size_t)n;
    uint8_t *data = (uint8_t *)c->request, *payload;
    size_t used = 0, size;
    int opcode, taken;
    while ((taken = ws_parse(data + used, c->len - used, &opcode, &payload, &size)) > 0) {
        used += (size_t)taken;
        if (opcode == 8)
            return false;
        LcInput input;
        if (opcode == 2 && size == sizeof(input)) {
            memcpy(&input, payload, sizeof(input));
            handle_input(c, &input);
        }
    }
    c->len -= used;
    memmove(data, data + used, c->len);
    return taken == 0;
}

// MARK: Conexiones (hilo principal, con g_lock tomado)

static void read_request(Conn *c) {
    ssize_t n = recv(c->fd, c->request + c->len, sizeof(c->request) - 1 - c->len, 0);
    if (n <= 0) {
        if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK))
            c->state = CONN_DEAD;
        return;
    }
    c->len += (size_t)n;
    c->request[c->len] = '\0';
    if (strstr(c->request, "\r\n\r\n"))
        handle_request(c);
    else if (c->request[0] != 'G' || c->len == sizeof(c->request) - 1)
        // Safari prueba antes por HTTPS: si no se corta enseguida, tarda 10 s en pasar a HTTP.
        c->state = CONN_DEAD;
}

static bool set_nonblocking(int fd) {
    int flags = fcntl(fd, F_GETFL, 0);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void close_conn(Conn *c) {
    if (c == g_player.conn)
        player_leave(false);
    close(c->fd);
    c->state = CONN_FREE;
    c->fd = -1;
    if (c->viewer) {
        atomic_fetch_sub(&g_viewers, 1);
        plat_log("receptor desconectado (%d); saltos por retraso: %u", atomic_load(&g_viewers), c->skips);
    }
}

static void accept_conn(int listener) {
    int fd = accept(listener, NULL, NULL);
    if (fd < 0)
        return;
    Conn *slot = NULL;
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = &g_conns[i];
        if (c->state == CONN_FREE) {
            slot = c;
            break;
        }
        // Sin huecos: cede el que más tiempo lleva sin pedir nada.
        if (c->state == CONN_REQUEST && (!slot || (int32_t)(c->since_ms - slot->since_ms) < 0))
            slot = c;
    }
    int one = 1;
    if (!slot || !set_nonblocking(fd)) {
        close(fd);
        return;
    }
    if (slot->state != CONN_FREE)
        close_conn(slot);
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#ifndef __SWITCH__
    int limit = 0x20000;  // Para que el simulador se atasque como la consola, no como un Mac.
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &limit, sizeof(limit));
#endif
    memset(slot, 0, sizeof(*slot));
    slot->state = CONN_REQUEST;
    slot->fd = fd;
    slot->since_ms = plat_now_ms();
}

static int open_listener(uint16_t port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr = {
        .sin_family = AF_INET,
        .sin_port = htons(port),
        .sin_addr.s_addr = htonl(INADDR_ANY),
    };
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) || listen(fd, MAX_CONNS) || !set_nonblocking(fd)) {
        close(fd);
        return -1;
    }
    return fd;
}

// Atiende hasta que falle un socket de escucha o la consola vuelva de estar suspendida.
static void serve(const int *listeners, int num_listeners) {
    uint32_t last_loop = plat_now_ms(), last_ping = last_loop;
    bool running = true;
    while (running) {
        struct pollfd fds[MAX_LISTENERS + MAX_CONNS];
        Conn *owner[MAX_LISTENERS + MAX_CONNS];
        bool is_viewer[MAX_LISTENERS + MAX_CONNS], gone[MAX_LISTENERS + MAX_CONNS] = {0};
        int count = 0;
        while (count < num_listeners) {
            fds[count] = (struct pollfd){ .fd = listeners[count], .events = POLLIN };
            count++;
        }
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_CONNS; i++) {
            if (g_conns[i].state == CONN_FREE)
                continue;
            owner[count] = &g_conns[i];
            is_viewer[count] = g_conns[i].state == CONN_VIEWER;
            // A las que se están cerrando ya no se les lee nada: solo interesa saber si se cortan.
            fds[count++] = (struct pollfd){ .fd = g_conns[i].fd, .events = g_conns[i].state == CONN_CLOSING ? 0 : POLLIN };
        }
        pthread_mutex_unlock(&g_lock);

        int ready = poll(fds, count, 200);
        uint32_t now = plat_now_ms();
        if ((ready < 0 && errno != EINTR) || now - last_loop > SUSPEND_GAP_MS)
            running = false;
        for (int i = 0; ready > 0 && i < num_listeners; i++)
            if (fds[i].revents & (POLLERR | POLLHUP | POLLNVAL))
                running = false;
        last_loop = now;

        for (int i = num_listeners; ready > 0 && i < count; i++)
            if (fds[i].revents && is_viewer[i])
                gone[i] = !read_viewer(owner[i]);
        update_player();

        pthread_mutex_lock(&g_lock);
        for (int i = num_listeners; ready > 0 && i < count; i++) {
            if (gone[i])
                owner[i]->state = CONN_DEAD;
            else if (fds[i].revents && !is_viewer[i] && owner[i]->state == CONN_REQUEST)
                read_request(owner[i]);
            else if (fds[i].revents && owner[i]->state == CONN_CLOSING)
                owner[i]->state = CONN_DEAD;
        }
        for (int i = 0; i < MAX_CONNS; i++) {
            Conn *c = &g_conns[i];
            bool expired = c->state == CONN_REQUEST && now - c->since_ms > REQUEST_TIMEOUT_MS;
            if (c->state != CONN_FREE && (c->state == CONN_DEAD || expired || !running))
                close_conn(c);
        }
        for (int i = 0; running && ready > 0 && i < num_listeners; i++)
            if (fds[i].revents & POLLIN)
                accept_conn(listeners[i]);
        pthread_mutex_unlock(&g_lock);

        if (now - last_ping >= PING_INTERVAL_MS) {
            last_ping = now;
            broadcast_ping();
            plat_show_code();
        }
    }
}

int server_run(uint16_t port, uint16_t web_port, uint16_t player_code) {
    g_player.code = player_code;
    if (plat_thread_start(LC_THREAD_SENDER, sender_thread) || plat_thread_start(LC_THREAD_VIDEO, video_thread) ||
        plat_thread_start(LC_THREAD_AUDIO, audio_thread)) {
        plat_log("no se pudieron crear los hilos");
        return -1;
    }
    bool warned = false;
    for (;;) {
        int listeners[MAX_LISTENERS] = { open_listener(port) };
        if (listeners[0] < 0) {
            if (!warned)
                plat_log("no se pudo abrir el puerto %u (errno %d); reintentando", port, errno);
            warned = true;
        } else {
            int count = 1;
            plat_log("escuchando en el puerto %u", port);
            if (web_port && (listeners[1] = open_listener(web_port)) >= 0) {
                count++;
                plat_log("escuchando en el puerto %u", web_port);
            } else if (web_port) {
                plat_log("puerto %u no disponible (errno %d): hay que escribir :%u", web_port, errno, port);
            }
            warned = false;
            plat_show_code();
            serve(listeners, count);
            plat_log("socket de escucha perdido; reabriendo");
            while (count)
                close(listeners[--count]);
        }
        plat_sleep_ms(2000);
    }
}
