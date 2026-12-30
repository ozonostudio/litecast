// Implementación de platform.h para Nintendo Switch (libnx).
#include "platform_nx.h"
#include "platform.h"
#include "connect_code.h"
#include "sps.h"

#include <arpa/inet.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

// grc:d devuelve esto cuando todavía nadie ha llamado a grcdBegin (2212-0500).
#define GRCD_NOT_STARTED 0x3E8D4

#define LOG_DIR  "/config/litecast"
#define LOG_PATH LOG_DIR "/log.txt"
#define OLD_LOG_PATH LOG_DIR "/log-anterior.txt"
#define LOG_MAX  (64 * 1024)
#define STATUS_PATH LOG_DIR "/status.ini"

// Una sesión por stream: cada petición bloquea la suya hasta que hay datos.
static Service g_grc[2];
static Mutex g_begin_lock;
static bool g_begin_called;

static FsFileSystem g_sd;
static bool g_sd_ready;
static s64 g_log_offset;
static Mutex g_log_lock;

static u16 g_player_code;
static u32 g_connect_code = NO_CONNECT_CODE;

static Thread g_threads[LC_NUM_THREADS];
static u8 g_stacks[LC_NUM_THREADS][0x4000] __attribute__((aligned(0x1000)));

// Lo que emite el codificador de la consola (High, 1280x720); son los valores que usa SysDVR.
static const u8 g_stock_sps[] = {
    0x00, 0x00, 0x00, 0x01, 0x67, 0x64, 0x0C, 0x20, 0xAC, 0x2B, 0x40, 0x28, 0x02, 0xDD,
    0x35, 0x01, 0x0D, 0x01, 0xE0, 0x80,
};
static const u8 g_stock_pps[] = { 0x00, 0x00, 0x00, 0x01, 0x68, 0xEE, 0x3C, 0xB0 };

typedef struct { u8 data[120]; size_t size; } ParamSet;
static ParamSet g_sps, g_pps;  // Solo si el juego emite otros distintos. Los usa solo el hilo de vídeo.

void platform_log_open(void) {
    if (R_FAILED(fsOpenSdCardFileSystem(&g_sd)))
        return;
    fsFsCreateDirectory(&g_sd, "/config");
    fsFsCreateDirectory(&g_sd, LOG_DIR);
    fsFsDeleteFile(&g_sd, OLD_LOG_PATH);
    fsFsRenameFile(&g_sd, LOG_PATH, OLD_LOG_PATH);  // El fallo que se busca suele estar en el arranque anterior.
    g_sd_ready = R_SUCCEEDED(fsFsCreateFile(&g_sd, LOG_PATH, 0, 0));
}

void platform_log_close(void) {
    fsFsClose(&g_sd);
}

void plat_log(const char *fmt, ...) {
    if (!g_sd_ready)
        return;
    char line[160];
    int prefix = snprintf(line, sizeof(line), "[%6llu s] ",
                          (unsigned long long)(armTicksToNs(armGetSystemTick()) / 1000000000ULL));
    va_list args;
    va_start(args, fmt);
    vsnprintf(line + prefix, sizeof(line) - prefix - 1, fmt, args);
    va_end(args);
    strcat(line, "\n");
    size_t len = strlen(line);

    mutexLock(&g_log_lock);
    FsFile file;
    if (g_log_offset + (s64)len <= LOG_MAX &&
        R_SUCCEEDED(fsFsOpenFile(&g_sd, LOG_PATH, FsOpenMode_Write | FsOpenMode_Append, &file))) {
        if (R_SUCCEEDED(fsFileWrite(&file, g_log_offset, line, len, FsWriteOption_Flush)))
            g_log_offset += len;
        fsFileClose(&file);
    }
    mutexUnlock(&g_log_lock);
}

// Los dos códigos, donde los leen la app de la consola (solo el de jugar) y Ultrahand.
static void write_status(void) {
    char connection[10] = "sin red", text[80];
    if (g_connect_code != NO_CONNECT_CODE)
        connect_code_text(g_connect_code, connection);
    int len = snprintf(text, sizeof(text), "[litecast]\ncodigo=%04u\nconexion=%s\n", g_player_code, connection);
    FsFile file;
    fsFsDeleteFile(&g_sd, STATUS_PATH);
    if (R_SUCCEEDED(fsFsCreateFile(&g_sd, STATUS_PATH, len, 0)) &&
        R_SUCCEEDED(fsFsOpenFile(&g_sd, STATUS_PATH, FsOpenMode_Write, &file))) {
        fsFileWrite(&file, 0, text, len, FsWriteOption_Flush);
        fsFileClose(&file);
    }
}

u16 platform_new_player_code(void) {
    g_player_code = randomGet64() % 10000;
    write_status();
    return g_player_code;
}

