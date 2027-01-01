#include "link.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <switch.h>
#include <unistd.h>

#define PORT        28772
#define KEY_FILE    "sdmc:/config/litecast/prueba-clave.txt"
#define NEW_APP     "sdmc:/config/litecast/prueba-wifi.nro"  // Aparte: la app de la tarjeta sigue ahí si esta falla
#define APP_MAX     0x800000
#define BAD_KEYS    5
#define BAD_WAIT_NS 60000000000ull

static int g_listener = -1, g_socket = -1;
static bool g_trusted;       // Ya dio la clave
static bool g_sockets;
static int g_bad_keys;
static u64 g_bad_since;
static char g_key[8], g_address[32];

static void drop(void) {
    if (g_socket >= 0)
        close(g_socket);
    g_socket = -1;
    g_trusted = false;
}

static bool send_all(const void *data, size_t size) {
    while (g_socket >= 0 && size) {
        ssize_t n = send(g_socket, data, size, 0);
        if (n <= 0)
            drop();  // El Mac ya no está: la prueba sigue, y todo queda en la microSD.
        else {
            data = (const char *)data + n;
            size -= (size_t)n;
        }
    }
    return g_socket >= 0;
}

static bool receive_all(void *data, size_t size) {
    while (g_socket >= 0 && size) {
        ssize_t n = recv(g_socket, data, size, 0);
        if (n <= 0)
            drop();
        else {
            data = (char *)data + n;
            size -= (size_t)n;
        }
    }
    return g_socket >= 0;
}

static bool receive_line(char *line, size_t max) {
    for (size_t n = 0; n + 1 < max; n++) {
        if (!receive_all(line + n, 1))
            return false;
        if (line[n] == '\n') {
            line[n] = 0;
            return true;
        }
    }
    drop();
    return false;
}

// La clave se guarda para que siga valiendo si hay que volver a abrir la app.
static void load_key(void) {
    FILE *file = fopen(KEY_FILE, "r");
    if (file) {
        if (fscanf(file, "%6[0-9]", g_key) != 1)
            g_key[0] = 0;
        fclose(file);
    }
    if (strlen(g_key) == 6)
        return;
    u32 random;
    randomGet(&random, sizeof(random));
    snprintf(g_key, sizeof(g_key), "%06u", random % 1000000);
    if ((file = fopen(KEY_FILE, "w"))) {
        fprintf(file, "%s\n", g_key);
        fclose(file);
    }
}

