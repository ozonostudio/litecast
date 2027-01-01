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
#define SLOW_MS            80     // Con este atraso el wifi empieza a atascarse: se baja la calidad antes de que se pare la imagen.
#define LATE_MS            400    // Con más retraso que esto, quien juega salta al último fotograma clave si ya lo hay.
#define LATE_WATCHING_MS   800    // Quien solo mira guarda más reserva (player.html): tirarle antes lo que falta se la vacía.
#define BURST_MS           20     // Una ráfaga acaba cuando pasa esto sin llegar otro fotograma.
#define QUEUE_BYTES        0x120000u // Lo de LATE_WATCHING_MS a 8 Mbps, y el margen
#define QUEUE_MARGIN       0x60000u  // Para que un paquete a medio enviar no se borre antes de terminar
#define QUEUE_PLAYING      0x60000u  // Lo que se le puede acumular a quien juega
#define QUEUE_PACKETS      256u      // Potencia de dos: los números de paquete dan la vuelta.
#define REQUEST_TIMEOUT_MS 10000  // Los navegadores abren conexiones de reserva y tardan en usarlas.
#define PING_INTERVAL_MS   1000
// Una imagen no se suelta de golpe: llenaría la cola del wifi, y ahí se retrasan también los botones y el sonido.
#define PACE_BYTES_MS      4000   // Entre todos los receptores: unos 32 Mbps, más del doble de la calidad máxima
#define PACE_MIN_BYTES_MS  2000   // Cada uno, como poco: por debajo de la calidad máxima se atrasaría él solo
#define PACE_BURST         12000  // Lo que puede salir seguido
#define PACE_CHUNK         4000   // Con menos permiso que esto se espera: cada envío le cuesta tiempo a la consola
#define PACE_STEP_MS       2
#define AT_ONCE_MS         3000   // Lo que dura /estado?seguido, que solo sirve para comparar
#define PAUSE_MS           70     // Una imagen quieta más tiempo que esto ya se nota
#define SUSPEND_GAP_MS     10000
#define MAX_LISTENERS      2
#define PLAYER_GRACE_MS    60000  // Si el jugador se desconecta, su mando espera este tiempo antes de quitarse.
#define FRESH_KEY_MS       500
#define SCREEN_AFTER_MS    700    // Sin vídeo durante este tiempo, se captura la pantalla directamente.
#define SCREEN_PERIOD_MS   45
#define SCREEN_SLOW_AFTER  40     // Capturas seguidas. Cada una frena un poco el juego: si va para largo, cuatro por segundo.
#define SCREEN_SLOW_MS     250
#define MAX_KICKED         16     // Si se saca a más, se olvida al primero
#define MAX_BAD_CODES      5
#define BAD_CODES_WAIT_MS  60000  // Y el doble cada vez que se repite, hasta una hora larga

#ifdef __clang__
#pragma clang diagnostic ignored "-Wc23-extensions"
#endif
static const uint8_t g_page[] = {
#embed "../web/player.html"
};

// Cola común: cada paquete se guarda una vez, ya listo para enviar, y cada receptor lo lee a su ritmo.
// El que se queda atrás pierde imágenes él solo; los demás no lo notan.
typedef struct {
    uint32_t offset, size, at_ms;
    bool media;       // Imagen o sonido: no se manda a quien solo hace de mando
    bool video, key;  // Una captura de pantalla cuenta como vídeo, y todas son clave.
} Packet;

typedef enum { CONN_FREE, CONN_REQUEST, CONN_CLOSING, CONN_VIEWER, CONN_DEAD } ConnState;  // CLOSING: termina de enviar y se cierra

typedef struct {
    ConnState state;
    int fd;
    bool viewer;  // Cuenta en g_viewers
    bool no_media;  // Solo hace de mando
    atomic_bool playing;  // Le importa más el retraso que perder imágenes
    uint32_t since_ms;
    uint32_t ip;
    bool local;        // Viene de la propia consola
    const char *kind;  // Qué aparato es: iPhone, Android…
    size_t len;
    char request[2048];

    // Lo que falta por enviarle: primero lo suyo (respuestas y avisos), después la página y después la cola común.
    uint8_t own[1024];
    size_t own_len, own_sent;
    const uint8_t *body;
    size_t body_left;
    uint32_t next;     // Paquete de la cola por el que va
    size_t sent;       // Bytes ya enviados de ese paquete
    Packet current;    // Ese paquete, si está a medias: puede haber salido ya de la lista
    bool synced;       // Ya recibió un fotograma clave
    bool blocked;      // No admite más por ahora: lo sigue el hilo de envío
    bool paced;        // Espera su turno para seguir con una imagen: también lo sigue el hilo de envío
    uint32_t allowed;  // Bytes que puede enviar ya
    uint64_t allowed_us;
    bool stalled;      // No termina de recibir ningún paquete desde `stalled_ms`
    uint32_t stalled_ms;
    uint32_t refused_ms;    // Última vez que no admitió más
    bool video_refused;     // Lo que no admitió fue una imagen
    unsigned skips;    // Veces que saltó por ir con retraso
    LcInput report;    // Lo último que contó de su retraso. Solo lo usa el hilo principal.
    uint32_t report_ms;
    uint32_t pauses, longest;            // Cuántas veces se le paró la imagen, y la peor en ms
    uint32_t input_ms, input_gap, input_longest;  // Botones: cuándo llegaron los últimos, y la mayor espera (reciente y total)
} Conn;