void plat_show_code(void) {
    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)))
        ip = 0;
    u32 code = connect_code(ntohl(ip));
    if (code == g_connect_code)
        return;
    g_connect_code = code;
    write_status();
}

Result platform_capture_open(void) {
    Result rc = 0;
    for (int i = 0; i < 2 && R_SUCCEEDED(rc); i++)
        rc = smGetService(&g_grc[i], "grc:d");
    if (R_FAILED(rc))
        platform_capture_close();
    return rc;
}

void platform_capture_close(void) {
    for (int i = 0; i < 2; i++)
        serviceClose(&g_grc[i]);
}

static Result grc_transfer(LcStream stream, void *buf, size_t max, size_t *size, u64 *ts) {
    const u32 in = stream;
    struct { u32 num_frames; u32 data_size; u64 start_timestamp; } out;
    Result rc = serviceDispatchInOut(&g_grc[stream], 2, in, out,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { buf, max } },
    );
    if (R_SUCCEEDED(rc)) {
        *size = out.data_size;
        *ts = out.start_timestamp;
    }
    return rc;
}

// Aparta los SPS/PPS que la consola emite al abrir un juego. Devuelve true si `buf` era uno de ellos.
static bool take_param_set(const u8 *buf, size_t size) {
    if (size < 5 || size > sizeof(g_sps.data))
        return false;
    int type = buf[4] & 0x1F;
    if (type != 7 && type != 8)
        return false;
    const u8 *stock = type == 7 ? g_stock_sps : g_stock_pps;
    size_t stock_size = type == 7 ? sizeof(g_stock_sps) : sizeof(g_stock_pps);
    ParamSet *set = type == 7 ? &g_sps : &g_pps;
    if (size == stock_size && !memcmp(buf, stock, size)) {
        set->size = 0;
        return true;
    }
    memcpy(set->data, buf, size);
    set->size = size;
    char hex[2 * 40 + 1] = "";
    for (size_t i = 4; i < size && i < 44; i++)
        snprintf(hex + 2 * (i - 4), 3, "%02x", buf[i]);
    plat_log("el juego usa un %s propio: %s", type == 7 ? "SPS" : "PPS", hex);
    return true;
}

uint32_t plat_capture_read(LcStream stream, void *buf, size_t max, size_t *size, uint64_t *timestamp_us) {
    u64 ts = 0;
    Result rc = grc_transfer(stream, buf, max, size, &ts);
    if (rc == GRCD_NOT_STARTED) {
        // Iniciar grc:d dos veces cuelga la consola: solo se hace si el propio servicio
        // dice que está parado, y como mucho una vez por ejecución.
        mutexLock(&g_begin_lock);
        rc = 0;
        if (!g_begin_called) {
            g_begin_called = true;
            rc = serviceDispatch(&g_grc[stream], 1);
            plat_log("captura iniciada: 0x%x", rc);
        }
        mutexUnlock(&g_begin_lock);
        if (R_SUCCEEDED(rc))
            rc = grc_transfer(stream, buf, max, size, &ts);
    }
    *timestamp_us = ts;
    if (R_SUCCEEDED(rc) && stream == LcStreamVideo && take_param_set(buf, *size))
        *size = 0;
    return rc;
}

size_t plat_video_config(void *buf, size_t max) {
    const u8 *sps = g_sps.size ? g_sps.data : g_stock_sps;
    const u8 *pps = g_pps.size ? g_pps.data : g_stock_pps;
    size_t sps_size = g_sps.size ? g_sps.size : sizeof(g_stock_sps);
    size_t pps_size = g_pps.size ? g_pps.size : sizeof(g_stock_pps);
    if (sps_size + pps_size > max)
        return 0;
    size_t len = sps_low_delay(sps, sps_size, false, buf, max - pps_size);
    if (!len)
        memcpy(buf, sps, len = sps_size);
    memcpy((u8 *)buf + len, pps, pps_size);
    return len + pps_size;
}

int plat_thread_start(int thread, void (*fn)(void *)) {
    Thread *t = &g_threads[thread];
    // El vídeo va un punto por detrás: un corte de sonido se nota más que un fotograma tarde.
    int priority = thread == LC_THREAD_VIDEO ? 0x2C : 0x2B;
    Result rc = threadCreate(t, fn, NULL, g_stacks[thread], sizeof(g_stacks[thread]), priority, 3);
    if (R_SUCCEEDED(rc))
        rc = threadStart(t);
    return R_SUCCEEDED(rc) ? 0 : -1;
}

void plat_sleep_ms(uint32_t ms) {
    svcSleepThread((s64)ms * 1000000);
}

uint32_t plat_now_ms(void) {
    return (u32)(armTicksToNs(armGetSystemTick()) / 1000000);
}