bool link_start(void) {
    if (!g_key[0])
        load_key();
    if (R_FAILED(socketInitializeDefault()))
        return false;
    g_sockets = true;
    const struct in_addr own = { .s_addr = (in_addr_t)gethostid() };
    if (!own.s_addr || own.s_addr == htonl(INADDR_LOOPBACK)) {  // Aún sin wifi
        link_stop();
        return false;
    }
    snprintf(g_address, sizeof(g_address), "%s", inet_ntoa(own));
    struct sockaddr_in address = { .sin_family = AF_INET, .sin_port = htons(PORT), .sin_addr.s_addr = INADDR_ANY };
    const int yes = 1;
    g_listener = socket(AF_INET, SOCK_STREAM, 0);
    setsockopt(g_listener, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (g_listener < 0 || bind(g_listener, (struct sockaddr *)&address, sizeof(address)) || listen(g_listener, 1)) {
        link_stop();
        return false;
    }
    return true;
}

void link_stop(void) {
    drop();
    if (g_listener >= 0)
        close(g_listener);
    g_listener = -1;
    if (g_sockets)
        socketExit();
    g_sockets = false;
}

const char *link_address(void) {
    return g_address;
}

const char *link_key(void) {
    return g_key;
}

bool link_connected(void) {
    return g_trusted;
}

bool link_listening(void) {
    return g_listener >= 0;
}

static short events(int fd) {
    struct pollfd one = { .fd = fd, .events = POLLIN };
    return fd >= 0 && poll(&one, 1, 0) > 0 ? one.revents : 0;
}

static bool check_key(const char *line) {
    const u64 now = armTicksToNs(armGetSystemTick());
    if (g_bad_keys >= BAD_KEYS && now - g_bad_since < BAD_WAIT_NS)
        return false;
    if (!strncmp(line, "LC ", 3) && !strcmp(line + 3, g_key)) {
        g_bad_keys = 0;
        return true;
    }
    g_bad_keys = g_bad_keys >= BAD_KEYS ? 1 : g_bad_keys + 1;
    g_bad_since = now;
    return false;
}

#define MODULE_ID   0x00FF00004C434153ull
#define MODULE_PATH "sdmc:/atmosphere/contents/00FF00004C434153/exefs.nsp"
#define OLD_MODULE  "sdmc:/config/litecast/modulo-anterior.nsp"  // Para volver a él si el nuevo falla

// Lo único que se puede escribir desde el Mac.
static const struct { const char *name, *path; } g_files[] = {
    { "prueba", NEW_APP },
    { "modulo", MODULE_PATH },
    { "app", "sdmc:/switch/LiteCast.nro" },
    { "ultrahand", "sdmc:/switch/.packages/LiteCast/package.ini" },
};

static const char *write_file(const char *path, const u8 *data, size_t size) {
    FILE *file = fopen(path, "wb");
    if (!file)
        return "no se pudo crear el archivo";
    bool written = fwrite(data, 1, size, file) == size;
    written = !fclose(file) && written;
    return written ? NULL : "no se pudo escribir en la microSD";
}

// Primero se escribe entero aparte, y después ocupa el lugar del anterior.
static const char *replace_file(const char *path, const u8 *data, size_t size) {
    char temporary[128];
    snprintf(temporary, sizeof(temporary), "%s.nuevo", path);
    const char *problem = write_file(temporary, data, size);
    if (problem) {
        remove(temporary);
        return problem;
    }
    remove(path);  // Aquí renombrar no pisa el archivo que ya existe.
    return rename(temporary, path) ? "no se pudo cambiar el archivo" : NULL;
}

// Si se apaga con mandos puestos, la consola no recupera su memoria y no vuelve a encender hasta reiniciarla.
void link_let_go(void) {
    static const char request[] = "GET /soltar HTTP/1.1\r\nHost: 127.0.0.1:8080\r\n\r\n";
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(8080) };
    const struct timeval limit = { .tv_usec = 400000 };
    char answer[64];
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    inet_pton(AF_INET, "127.0.0.1", &to.sin_addr);
    if (!connect(fd, (struct sockaddr *)&to, sizeof(to)) && send(fd, request, sizeof(request) - 1, 0) > 0 &&
        recv(fd, answer, sizeof(answer), 0) > 0)
        svcSleepThread(700000000);
    close(fd);
}

// Para el módulo, lo cambia y lo vuelve a encender.
static const char *replace_module(const u8 *data, size_t size) {
    if (R_FAILED(pmshellInitialize()))
        return "no se pudo parar el modulo";
    u64 pid = 0;
    link_let_go();
    pmshellTerminateProgram(MODULE_ID);
    for (int i = 0; i < 50 && R_SUCCEEDED(pmdmntGetProcessId(&pid, MODULE_ID)); i++)
        svcSleepThread(100000000);
    const char *problem = R_SUCCEEDED(pmdmntGetProcessId(&pid, MODULE_ID)) ? "el modulo no se para" : NULL;
    if (!problem) {
        const NcmProgramLocation location = { .program_id = MODULE_ID, .storageID = NcmStorageId_None };
        remove(OLD_MODULE);
        rename(MODULE_PATH, OLD_MODULE);
        problem = replace_file(MODULE_PATH, data, size);
        if (problem)
            rename(OLD_MODULE, MODULE_PATH);
        if (R_FAILED(pmshellLaunchProgram(0, &location, &pid)) && !problem)
            problem = "instalado, pero el modulo no arranca";
    }
    pmshellExit();
    return problem;
}

static const char *install(const char *name, const u8 *data, size_t size) {
    if (!strcmp(name, "modulo"))
        return replace_module(data, size);
    for (size_t i = 0; i < sizeof(g_files) / sizeof(*g_files); i++)
        if (!strcmp(name, g_files[i].name))
            return replace_file(g_files[i].path, data, size);
    return "no se que archivo es";
}