// El hilo principal abre y cierra conexiones; los demás solo envían y marcan CONN_DEAD.
// Todo acceso a g_conns y a la cola se hace con g_lock tomado, y ningún envío espera con él tomado.
static Conn g_conns[MAX_CONNS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t g_blocked = PTHREAD_COND_INITIALIZER;
static atomic_int g_viewers;
static atomic_int g_watching;  // Los que quieren imagen: si no hay ninguno, no se captura nada.

static struct {
    uint8_t data[QUEUE_BYTES];
    Packet packets[QUEUE_PACKETS];
    uint32_t first, end;  // Paquetes guardados: desde `first` hasta antes de `end`
    uint32_t write;       // Dónde va el siguiente en `data`
    uint32_t key;         // El CONFIG que precede al último fotograma clave, o la última captura de pantalla
    bool has_key;
    atomic_bool screen;   // Lo último que se envió fue una captura de pantalla
    bool burst;           // Está llegando de golpe lo que la consola tenía guardado: aún no se envía nada
    uint32_t burst_ms;
} g_queue;

// Quién juega. Todo esto lo usa solo el hilo principal.
typedef struct {
    Conn *conn;             // NULL si no hay nadie
    uint32_t device;        // El número con el que se reconoce al dispositivo cuando vuelve
    bool pad_open;
    LcPadPhase told_phase;  // Lo último que se le dijo al jugador
    uint32_t told_error;
    bool released;          // Ya se soltaron los botones por falta de noticias
    uint32_t last_input_ms, left_ms, joined_ms;
    uint32_t ip;
    const char *kind;
} Player;

static Player g_players[LC_MAX_PLAYERS];
// A quién se sacó desde la consola. Sabe el código, así que se le reconoce por su dirección en el wifi, o por el número que
// repite siempre si la dirección le cambia.
static struct { uint32_t ip, device; } g_kicked[MAX_KICKED];
static int g_num_kicked;
static uint32_t g_kick_wanted;  // Un bit por puesto. Se piden con g_lock tomado y se hacen después, sin él.
static bool g_let_go;           // Van a apagar el módulo: hay que quitar antes todos los mandos.
static int g_bad_codes, g_bad_rounds;
static uint32_t g_bad_code_ms;

// Reserva para la cabecera WebSocket + LcHeader delante del contenido, y así enviar sin copiar.
#define PREFIX (WS_HEADER_MAX + sizeof(LcHeader))
static uint8_t g_video[PREFIX + LC_VIDEO_MAX];
static uint8_t g_audio[PREFIX + LC_AUDIO_MAX];
static uint8_t g_screen[PREFIX + LC_SCREEN_MAX];
_Static_assert(sizeof(g_screen) < QUEUE_BYTES, "Una captura tiene que caber en la cola");

// MARK: Envío

static bool before(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) < 0;
}

static Packet *packet(uint32_t number) {
    return &g_queue.packets[number % QUEUE_PACKETS];
}

static uint64_t g_sent_bytes;     // Imagen y sonido enviados desde el principio, entre todos los receptores
static uint32_t g_at_once_ms;     // Hasta cuándo se envía de golpe, para comparar. 0: nunca
static uint32_t g_worst_wait_ms;  // Lo que más ha esperado una imagen a que el wifi la aceptara, desde el último /estado

static bool key_available(void) {
    return g_queue.has_key && !before(g_queue.key, g_queue.first);
}

// Un fotograma clave de hace poco. Con uno viejo, quien entra recibiría de golpe todo lo que hay detrás y tendría que
// descodificarlo entero antes de ver algo: un móvil no llega. Mejor pedir otro.
static bool fresh_key(void) {
    return key_available() && (g_queue.screen || plat_now_ms() - packet(g_queue.key)->at_ms < FRESH_KEY_MS);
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
    if (c->sent)
        return true;
    if (g_queue.burst && plat_now_ms() - g_queue.burst_ms < BURST_MS)
        return false;
    if (before(c->next, g_queue.first)) {
        c->next = g_queue.first;
        c->synced = false;
    }
    if (c->no_media) {
        while (c->next != g_queue.end && packet(c->next)->media)
            c->next++;
        return c->next != g_queue.end;
    }
    if (c->next == g_queue.end) {
        if (!c->synced)
            plat_video_request_key();
        return false;
    }
    const bool playing = atomic_load(&c->playing);
    bool late = plat_now_ms() - packet(c->next)->at_ms > (playing ? LATE_MS : LATE_WATCHING_MS);
    const bool newer_key = key_available() && before(c->next, g_queue.key);
    if (late && c->synced && !g_queue.screen && !newer_key) {
        plat_video_congested();
        plat_video_request_key();
    }
    // De las capturas de pantalla solo interesa la última.
    if ((late || !c->synced || g_queue.screen) && newer_key) {
        if (c->synced && !g_queue.screen) {
            c->skips++;
            plat_video_congested();
        }
        c->next = g_queue.key;
    }
    if (backlog(c) > (playing ? QUEUE_PLAYING : QUEUE_BYTES - QUEUE_MARGIN) && !g_queue.screen) {
        // Se suelta el atraso y espera al próximo fotograma clave.
        c->skips += c->synced;
        c->next = g_queue.end;
        c->synced = false;
        plat_video_congested();
        plat_video_request_key();
    }
    for (; c->next != g_queue.end; c->next++) {
        const Packet *p = packet(c->next);
        c->synced |= p->key;
        if (p->video && c->synced && plat_now_ms() - p->at_ms > g_worst_wait_ms)
            g_worst_wait_ms = plat_now_ms() - p->at_ms;
        if (!p->video || c->synced)
            return true;
    }
    plat_video_request_key();
    return false;
}

