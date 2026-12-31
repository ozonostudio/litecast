// Implementación de platform.h para Nintendo Switch (libnx).
#include "platform_nx.h"
#include "platform.h"
#include "capture_nx.h"
#include "connect_code.h"
#include "log_tail.h"
#include "sound_nx.h"

#include <stdatomic.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define RETRY_MS 300  // Al despertar la consola, la pantalla tarda un par de segundos en dejarse capturar.

#define LOG_DIR  "/config/litecast"
#define LOG_PATH LOG_DIR "/log.txt"
#define OLD_LOG_PATH LOG_DIR "/log-anterior.txt"
#define LOG_MAX  (64 * 1024)
#define STATUS_PATH LOG_DIR "/status.ini"
#define KEY_PATH LOG_DIR "/clave.bin"  // La app la borra para cambiar el código

static FsFileSystem g_sd;
static bool g_sd_ready;
static s64 g_log_offset;
static Mutex g_log_lock;

static u32 g_key;
static atomic_uint g_code = NO_CONNECT_CODE;

static Thread g_threads[LC_NUM_THREADS];
static u8 g_stacks[LC_NUM_THREADS][0x4000] __attribute__((aligned(0x1000)));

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
    log_tail_add(line, len);
    if (g_sd_ready && g_log_offset + (s64)len <= LOG_MAX &&
        R_SUCCEEDED(fsFsOpenFile(&g_sd, LOG_PATH, FsOpenMode_Write | FsOpenMode_Append, &file))) {
        if (R_SUCCEEDED(fsFileWrite(&file, g_log_offset, line, len, FsWriteOption_Flush)))
            g_log_offset += len;
        fsFileClose(&file);
    }
    mutexUnlock(&g_log_lock);
}

size_t plat_log_copy(char *out, size_t max) {
    mutexLock(&g_log_lock);
    const size_t len = g_tail_len < max ? g_tail_len : max;
    memcpy(out, g_tail, len);
    mutexUnlock(&g_log_lock);
    return len;
}

static bool replace_file(const char *path, const void *data, size_t size) {
    FsFile file;
    fsFsDeleteFile(&g_sd, path);
    if (R_FAILED(fsFsCreateFile(&g_sd, path, size, 0)) || R_FAILED(fsFsOpenFile(&g_sd, path, FsOpenMode_Write, &file)))
        return false;
    Result rc = fsFileWrite(&file, 0, data, size, FsWriteOption_Flush);
    fsFileClose(&file);
    return R_SUCCEEDED(rc);
}

// La clave se guarda, para que el código sea siempre el mismo mientras no cambie la dirección de la consola.
void platform_load_key(void) {
    FsFile file;
    u64 read = 0;
    if (R_SUCCEEDED(fsFsOpenFile(&g_sd, KEY_PATH, FsOpenMode_Read, &file))) {
        fsFileRead(&file, 0, &g_key, sizeof(g_key), FsReadOption_None, &read);
        fsFileClose(&file);
    }
    if (read == sizeof(g_key))
        return;
    g_key = (u32)randomGet64();
    if (!replace_file(KEY_PATH, &g_key, sizeof(g_key)))
        plat_log("no se pudo guardar la clave: el codigo cambiara al reiniciar");
}

uint32_t plat_code(void) {
    return atomic_load(&g_code);
}

// Lo deja donde lo leen la app de la consola y Ultrahand.
void plat_show_code(void) {
    u32 ip = 0;
    if (R_FAILED(nifmGetCurrentIpAddress(&ip)))
        ip = 0;
    const u32 code = connect_code(ntohl(ip), g_key);
    if (code == atomic_load(&g_code))
        return;
    atomic_store(&g_code, code);
    char shown[10], text[40];
    connect_code_text(code, shown);
    int len = snprintf(text, sizeof(text), "[litecast]\ncodigo=%s\n", shown);
    replace_file(STATUS_PATH, text, len);
}

// Nunca se recurre a la grabadora de la consola (grc:d): fuera de un juego que deje grabar no contesta, y quien la espera se
// queda colgado hasta que se reinicia la consola. Si la captura falla, se vuelve a intentar.
uint32_t plat_capture_read(LcStream stream, void *buf, size_t max, size_t *size, uint64_t *timestamp_us) {
    u64 ts = 0;
    const Result rc = stream == LcStreamVideo ? own_video_read(buf, max, size, &ts) : own_sound_read(buf, max, size, &ts);
    *timestamp_us = ts;
    if (R_FAILED(rc))
        plat_sleep_ms(RETRY_MS);
    return rc;
}

void plat_capture_idle(LcStream stream) {
    if (stream == LcStreamVideo)
        own_video_close();
    else
        own_sound_close();
}

void plat_video_request_key(void) {
    own_video_request_key();
}

uint32_t plat_video_kbps(void) {
    return own_video_kbps();
}

int plat_wifi_bars(void) {
    NifmInternetConnectionType type;
    NifmInternetConnectionStatus status;
    u32 bars;
    if (R_FAILED(nifmGetInternetConnectionStatus(&type, &bars, &status)) || type != NifmInternetConnectionType_WiFi)
        return -1;
    return (int)bars;
}

void plat_video_congested(void) {
    own_video_congested();
}

void plat_video_limit(uint32_t kbps) {
    own_video_limit(kbps);
    plat_log("tope de calidad: %u kbps", kbps);
}

size_t plat_video_config(void *buf, size_t max) {
    return own_video_config(buf, max);
}

static bool g_screen_open;

uint32_t plat_screen_read(void *buf, size_t max, size_t *size) {
    if (!g_screen_open) {
        Result rc = capsscInitialize();
        if (R_FAILED(rc))
            return rc;
        g_screen_open = true;
    }
    u64 jpeg_size = 0;
    Result rc = capsscCaptureJpegScreenShot(&jpeg_size, buf, max, ViLayerStack_Screenshot, 1000000000);
    if (R_SUCCEEDED(rc))
        *size = jpeg_size;
    return rc;
}

void plat_screen_close(void) {
    if (g_screen_open)
        capsscExit();
    g_screen_open = false;
}

int plat_thread_start(int thread, void (*fn)(void *)) {
    Thread *t = &g_threads[thread];
    // El vídeo va un punto por detrás: un corte de sonido se nota más que un fotograma tarde.
    int priority = thread == LC_THREAD_SCREEN ? 0x2D : thread == LC_THREAD_VIDEO ? 0x2C : 0x2B;
    Result rc = threadCreate(t, fn, NULL, g_stacks[thread], sizeof(g_stacks[thread]), priority, 3);
    if (R_SUCCEEDED(rc))
        rc = threadStart(t);
    return R_SUCCEEDED(rc) ? 0 : -1;
}

void plat_sleep_ms(uint32_t ms) {
    svcSleepThread((s64)ms * 1000000);
}

uint64_t plat_now_us(void) {
    return armTicksToNs(armGetSystemTick()) / 1000;
}

uint32_t plat_now_ms(void) {
    return (u32)(armTicksToNs(armGetSystemTick()) / 1000000);
}