// N TAMAÑO SHA256 CUÁL, y detrás el archivo. Devuelve si hay que abrir una versión nueva de esta app.
static bool receive_file(const char *line) {
    unsigned size = 0;
    char wanted[65] = "", name[16] = "prueba", got[65];
    u8 hash[32];
    if (sscanf(line, "N %u %64[0-9a-f] %15[a-z]", &size, wanted, name) < 2 || !size || size > APP_MAX) {
        drop();
        return false;
    }
    u8 *data = malloc(size);
    if (!data || !receive_all(data, size)) {
        free(data);
        drop();
        return false;
    }
    sha256CalculateHash(hash, data, size);
    for (int i = 0; i < 32; i++)
        snprintf(got + i * 2, 3, "%02x", hash[i]);
    const bool reload = !strcmp(name, "prueba");
    const char *problem = NULL;
    if (strcmp(got, wanted) || (reload && (size < 0x80 || memcmp(data + 0x10, "NRO0", 4))))
        problem = "el archivo llego mal";
    else
        problem = install(name, data, size);
    free(data);
    if (!problem && reload && R_FAILED(envSetNextLoad(NEW_APP, NEW_APP)))
        problem = "la consola no deja abrir otra app desde esta";
    char answer[96];
    send_all(answer, (size_t)snprintf(answer, sizeof(answer), problem ? "X %s\n" : "L\n", problem));
    return !problem && reload;
}

static void send_log(void);

LinkEvent link_poll(void) {
    const short incoming = events(g_listener);
    if (incoming & ~POLLIN) {  // Se perdió el wifi: hay que volver a empezar con link_start().
        link_stop();
        return LINK_CHANGED;
    }
    if (incoming) {
        const struct timeval limit = { .tv_sec = 5 };
        drop();  // Quien llega sustituye al anterior, que pudo irse sin avisar.
        g_socket = accept(g_listener, NULL, NULL);
        if (g_socket < 0) {
            link_stop();
            return LINK_CHANGED;
        }
        setsockopt(g_socket, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
        setsockopt(g_socket, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    }
    if (!events(g_socket))
        return LINK_NOTHING;
    char line[128];
    if (!receive_line(line, sizeof(line)))
        return LINK_CHANGED;
    if (!g_trusted) {
        if (!check_key(line)) {
            send_all("X clave incorrecta\n", 19);
            drop();
            return LINK_NOTHING;
        }
        g_trusted = true;
        send_all("OK\n", 3);
        return LINK_CHANGED;
    }
    if (line[0] == 'N')
        return receive_file(line) ? LINK_RELOAD : LINK_CHANGED;
    if (!strcmp(line, "G")) {
        send_log();
        return LINK_CHANGED;
    }
    if (!strcmp(line, "R"))
        return LINK_RUN;
    if (!strcmp(line, "S"))
        return LINK_RUN_SOUND;
    if (!strcmp(line, "L"))
        return LINK_RUN_DELAY;
    if (!strcmp(line, "C"))
        return LINK_RUN_SESSIONS;
    drop();
    return LINK_CHANGED;
}

void link_text(const char *text) {
    if (!g_trusted)
        return;
    char line[320];
    int size = snprintf(line, sizeof(line), "T %s\n", text);
    send_all(line, size < (int)sizeof(line) ? (size_t)size : sizeof(line) - 1);
}

static void send_file(const char *path, const char *name) {
    static char block[0x8000];
    FILE *file = fopen(path, "rb");
    if (!file)
        return;
    fseek(file, 0, SEEK_END);
    long left = ftell(file);
    rewind(file);
    int size = snprintf(block, sizeof(block), "F %ld %s\n", left, name);
    send_all(block, (size_t)size);
    while (left > 0 && g_socket >= 0) {
        size_t part = left < (long)sizeof(block) ? (size_t)left : sizeof(block);
        if (fread(block, 1, part, file) != part)
            memset(block, 0, part);  // El tamaño ya está anunciado.
        send_all(block, part);
        left -= (long)part;
    }
    fclose(file);
}

void link_folder(const char *folder) {
    DIR *dir = g_trusted ? opendir(folder) : NULL;
    if (!dir)
        return;
    for (struct dirent *entry; g_socket >= 0 && (entry = readdir(dir));) {
        char path[512];
        snprintf(path, sizeof(path), "%s%s", folder, entry->d_name);
        if (entry->d_name[0] != '.')
            send_file(path, entry->d_name);
    }
    closedir(dir);
    send_all("E\n", 2);
}

// El registro de LiteCast, para ver desde el Mac qué hace mientras funciona
static void send_log(void) {
    send_file("sdmc:/config/litecast/log.txt", "litecast-log.txt");
    send_file("sdmc:/config/litecast/log-anterior.txt", "litecast-log-anterior.txt");
    send_all("E\n", 2);
}