// Terminó de recibir algo. Un ping o un trozo de sonido puede caber donde ya no cabe la imagen: si es la imagen lo que no
// avanza, eso no demuestra que el receptor siga leyendo.
static void progress(Conn *c, bool video) {
    if (c->video_refused && !video && !c->no_media)
        return;
    c->stalled = c->video_refused = false;
}

static bool sends_at_once(void) {
    if (g_at_once_ms && !before(plat_now_ms(), g_at_once_ms))
        g_at_once_ms = 0;
    return g_at_once_ms != 0;
}

// Cuánto de lo que falta por enviar puede salir ya. 0: aún nada.
static size_t allowance(Conn *c, size_t left) {
    if (sends_at_once())
        return left;
    const int watching = atomic_load(&g_watching);
    uint32_t rate = PACE_BYTES_MS / (watching > 0 ? watching : 1);
    if (rate < PACE_MIN_BYTES_MS)
        rate = PACE_MIN_BYTES_MS;
    const uint64_t now = plat_now_us(), gained = (now - c->allowed_us) * rate / 1000;
    c->allowed = !c->allowed_us || gained > PACE_BURST - c->allowed ? PACE_BURST : c->allowed + (uint32_t)gained;
    c->allowed_us = now;
    if (c->allowed >= left)
        return left;
    return c->allowed >= PACE_CHUNK ? c->allowed : 0;
}

// Envía lo que el receptor admita sin esperar; las imágenes, repartidas. Con g_lock tomado.
static void push(Conn *c) {
    c->blocked = c->paced = false;
    while (c->state == CONN_VIEWER || c->state == CONN_CLOSING) {
        const uint8_t *data;
        size_t left;
        bool media = false;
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
            if (!c->sent)
                c->current = *packet(c->next);
            data = g_queue.data + c->current.offset + c->sent;
            left = c->current.size - c->sent;
            media = true;
            left = allowance(c, left);
            if (!left) {
                c->paced = true;
                pthread_cond_signal(&g_blocked);
                return;
            }
        } else {
            return;
        }
        ssize_t n = send(c->fd, data, left, 0);
        if (n < 0 && errno == EINTR)
            continue;
        uint32_t now = plat_now_ms();
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            if (!c->stalled || now - c->refused_ms > STALL_MS)
                c->stalled_ms = now;
            c->stalled = true;
            c->refused_ms = now;
            c->video_refused |= media && c->current.video;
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
        if (media) {
            c->allowed -= (size_t)n < c->allowed ? (uint32_t)n : c->allowed;
            g_sent_bytes += (uint64_t)n;
        }
        if (!c->sent && c->own_len) {
            c->own_sent += (size_t)n;
            if (c->own_sent < c->own_len)
                continue;
            c->own_len = c->own_sent = 0;
            progress(c, false);
        } else if (c->body_left) {
            c->body += n;
            c->body_left -= (size_t)n;
            progress(c, true);
        } else if ((c->sent += (size_t)n) == c->current.size) {
            c->sent = 0;
            c->next++;
            progress(c, c->current.video);
        }
    }
}

// Sigue a los receptores que no admitían más o que esperan su turno, para que los hilos de captura no los esperen.
static void sender_thread(void *arg) {
    (void)arg;
    pthread_mutex_lock(&g_lock);
    for (;;) {
        struct pollfd fds[MAX_CONNS];
        int count = 0;
        bool paced = false;
        for (int i = 0; i < MAX_CONNS; i++) {
            const Conn *c = &g_conns[i];
            paced |= c->paced && c->state == CONN_VIEWER;
            if (c->blocked && (c->state == CONN_VIEWER || c->state == CONN_CLOSING))
                fds[count++] = (struct pollfd){ .fd = c->fd, .events = POLLOUT };
        }
        if (!count && !paced) {
            pthread_cond_wait(&g_blocked, &g_lock);
            continue;
        }
        pthread_mutex_unlock(&g_lock);
        // Uno que no admite más no puede retrasar a los que solo esperan su turno.
        if (!count)
            plat_sleep_ms(PACE_STEP_MS);
        else if (poll(fds, count, 4) < 0)
            plat_sleep_ms(5);
        pthread_mutex_lock(&g_lock);
        for (int i = 0; i < MAX_CONNS; i++)
            if (g_conns[i].blocked || g_conns[i].paced)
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
    LcHeader header = { .type = type, .timestamp_us = type == LC_PKT_CLOCK ? plat_now_us() : 0 };
    memcpy(buf + WS_HEADER_MAX, &header, sizeof(header));
    if (size)
        memcpy(buf + PREFIX, content, size);
    uint8_t *start = ws_prepend_header(buf + WS_HEADER_MAX, sizeof(header) + size);
    send_own(c, start, (size_t)(buf + PREFIX + size - start));
}

// ¿Algún receptor tiene a medias un paquete que está en ese trozo de la cola?
static bool in_use(uint32_t offset, uint32_t size) {
    for (int i = 0; i < MAX_CONNS; i++) {
        const Conn *c = &g_conns[i];
        if (c->state == CONN_VIEWER && c->sent && c->current.offset < offset + size &&
            offset < c->current.offset + c->current.size)
            return true;
    }
    return false;
}

// Guarda sitio seguido para un paquete, a costa de los más antiguos.
static void make_room(uint32_t size) {
    if (g_queue.write + size > QUEUE_BYTES) {
        while (g_queue.first != g_queue.end && packet(g_queue.first)->offset >= g_queue.write)
            g_queue.first++;
        g_queue.write = 0;
    }
    for (; g_queue.first != g_queue.end; g_queue.first++) {
        const Packet *p = packet(g_queue.first);
        bool overlaps = p->offset < g_queue.write + size && g_queue.write < p->offset + p->size;
        if (!overlaps && g_queue.end - g_queue.first < QUEUE_PACKETS)
            break;
    }
}

// Las capturas de pantalla no van en orden: cada una reemplaza a todo lo anterior, así que se pone donde no
// estorbe a quien aún recibe otra. Así un receptor lento no frena a los demás.
static bool make_screen_room(uint32_t size) {
    for (int i = -1; i < MAX_CONNS; i++) {
        const Conn *c = &g_conns[i < 0 ? 0 : i];
        uint32_t offset = i < 0 ? 0 : c->current.offset + c->current.size;
        if (i >= 0 && (c->state != CONN_VIEWER || !c->sent))
            continue;
        if (offset + size > QUEUE_BYTES || in_use(offset, size))
            continue;
        g_queue.first = g_queue.end;
        g_queue.write = offset;
        return true;
    }
    return false;
}

// Baja la calidad si a alguien se le acumula la imagen. Con g_lock tomado.
static void ease_off(void) {
    const uint32_t now = plat_now_ms();
    for (int i = 0; i < MAX_CONNS; i++) {
        const Conn *c = &g_conns[i];
        if (c->state != CONN_VIEWER || c->no_media || !c->synced || c->next == g_queue.end || before(c->next, g_queue.first))
            continue;
        if (now - packet(c->next)->at_ms > SLOW_MS) {
            plat_video_congested();
            return;
        }
    }
}

// Manda lo mismo a todos. `buf` empieza con PREFIX bytes libres. Con g_lock tomado. Devuelve false si no hay sitio.
static bool broadcast(uint32_t type, bool key, uint8_t *buf, size_t size, uint64_t ts) {
    if (!atomic_load(&g_viewers))
        return true;
    LcHeader header = { .type = type, .timestamp_us = ts };
    memcpy(buf + WS_HEADER_MAX, &header, sizeof(header));
    uint8_t *start = ws_prepend_header(buf + WS_HEADER_MAX, sizeof(header) + size);
    uint32_t total = (uint32_t)(buf + PREFIX + size - start);
    if (type == LC_PKT_SCREEN) {
        if (!make_screen_room(total))
            return false;
    } else if (g_queue.screen && in_use(g_queue.write + total > QUEUE_BYTES ? 0 : g_queue.write, total)) {
        return false;  // Un ping o un trozo de sonido no merece cortar una captura a medias.
    } else {
        make_room(total);
    }
    for (int i = 0; i < MAX_CONNS; i++) {
        Conn *c = &g_conns[i];
        if (c->state == CONN_VIEWER && c->sent && c->current.offset < g_queue.write + total &&
            g_queue.write < c->current.offset + c->current.size)
            c->state = CONN_DEAD;  // Va a perder el paquete que tenía a medias: la conexión ya no sirve.
    }
    memcpy(g_queue.data + g_queue.write, start, total);
    *packet(g_queue.end) = (Packet){ .offset = g_queue.write, .size = total, .at_ms = plat_now_ms(),
                                     .media = type != LC_PKT_PING,
                                     .video = type == LC_PKT_VIDEO || type == LC_PKT_SCREEN, .key = key };
    if (type == LC_PKT_CONFIG || type == LC_PKT_SCREEN) {
        g_queue.key = g_queue.end;
        g_queue.has_key = true;
    }
    g_queue.write += total;
    g_queue.end++;
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i].state == CONN_VIEWER && !g_conns[i].blocked)
            push(&g_conns[i]);
    if (type == LC_PKT_VIDEO)
        ease_off();
    return true;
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

static atomic_uint g_last_video_ms;

static void send_video(size_t size, uint64_t ts, bool burst) {
    bool key = is_keyframe(g_video + PREFIX, size);
    count_frame(size, key);
    atomic_store(&g_last_video_ms, plat_now_ms());
    pthread_mutex_lock(&g_lock);
    if (g_queue.screen && !key) {  // Los receptores vienen de ver capturas: necesitan un fotograma clave.
        pthread_mutex_unlock(&g_lock);
        return;
    }
    g_queue.screen = false;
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
        if (!atomic_load(&g_watching)) {
            burst = true;
            plat_capture_idle(stream);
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
        if (now - reported_ms >= 1000 && (rc == LC_ASLEEP || rc == LC_TAKEN || !g_queue.screen)) {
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

// ¿Ha terminado ya alguien la última captura? Si no, otra más nueva no llegaría antes a nadie.
static bool screen_wanted(void) {
    for (int i = 0; i < MAX_CONNS; i++)
        if (g_conns[i].state == CONN_VIEWER && !g_conns[i].no_media && before(g_queue.key, g_conns[i].next))
            return true;
    return !g_queue.screen;
}

static bool video_back(void) {
    return plat_now_ms() - atomic_load(&g_last_video_ms) < SCREEN_AFTER_MS;
}

// Captura la pantalla en JPEG mientras no hay vídeo.
static void screen_thread(void *arg) {
    (void)arg;
    uint32_t since_ms = plat_now_ms(), shown = 0, bytes = 0, busy_ms = 0, shown_ms = 0;
    uint32_t failing = 0, failing_ms = 0, logged = 0;
    for (;;) {
        uint32_t now = plat_now_ms();
        if (!atomic_load(&g_watching))
            since_ms = now;
        if (now - since_ms < SCREEN_AFTER_MS || video_back()) {
            if (shown)
                plat_log("pantalla: %u capturas en %u s, %u KB y %u ms cada una", (unsigned)shown,
                         (unsigned)((now - shown_ms) / 1000), (unsigned)(bytes / shown), (unsigned)(busy_ms / shown));
            shown = bytes = busy_ms = failing = logged = 0;
            plat_screen_close();  // El servicio admite muy pocas aplicaciones a la vez.
            plat_sleep_ms(20);
            continue;
        }
        size_t size = 0;
        uint32_t rc = plat_screen_read(g_screen + PREFIX, LC_SCREEN_MAX, &size);
        if (!rc && !size) {
            plat_sleep_ms(50);
            continue;
        }
        if (rc) {
            // Al abrir un juego falla alguna suelta: solo se avisa si no se recupera enseguida.
            if (rc != logged)
                plat_log("captura de pantalla: error 0x%x", (unsigned)rc);
            logged = rc;
            if (!failing++)
                failing_ms = now;
            if (now - failing_ms >= 1000) {
                broadcast_error(LC_PKT_SCREEN, rc);
                plat_sleep_ms(1000);
            }
            plat_sleep_ms(100);
            continue;
        }
        failing = 0;
        busy_ms += plat_now_ms() - now;
        if (!shown++)
            shown_ms = now;
        bytes += (uint32_t)(size >> 10);
        for (bool sent = false; !sent && !video_back() && atomic_load(&g_watching);) {
            pthread_mutex_lock(&g_lock);
            if (screen_wanted()) {
                g_queue.burst = false;
                sent = broadcast(LC_PKT_SCREEN, true, g_screen, size, (uint64_t)now * 1000);
                g_queue.screen |= sent;
            }
            pthread_mutex_unlock(&g_lock);
            if (!sent)
                plat_sleep_ms(5);
        }
        do
            plat_sleep_ms(5);
        while (plat_now_ms() - now < (shown > SCREEN_SLOW_AFTER ? SCREEN_SLOW_MS : SCREEN_PERIOD_MS) && !video_back());
    }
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

// Qué retraso tiene cada receptor, para medirlo desde otro dispositivo sin tocar nada en la consola.
static void reply_status(Conn *c) {
    char body[720], head[200];
    const uint32_t now = plat_now_ms();
    int len = snprintf(body, sizeof(body), "receptores: %d, calidad %u kbps, wifi %d, sin imagen nueva %u ms, en cola %u ms, "
                       "enviado %u KB, envio %s\n",
                       atomic_load(&g_viewers), (unsigned)plat_video_kbps(), plat_wifi_bars(), (unsigned)plat_video_gap_ms(),
                       (unsigned)g_worst_wait_ms, (unsigned)(g_sent_bytes / 1000), sends_at_once() ? "seguido" : "repartido");
    g_worst_wait_ms = 0;
    for (int i = 0; i < MAX_CONNS; i++) {
        const Conn *v = &g_conns[i];
        if (v->state != CONN_VIEWER || !v->report_ms || now - v->report_ms > 5000)
            continue;
        const LcPad *p = &v->report.pad;
        len += snprintf(body + len, sizeof(body) - (size_t)len, "%d: imagen %u ms, sonido %d, reserva %d, %d fps, saltos %u, "
                        "pausa %d, llegada %u, vuelta %u, botones %u, paradas %u\n", i, v->report.code, p->lx, p->ly, p->rx,
                        v->skips, p->ry, (unsigned)(p->buttons & 0xFFFF), (unsigned)(p->buttons >> 16), (unsigned)v->input_gap,
                        (unsigned)v->pauses);
        if (len > (int)sizeof(body) - 170)
            break;
    }
    c->state = CONN_CLOSING;
    send_own(c, head, (size_t)snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                       "Content-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", len));
    send_own(c, body, (size_t)len);
    push(c);
}

// Para saber qué ha fallado sin abrir nada en la consola ni sacar la microSD.
static void reply_log(Conn *c) {
    static char text[8192];
    reply(c, "200 OK", "text/plain; charset=utf-8", (const uint8_t *)text, plat_log_copy(text, sizeof(text)));
}

// Quién juega, para la app de la consola: un puesto por línea, con su estado, los segundos que lleva y qué aparato es.
static void reply_players(Conn *c) {
    char body[400], head[200];
    const uint32_t now = plat_now_ms();
    int len = 0, playing = 0;
    for (int i = 0; i < LC_MAX_PLAYERS; i++) {
        const Player *p = &g_players[i];
        const bool here = p->conn && !(g_kick_wanted >> i & 1);
        playing += here;
        const char *state = here ? "jugando" : p->pad_open && !p->conn ? "ausente" : "libre";
        const uint32_t since = here ? p->joined_ms : p->left_ms;
        len += snprintf(body + len, sizeof(body) - (size_t)len, "%d %s %u %s\n", i + 2, state,
                        *state == 'l' ? 0 : (unsigned)((now - since) / 1000), *state == 'l' ? "-" : p->kind);
    }
    len += snprintf(body + len, sizeof(body) - (size_t)len, "mirando %d\nfuera %d\n", atomic_load(&g_viewers) - playing,
                    g_num_kicked);
    c->state = CONN_CLOSING;
    send_own(c, head, (size_t)snprintf(head, sizeof(head), "HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\n"
                                       "Content-Length: %d\r\nCache-Control: no-store\r\nConnection: close\r\n\r\n", len));
    send_own(c, body, (size_t)len);
    push(c);
}

// Solo lo que hace falta para reconocer a cada uno en la lista. Un iPad dice que es un Mac.
static const char *kind_of(const char *request) {
    static const struct { const char *text, *kind; } kinds[] = {
        { "Tizen", "Smart TV" }, { "Web0S", "Smart TV" }, { "SmartTV", "Smart TV" }, { "SMART-TV", "Smart TV" },
        { "Android TV", "Smart TV" }, { "BRAVIA", "Smart TV" }, { "Nintendo Switch", "Switch" }, { "iPhone", "iPhone" },
        { "iPad", "iPad" }, { "Android", "Android" }, { "Windows", "Windows" }, { "Macintosh", "Mac o iPad" },
        { "Linux", "Linux" },
    };
    char agent[400];
    if (get_header(request, "User-Agent", agent, sizeof(agent)))
        for (size_t i = 0; i < sizeof(kinds) / sizeof(*kinds); i++)
            if (strstr(agent, kinds[i].text))
                return kinds[i].kind;
    return "Dispositivo";
}

static void upgrade(Conn *c, const char *key) {
    char accept_key[29], head[160];
    c->kind = kind_of(c->request);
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
    c->report_ms = c->pauses = c->longest = c->input_ms = c->input_gap = c->input_longest = 0;
    // Si ya hay alguien mirando, empieza por el último fotograma clave si es reciente; si no, se pide otro.
    c->next = atomic_load(&g_watching) && fresh_key() ? g_queue.key : g_queue.end;
    c->viewer = true;
    atomic_fetch_add(&g_viewers, 1);
    atomic_fetch_add(&g_watching, 1);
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
    else if (!strncmp(c->request, "GET /estado?seguido ", 20)) {
        g_at_once_ms = (plat_now_ms() + AT_ONCE_MS) | 1;  // El 0 significa nunca
        reply_status(c);
    } else if (!strncmp(c->request, "GET /estado ", 12))
        reply_status(c);
    else if (!strncmp(c->request, "GET /registro ", 14))
        reply_log(c);
    // Sacar a alguien solo se puede desde la app de la consola: el código lo sabe cualquiera de los que juegan.
    else if (c->local && !strncmp(c->request, "GET /jugadores ", 15))
        reply_players(c);
    else if (c->local && !strncmp(c->request, "GET /sacar?", 11) && c->request[11] >= '2' &&
             c->request[11] < '2' + LC_MAX_PLAYERS && c->request[12] == ' ') {
        g_kick_wanted |= 1u << (c->request[11] - '2');
        reply_players(c);
    } else if (c->local && !strncmp(c->request, "GET /perdonar ", 14)) {
        g_num_kicked = 0;
        reply_players(c);
    } else if (c->local && !strncmp(c->request, "GET /soltar ", 12)) {
        g_let_go = true;
        reply_players(c);
    } else if (!strncmp(c->request, "GET /ws ", 8) && get_header(c->request, "Sec-WebSocket-Key", key, sizeof(key)))
        upgrade(c, key);
    else
        reply(c, "404 Not Found", "text/plain", none, 0);
}

// MARK: Jugadores (hilo principal)

static void tell_player(Conn *c, uint32_t status, uint32_t error, uint32_t number) {
    LcPlayer player = { .status = status, .error = error, .number = number };
    pthread_mutex_lock(&g_lock);
    if (c->state == CONN_VIEWER) {
        send_own_packet(c, LC_PKT_PLAYER, &player, sizeof(player));
        if (!c->blocked)
            push(c);
    }
    pthread_mutex_unlock(&g_lock);
}

// El jugador 1 es la propia consola.
static int number_of(int player) {
    return player + 2;
}

static void release_buttons(int player) {
    plat_pad_set(player, &(LcPad){0});
    g_players[player].released = true;
}

static bool silent(const Player *p, uint32_t now) {
    return now - p->last_input_ms > LC_INPUT_TIMEOUT_MS;
}

// Qué puesto le toca a quien quiere jugar: el que ya tenía; si no, uno sin estrenar, uno que alguien dejó o el de
// alguien que ya no responde. Devuelve -1 si están todos ocupados.
static int find_place(const Conn *c, uint32_t device, uint32_t now) {
    int best = -1, best_rank = 0;
    for (int i = 0; i < LC_MAX_PLAYERS; i++) {
        const Player *p = &g_players[i];
        if (p->conn == c || (device && p->pad_open && p->device == device))
            return i;
        int rank = !p->pad_open ? 3 : !p->conn ? 2 : silent(p, now) ? 1 : 0;
        if (rank > best_rank) {
            best_rank = rank;
            best = i;
        }
    }
    return best;
}

static bool code_accepted(Conn *c, uint32_t code) {
    uint32_t now = plat_now_ms();
    if (g_bad_codes >= MAX_BAD_CODES) {
        if (now - g_bad_code_ms < (uint32_t)BAD_CODES_WAIT_MS << (g_bad_rounds < 7 ? g_bad_rounds - 1 : 6)) {
            tell_player(c, LC_PLAYER_TOO_MANY, 0, 0);
            return false;
        }
        g_bad_codes = 0;
    }
    if (code != plat_code()) {
        g_bad_rounds += ++g_bad_codes == MAX_BAD_CODES;
        g_bad_code_ms = now;
        plat_log("codigo de jugador incorrecto");
        tell_player(c, LC_PLAYER_BAD_CODE, 0, 0);
        return false;
    }
    g_bad_codes = g_bad_rounds = 0;
    return true;
}

static bool kicked(const Conn *c, uint32_t device) {
    for (int i = 0; i < g_num_kicked; i++)
        if (g_kicked[i].ip == c->ip || (device && g_kicked[i].device == device))
            return true;
    return false;
}

static void player_join(Conn *c, uint32_t code, uint32_t device) {
    uint32_t now = plat_now_ms();
    if (!code_accepted(c, code))
        return;
    if (kicked(c, device)) {
        tell_player(c, LC_PLAYER_KICKED, 0, 0);
        return;
    }
    int place = find_place(c, device, now);
    if (place < 0) {
        tell_player(c, LC_PLAYER_BUSY, 0, 0);
        return;
    }
    Player *p = &g_players[place];
    if (p->conn && p->conn != c) {
        tell_player(p->conn, LC_PLAYER_BUSY, 0, 0);
        atomic_store(&p->conn->playing, false);
    }
    atomic_store(&c->playing, true);
    plat_log("jugador %d conectado (%s)", number_of(place), c->kind);
    const bool same = p->pad_open && device && p->device == device;
    const uint32_t joined_ms = same ? p->joined_ms : now;
    // told_phase en LcPadOff obliga a contarle cómo está el mando.
    *p = (Player){ .conn = c, .device = device, .pad_open = true, .told_phase = LcPadOff, .last_input_ms = now,
                    .joined_ms = joined_ms, .ip = c->ip, .kind = c->kind };
    release_buttons(place);
    plat_pad_open(place);
}

static void player_leave(int player, bool close_pad) {
    Player *p = &g_players[player];
    if (p->conn) {
        plat_log("jugador %d desconectado", number_of(player));
        atomic_store(&p->conn->playing, false);
    }
    p->conn = NULL;
    p->left_ms = plat_now_ms();
    release_buttons(player);
    if (close_pad) {
        plat_pad_close(player);
        p->pad_open = false;
    }
}

static void player_kick(int player) {
    const Player *p = &g_players[player];
    if (!p->pad_open)
        return;
    if (g_num_kicked == MAX_KICKED)
        memmove(g_kicked, g_kicked + 1, sizeof(*g_kicked) * (size_t)--g_num_kicked);
    g_kicked[g_num_kicked].ip = p->ip;
    g_kicked[g_num_kicked++].device = p->device;
    plat_log("jugador %d sacado desde la consola", number_of(player));
    if (p->conn)
        tell_player(p->conn, LC_PLAYER_KICKED, 0, 0);
    player_leave(player, true);
}

static void set_media(Conn *c, bool wanted) {
    pthread_mutex_lock(&g_lock);
    if (c->state == CONN_VIEWER && c->no_media == wanted) {
        c->no_media = !wanted;
        atomic_fetch_add(&g_watching, wanted ? 1 : -1);
        c->synced = false;
        if (wanted && !c->sent && atomic_load(&g_watching) > 1 && fresh_key())
            c->next = g_queue.key;
    }
    pthread_mutex_unlock(&g_lock);
}

static void tell_time(Conn *c, uint32_t number) {
    pthread_mutex_lock(&g_lock);
    if (c->state == CONN_VIEWER) {
        send_own_packet(c, LC_PKT_CLOCK, &number, sizeof(number));
        if (!c->blocked)
            push(c);
    }
    pthread_mutex_unlock(&g_lock);
}

static void note_report(Conn *c, const LcInput *input) {
    const uint32_t pause = input->pad.ry > 0 ? (uint32_t)input->pad.ry : 0;
    c->report = *input;
    c->report_ms = plat_now_ms() | 1;
    c->pauses += pause > PAUSE_MS;
    c->longest = pause > c->longest ? pause : c->longest;
    c->input_gap = c->input_gap / 2;  // Se va olvidando, para que /estado enseñe lo de los últimos segundos
}

// Lo que cuenta el propio móvil de cada parada: es la única manera de saber si fue el wifi, la consola o él.
static void log_pause(const Conn *c, const LcInput *input) {
    static uint32_t last_ms;
    if (plat_now_ms() - last_ms < 500)
        return;
    last_ms = plat_now_ms();
    plat_log("receptor %d parado %u ms: guardados %d ms, %d sin recibir; completa hace %d, borrado hace %u, salto hace %u",
             (int)(c - g_conns), (unsigned)input->code, input->pad.lx, input->pad.ly, input->pad.rx,
             (unsigned)(input->pad.buttons & 0xFFFF), (unsigned)(input->pad.buttons >> 16));
}

static void note_buttons(Conn *c, uint32_t now) {
    const uint32_t gap = c->input_ms ? now - c->input_ms : 0;
    c->input_ms = now | 1;
    c->input_gap = gap > c->input_gap ? gap : c->input_gap;
    c->input_longest = gap > c->input_longest ? gap : c->input_longest;
}

static void handle_input(Conn *c, const LcInput *input) {
    if (input->type == LC_INPUT_CLOCK) {
        tell_time(c, input->pad.buttons);
        return;
    }
    if (input->type == LC_INPUT_REPORT) {
        note_report(c, input);
        return;
    }
    if (input->type == LC_INPUT_PAUSE) {
        log_pause(c, input);
        return;
    }
    if (input->type == LC_INPUT_KEY) {
        plat_video_request_key();
        return;
    }
    if (input->type == LC_INPUT_QUALITY) {
        if (code_accepted(c, lc_input_code(input)))
            plat_video_limit(input->pad.buttons);
        return;
    }
    if (input->type == LC_INPUT_JOIN) {
        player_join(c, lc_input_code(input), input->pad.buttons);
        return;
    }
    if (input->type == LC_INPUT_MEDIA) {
        set_media(c, input->code != 0);
        return;
    }
    int player = 0;
    while (player < LC_MAX_PLAYERS && g_players[player].conn != c)
        player++;
    if (player == LC_MAX_PLAYERS)
        return;
    if (input->type == LC_INPUT_LEAVE) {
        player_leave(player, true);
    } else if (input->type == LC_INPUT_STATE) {
        LcPad pad = input->pad;
        pad.buttons &= LC_BUTTONS_MASK;
        g_players[player].last_input_ms = plat_now_ms();
        note_buttons(c, g_players[player].last_input_ms);
        g_players[player].released = false;
        plat_pad_set(player, &pad);
    }
}

static void update_players(void) {
    static const uint32_t status[] = {
        [LcPadStarting] = LC_PLAYER_STARTING, [LcPadReady] = LC_PLAYER_READY,
        [LcPadWaiting] = LC_PLAYER_WAITING, [LcPadFailed] = LC_PLAYER_FAILED,
    };
    uint32_t now = plat_now_ms();
    pthread_mutex_lock(&g_lock);
    const uint32_t kick = g_kick_wanted;
    g_kick_wanted = 0;
    const bool let_go = g_let_go;
    g_let_go = false;
    pthread_mutex_unlock(&g_lock);
    for (int i = 0; i < LC_MAX_PLAYERS; i++) {
        Player *p = &g_players[i];
        if (let_go && p->pad_open)
            player_leave(i, true);
        if (kick >> i & 1)
            player_kick(i);
        if (!p->conn) {
            // Un corte breve de wifi no debe quitar el mando a media partida.
            if (p->pad_open && now - p->left_ms > PLAYER_GRACE_MS)
                player_leave(i, true);
            continue;
        }
        if (!p->released && silent(p, now))
            release_buttons(i);
        uint32_t error = 0;
        LcPadPhase phase = plat_pad_phase(i, &error);
        bool same = phase == p->told_phase && (phase != LcPadWaiting || error == p->told_error);
        if (same || phase == LcPadOff)
            continue;
        p->told_phase = phase;
        p->told_error = error;
        tell_player(p->conn, status[phase], error, (uint32_t)number_of(i));
        if (phase == LcPadFailed)
            player_leave(i, true);
    }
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
    for (int i = 0; i < LC_MAX_PLAYERS; i++)
        if (c == g_players[i].conn)
            player_leave(i, false);
    close(c->fd);
    c->state = CONN_FREE;
    c->fd = -1;
    if (c->viewer) {
        atomic_fetch_sub(&g_viewers, 1);
        atomic_fetch_sub(&g_watching, !c->no_media);
        plat_log("receptor desconectado (%d); saltos por retraso: %u; paradas: %u, la peor %u ms; botones: mayor espera %u ms",
                 atomic_load(&g_viewers), c->skips, (unsigned)c->pauses, (unsigned)c->longest, (unsigned)c->input_longest);
    }
}

static void accept_conn(int listener) {
    struct sockaddr_in from = { 0 }, here = { 0 };
    socklen_t from_size = sizeof(from), here_size = sizeof(here);
    int fd = accept(listener, (struct sockaddr *)&from, &from_size);
    if (fd < 0)
        return;
    // Nadie de fuera puede tener la misma dirección que la consola en los dos extremos.
    const bool local = !getsockname(fd, (struct sockaddr *)&here, &here_size) && from_size >= sizeof(from) &&
                       here_size >= sizeof(here) && from.sin_addr.s_addr && from.sin_addr.s_addr == here.sin_addr.s_addr;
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
    slot->ip = from.sin_addr.s_addr;
    slot->local = local;
    slot->kind = "Dispositivo";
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
        update_players();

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

int server_run(uint16_t port, uint16_t web_port) {
    plat_show_code();
    if (plat_thread_start(LC_THREAD_SENDER, sender_thread) || plat_thread_start(LC_THREAD_VIDEO, video_thread) ||
        plat_thread_start(LC_THREAD_AUDIO, audio_thread) || plat_thread_start(LC_THREAD_SCREEN, screen_thread)) {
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
