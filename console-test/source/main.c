// Banco de pruebas de la captura y el vídeo propios de LiteCast. Se abre desde el menú homebrew y se deja abierto: el Mac
// manda por wifi cada versión y cada prueba (scripts/run-test.py), e instala LiteCast. También se puede empezar con A.
// Los resultados quedan además en /config/litecast/prueba. No cambia ningún ajuste.
#include <dirent.h>
#include <malloc.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <switch.h>

#include "link.h"
#include "screen_hw.h"
#include "sound_hw.h"

#define VERSION     "0.21"
#define FOLDER      "sdmc:/config/litecast/prueba/"
#define COUNT(list) (sizeof(list) / sizeof(*(list)))

// Hay varias entradas al chip de vídeo y cada una permite cosas distintas (open_chip). Para el texto, la normal.
NvServiceType __nx_nv_service_type = NvServiceType_Auto;

static char g_summary[24][78];
static int g_summary_lines;
static u64 g_start;

static u32 now_ms(void) {
    return (u32)(armTicksToNs(armGetSystemTick() - g_start) / 1000000);
}

// Cada línea se guarda al momento: si la consola se cuelga, la última dice dónde.
static void vlog(bool summary, const char *fmt, va_list args) {
    char text[256];
    vsnprintf(text, sizeof(text), fmt, args);
    FILE *file = fopen(FOLDER "informe.txt", "a");
    if (file) {
        fprintf(file, "[%6u ms] %s\n", now_ms(), text);
        fclose(file);
    }
    char line[288];
    snprintf(line, sizeof(line), "[%6u ms] %s", now_ms(), text);
    link_text(line);
    if (summary && g_summary_lines < (int)COUNT(g_summary))
        strlcpy(g_summary[g_summary_lines++], text, sizeof(g_summary[0]));
}

static void note(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vlog(false, fmt, args);
    va_end(args);
}

static void result(const char *fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vlog(true, fmt, args);
    va_end(args);
}

static void save(const char *name, const char *mode, const void *data, size_t size) {
    char path[128];
    snprintf(path, sizeof(path), FOLDER "%s", name);
    FILE *file = fopen(path, mode);
    if (!file)
        return;
    // La memoria del chip se lee despacio y no se puede pasar tal cual al sistema de archivos.
    static u8 copy[0x10000];
    for (size_t at = 0; at < size; at += sizeof(copy)) {
        size_t part = size - at < sizeof(copy) ? size - at : sizeof(copy);
        memcpy(copy, (const u8 *)data + at, part);
        fwrite(copy, 1, part, file);
    }
    fclose(file);
}

static void save_headers(const char *name) {
    u8 headers[128];
    save(name, "wb", headers, enc_headers(headers, sizeof(headers)));
}

static void test_system(void) {
    u32 version = hosversionGet();
    result("Firmware %u.%u.%u, modo %d", HOSVER_MAJOR(version), HOSVER_MINOR(version), HOSVER_MICRO(version),
           (int)appletGetAppletType());
    // Lo que puede cambiar cómo se captura la pantalla.
    u32 fps = 0, bits = 0;
    u64 size = 0, pid = 0;
    if (R_SUCCEEDED(setsysInitialize())) {
        Result rc = setsysGetSettingsItemValue("am.debug", "continuous_recording_fps", &fps, sizeof(fps), &size);
        setsysGetSettingsItemValue("am.debug", "continuous_recording_video_bit_rate", &bits, sizeof(bits), &size);
        note("grabadora de la consola: %u fps, %u kbps (0x%x)", fps, bits / 1000, rc);
        setsysExit();
    }
    {
        Result rc = pmdmntGetProcessId(&pid, 0x420000000007E51Aull);
        note("cargador de Ultrahand: %s (0x%x)", R_SUCCEEDED(rc) ? "encendido" : "apagado", rc);
        rc = pmdmntGetApplicationProcessId(&pid);
        note("juego en segundo plano: %s (0x%x)", R_SUCCEEDED(rc) ? "si" : "no", rc);
    }
    static const char *const pools[] = { "juegos", "applets", "sistema", "video" };
    for (u32 i = 0; i < COUNT(pools); i++) {
        u64 total = 0, used = 0;
        Result rc = svcGetSystemInfo(&total, 0, INVALID_HANDLE, i);
        if (R_SUCCEEDED(rc))
            rc = svcGetSystemInfo(&used, 1, INVALID_HANDLE, i);
        note("memoria de %s: %lu KB, libres %lu KB (0x%x)", pools[i], total >> 10, (total - used) >> 10, rc);
    }
}

// MARK: Pantalla de prueba

// La ventana normal de una app, en lugar de la de la biblioteca: esa no deja pedir el aviso de cambio de pantalla.
static ViDisplay g_display;
static ViLayer g_layer;
static NWindow g_window;

void __nx_win_init(void) {
    Result rc = viInitialize(ViServiceType_Default);
    if (R_SUCCEEDED(rc))
        rc = viOpenDefaultDisplay(&g_display);
    if (R_SUCCEEDED(rc))
        rc = viCreateLayer(&g_display, &g_layer);
    if (R_SUCCEEDED(rc))
        rc = viSetLayerScalingMode(&g_layer, ViScalingMode_FitToLayer);
    if (R_SUCCEEDED(rc))
        rc = nwindowCreateFromLayer(&g_window, &g_layer);
    if (R_FAILED(rc))
        diagAbortWithResult(rc);
}

void __nx_win_exit(void) {
    nwindowClose(&g_window);
    viCloseLayer(&g_layer);
    viCloseDisplay(&g_display);
    viExit();
}

NWindow *nwindowGetDefault(void) {
    return &g_window;
}

enum { CELL = 40, CELLS = 16, FIRST_NUMBER = 0x1357 };  // Empieza alto: una zona negra se lee como 0
static atomic_bool g_drawing;
static atomic_bool g_heavy;             // Fondo de ruido que cambia entero en cada imagen: pesa como un juego movido
enum { DRAW_LOG = 60 * 60 };
static u64 g_queued[DRAW_LOG];          // Cuándo se entregó cada dibujo a la pantalla, en microsegundos
static u8 *g_noise;
enum { NOISE_STEP = 0x10000, NOISE_STEPS = 16, IMAGE_SIZE = ENC_W * 768 * 4 };
static atomic_uint g_drawn;

static atomic_uint g_draw_us, g_draw_max;  // Lo que tarda cada dibujo: si pasa de un refresco, el fallo es de la prueba

// Pinta directamente en el orden de memoria del chip, que es mucho más rápido que convertir la imagen entera.
static void fill(u8 *image, u32 stride, u32 x0, u32 y0, u32 width, u32 height, u32 color) {
    for (u32 y = y0; y < y0 + height && y < ENC_H; y++)
        for (u32 x = x0; x < x0 + width && x < ENC_W; x++)
            *(u32 *)(image + bl_offset(x * 4, y, stride, 16)) = color;
}

// Dibuja sin parar. Cada imagen lleva su número arriba, en cuadros blancos y negros, y una barra que se mueve: así se
// sabe cuántas imágenes distintas dio la captura.
static void draw_thread(void *arg) {
    Framebuffer *screen = arg;
    for (u32 n = FIRST_NUMBER; atomic_load(&g_drawing); n++) {
        u32 stride;
        u8 *image = framebufferBegin(screen, &stride);
        const u64 start = armGetSystemTick();
        static u32 heavy_drawn;
        if (atomic_load(&g_heavy) && g_noise) {
            memcpy(image, g_noise + n * 7 % NOISE_STEPS * NOISE_STEP, IMAGE_SIZE);
            heavy_drawn = n;
        } else if (heavy_drawn && n - heavy_drawn <= 2) {
            memset(image, 0x40, IMAGE_SIZE);
        }
        for (u32 y = CELL; n < FIRST_NUMBER + 2 && y < ENC_H; y++)  // El fondo, en las dos imágenes de la ventana
            for (u32 x = 0; x < ENC_W; x++)
                test_rgba(x, y, 0, image + bl_offset(x * 4, y, stride, 16));
        for (u32 i = 0; i < CELLS; i++)
            fill(image, stride, i * CELL, 0, CELL, CELL, n >> i & 1 ? 0xFFFFFFFF : 0xFF000000);
        fill(image, stride, 0, ENC_H - CELL, ENC_W, CELL, 0xFF000000);
        fill(image, stride, n * 8 % ENC_W, ENC_H - CELL, CELL, CELL, 0xFFFFFFFF);
        framebufferEnd(screen);
        if (n - FIRST_NUMBER < DRAW_LOG)
            g_queued[n - FIRST_NUMBER] = armTicksToNs(armGetSystemTick()) / 1000;
        const u32 us = (u32)(armTicksToNs(armGetSystemTick() - start) / 1000);
        atomic_store(&g_draw_us, us);
        if (n > FIRST_NUMBER + 2 && us > atomic_load(&g_draw_max))
            atomic_store(&g_draw_max, us);
        atomic_store(&g_drawn, n + 1);
    }
}

static Framebuffer g_screen;
static Thread g_draw_thread;

static bool start_drawing(void) {
    Result rc = framebufferCreate(&g_screen, nwindowGetDefault(), ENC_W, ENC_H, PIXEL_FORMAT_RGBA_8888, 2);
    if (R_FAILED(rc)) {
        result("Pantalla de prueba: 0x%x", rc);
        return false;
    }
    rc = threadCreate(&g_draw_thread, draw_thread, &g_screen, NULL, 0x4000, 0x2C, 1);
    if (rc == KERNELRESULT(InvalidCoreId) || rc == KERNELRESULT(InvalidCombination))
        rc = threadCreate(&g_draw_thread, draw_thread, &g_screen, NULL, 0x4000, 0x2C, -2);  // Sin permiso para ese núcleo
    if (R_SUCCEEDED(rc)) {
        atomic_store(&g_drawing, true);
        rc = threadStart(&g_draw_thread);
        if (R_FAILED(rc)) {
            atomic_store(&g_drawing, false);
            threadClose(&g_draw_thread);
        }
    }
    if (R_FAILED(rc)) {
        result("Pantalla de prueba: 0x%x", rc);
        framebufferClose(&g_screen);
        return false;
    }
    svcSleepThread(300000000);  // Que ya haya algo dibujado
    return true;
}

static void stop_drawing(void) {
    atomic_store(&g_drawing, false);
    threadWaitForExit(&g_draw_thread);
    threadClose(&g_draw_thread);
    framebufferClose(&g_screen);
}

static u32 since_us(u64 start) {
    return (u32)(armTicksToNs(armGetSystemTick() - start) / 1000);
}

// MARK: Chip de vídeo

enum { FRAMES = 3 };
static HwEngine g_enc, g_vic;
static HwEncoder g_encoder;
static HwConverter g_converter;
static HwBuffer g_frames[FRAMES];  // Imágenes ya convertidas, listas para codificar

static u32 frame_size(const EncStatus *status) {
    u32 size = (status->bits + 7) / 8;
    return size < HW_BITSTREAM_SIZE ? size : HW_BITSTREAM_SIZE;
}

// Con el acceso de los módulos del sistema se puede capturar, convertir y codificar.
static Result open_chip(void) {
    __nx_nv_service_type = NvServiceType_System;
    Result rc = nvInitialize();
    if (R_SUCCEEDED(rc) && R_FAILED(rc = nvMapInit()))
        nvExit();
    if (R_SUCCEEDED(rc) && R_FAILED(rc = nvFenceInit())) {
        nvMapExit();
        nvExit();
    }
    if (R_FAILED(rc))
        __nx_nv_service_type = NvServiceType_Auto;
    return rc;
}

static void close_chip(void) {
    nvFenceExit();
    nvMapExit();
    nvExit();
    __nx_nv_service_type = NvServiceType_Auto;
}

static bool open_engines(void) {
    Result rc = hw_open(&g_enc, "/dev/nvhost-msenc", 0x21);
    if (R_SUCCEEDED(rc))
        rc = hw_encoder_init(&g_encoder, &g_enc);
    if (R_SUCCEEDED(rc))
        rc = hw_open(&g_vic, "/dev/nvhost-vic", 0x5D);
    for (u32 i = 0; i < FRAMES && R_SUCCEEDED(rc); i++) {
        rc = hw_alloc(&g_frames[i], ENC_NV12_SIZE, true);
        if (R_SUCCEEDED(rc))
            rc = hw_map(&g_vic, &g_frames[i], &g_frames[i].vic);
        if (R_SUCCEEDED(rc))
            rc = hw_map(&g_enc, &g_frames[i], &g_frames[i].enc);
    }
    result("Motores del chip: 0x%x", rc);
    return R_SUCCEEDED(rc);
}

static void close_engines(void) {
    hw_free(&g_converter.config, NULL, &g_vic);
    for (u32 i = 0; i < FRAMES; i++)
        if (g_frames[i].data)
            hw_free(&g_frames[i], &g_enc, &g_vic);
    hw_encoder_exit(&g_encoder, &g_enc);
    hw_close(&g_enc);
    hw_close(&g_vic);
    memset(&g_enc, 0, sizeof(g_enc));
    memset(&g_vic, 0, sizeof(g_vic));
    memset(&g_converter, 0, sizeof(g_converter));
}

static Result encode(const HwBuffer *input, u32 index, EncStatus *status, u32 *us) {
    static u32 idr_id;
    idr_id += index == 0;
    const EncFrame frame = { .idr = index == 0, .index = index, .idr_id = idr_id, .qp = 24,
                             .bitstream_size = HW_BITSTREAM_SIZE };
    Result rc = hw_encode(&g_encoder, &g_enc, input, &frame, status, us);
    return R_SUCCEEDED(rc) && !enc_ok(status) ? MAKERESULT(Module_Libnx, LibnxError_BadInput) : rc;
}

static Result save_image(const char *name, const HwBuffer *frame) {
    char file[48];
    EncStatus status = { 0 };
    u32 us = 0;
    Result rc = encode(frame, 0, &status, &us);
    if (R_FAILED(rc))
        return rc;
    snprintf(file, sizeof(file), "%s.h264", name);
    save_headers(file);
    save(file, "ab", g_encoder.bitstream.data, frame_size(&status));
    return 0;
}

// El número dibujado en una imagen ya convertida, o -1 si no es la pantalla de prueba.
static int drawn_number(const HwBuffer *frame) {
    int number = 0;
    for (u32 i = 0; i < CELLS; i++) {
        u8 light = ((const u8 *)frame->data)[bl_offset(i * CELL + CELL / 2, CELL / 2, ENC_W, ENC_BLOCK_GOBS)];
        if (light > 40 && light < 210)
            return -1;
        number |= (light >= 210) << i;
    }
    return number;
}

// MARK: Memoria de la pantalla

static HwScreen g_shared;

static Result convert_slot(u32 slot, const HwBuffer *output, u32 *us) {
    return hw_screen_convert(&g_shared, &g_converter, &g_vic, slot, output, us);
}

// Guarda una imagen de cada sitio, para ver en el ordenador qué hay.
static void save_slots(const char *label) {
    for (u32 i = 0; i < SCREEN_SLOTS && !g_vic.dead && !g_enc.dead; i++) {
        u32 us = 0;
        Result rc = convert_slot(i, &g_frames[0], &us);
        note("  sitio %u: 0x%x, numero %d de %u", i, rc, R_SUCCEEDED(rc) ? drawn_number(&g_frames[0]) : -1,
             atomic_load(&g_drawn));
        if (R_FAILED(rc))
            continue;
        char name[40];
        snprintf(name, sizeof(name), "%s-%u", label, i);
        save_image(name, &g_frames[0]);
    }
}

// MARK: Captura directa

#define CAPTURE_NS 100000000

static Result capture(ViLayerStack stack) {
    return hw_screen_capture(SCREEN_SLOT, stack, CAPTURE_NS);
}

// ¿Tiene ese sitio una imagen de prueba de hace menos de un segundo?
static bool is_fresh(u32 slot) {
    u32 us = 0;
    int now = atomic_load(&g_drawn) & 0xFFFF;
    if (R_FAILED(convert_slot(slot, &g_frames[0], &us)))
        return false;
    int number = drawn_number(&g_frames[0]);
    return number > 0 && ((now - number) & 0xFFFF) < 60;
}

static bool find_capture(void) {
    Result rc = capture(ViLayerStack_Screenshot);
    const bool fresh = R_SUCCEEDED(rc) && is_fresh(SCREEN_SLOT);
    result("Captura directa: 0x%x, %s", rc, fresh ? "la imagen aparece" : "sin imagen");
    if (!fresh)
        save_slots("sitio");
    return fresh;
}

static int g_stack = -1;
static u32 g_delay;         // Cuánto esperar desde que cambia la pantalla para pedir la captura
static Event g_vsync;

typedef struct { u32 count, different, skipped, capturing, longest; u64 total; int last; } Pace;

static void pace_add(Pace *pace, u32 us, const HwBuffer *frame) {
    const int number = drawn_number(frame);
    pace->count++;
    pace->capturing += us;
    pace->longest = us > pace->longest ? us : pace->longest;
    if (number >= 0 && number != pace->last) {
        pace->different++;
        pace->skipped += pace->last > 0 && number > pace->last ? (u32)(number - pace->last - 1) : 0;
        pace->last = number;
    }
}

static Result paced_capture(ViLayerStack stack, u32 delay, u32 *us) {
    eventWait(&g_vsync, 100000000);
    if (delay)
        svcSleepThread(delay * 1000ll);
    const u64 start = armGetSystemTick();
    Result rc = capture(stack);
    *us = since_us(start);
    return rc;
}

static void show_pace(const char *name, Pace *pace, Result rc) {
    const u64 total = pace->total ? pace->total : 1;
    result("%s: %u/s, %u distintas, %u saltadas (0x%x)", name, (u32)(pace->count * 1000000ull / total),
           (u32)(pace->different * 1000000ull / total), pace->skipped, rc);
    if (pace->count)
        note("  capturar %u us, max. %u; dibujar %u us, max. %u", pace->capturing / pace->count, pace->longest,
             atomic_load(&g_draw_us), atomic_load(&g_draw_max));
    atomic_store(&g_draw_max, 0);
}

static Result measure(ViLayerStack stack, u32 delay, u32 duration, Pace *pace) {
    Result rc = 0;
    memset(pace, 0, sizeof(*pace));
    const u64 start = armGetSystemTick();
    while (R_SUCCEEDED(rc) && since_us(start) < duration) {
        u32 us = 0, converting = 0;
        rc = paced_capture(stack, delay, &us);
        if (R_SUCCEEDED(rc))
            rc = convert_slot(SCREEN_SLOT, &g_frames[0], &converting);
        if (R_SUCCEEDED(rc))
            pace_add(pace, us, &g_frames[0]);
    }
    pace->total = since_us(start);
    return rc;
}

static void test_stacks(void) {
    static const struct { const char *name; ViLayerStack stack; } stacks[] = {
        { "capturas", ViLayerStack_Screenshot }, { "pantalla", ViLayerStack_Lcd }, { "todo", ViLayerStack_Default },
        { "grabacion", ViLayerStack_Recording }, { "juego", ViLayerStack_ApplicationForDebug },
    };
    for (u32 i = 0; i < COUNT(stacks) && !g_vic.dead; i++) {
        Pace pace;
        Result rc = measure(stacks[i].stack, 0, 1000000, &pace);
        char name[40];
        snprintf(name, sizeof(name), "Capas de %s", stacks[i].name);
        show_pace(name, &pace, rc);
        if (!pace.count)
            continue;
        snprintf(name, sizeof(name), "capa-%s", stacks[i].name);
        save_image(name, &g_frames[0]);
        if (g_stack < 0 && pace.different)
            g_stack = stacks[i].stack;
    }
}

static void test_delays(void) {
    u32 best = 0;
    for (u32 delay = 0; delay <= 12000 && !g_vic.dead; delay += 4000) {
        Pace pace;
        Result rc = measure((ViLayerStack)g_stack, delay, 1500000, &pace);
        char name[40];
        snprintf(name, sizeof(name), "Espera de %u ms", delay / 1000);
        show_pace(name, &pace, rc);
        if (pace.different > best) {
            best = pace.different;
            g_delay = delay;
        }
    }
}

// MARK: Cadena completa

enum { VIDEO_FRAMES = 300, VIDEO_MAX = 0x1000000 };
static Semaphore g_free, g_ready;
static atomic_bool g_stop;
static struct { u8 *data; size_t size; u32 count, us, longest; Result rc; } g_video;

static void encode_thread(void *arg) {
    (void)arg;
    for (u32 n = 0;; n++) {
        semaphoreWait(&g_ready);
        if (atomic_load(&g_stop))
            break;
        EncStatus status = { 0 };
        u32 us = 0;
        g_video.rc = encode(&g_frames[n % FRAMES], n, &status, &us);
        if (R_FAILED(g_video.rc))
            atomic_store(&g_stop, true);
        const u32 size = frame_size(&status);
        if (R_SUCCEEDED(g_video.rc) && g_video.size + size <= VIDEO_MAX) {
            memcpy(g_video.data + g_video.size, g_encoder.bitstream.data, size);
            g_video.size += size;
            g_video.count++;
        }
        g_video.us += us;
        g_video.longest = us > g_video.longest ? us : g_video.longest;
        semaphoreSignal(&g_free);
    }
}

// Capturar y convertir en un hilo y codificar en otro, como lo haría LiteCast.
static void test_chain(void) {
    note("cadena completa");
    memset(&g_video, 0, sizeof(g_video));
    g_video.data = malloc(VIDEO_MAX);
    atomic_store(&g_stop, false);
    Thread thread;
    semaphoreInit(&g_free, FRAMES);
    semaphoreInit(&g_ready, 0);
    Result rc = g_video.data ? threadCreate(&thread, encode_thread, NULL, NULL, 0x4000, 0x2C, -2)
                             : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    if (R_FAILED(rc) || R_FAILED(rc = threadStart(&thread))) {
        result("Cadena completa: no se pudo preparar (0x%x)", rc);
        free(g_video.data);
        return;
    }
    u32 n = 0, converting = 0;
    Pace pace = { 0 };
    const u64 start = armGetSystemTick();
    for (; n < VIDEO_FRAMES; n++) {
        semaphoreWait(&g_free);
        if (atomic_load(&g_stop))
            break;
        u32 us = 0, one = 0;
        if (R_FAILED(rc = paced_capture((ViLayerStack)g_stack, g_delay, &one)))
            break;
        if (R_FAILED(rc = convert_slot(SCREEN_SLOT, &g_frames[n % FRAMES], &us)))
            break;
        converting += us;
        pace_add(&pace, one, &g_frames[n % FRAMES]);
        semaphoreSignal(&g_ready);
    }
    pace.total = since_us(start);
    svcSleepThread(100000000);  // Que termine lo que tenga pendiente
    atomic_store(&g_stop, true);
    semaphoreSignal(&g_ready);
    threadWaitForExit(&thread);
    threadClose(&thread);
    if (n)
        note("  convertir %u us, espera %u ms", converting / n, g_delay / 1000);
    if (g_video.count)
        note("  codificar %u us, max. %u, %lu KB", g_video.us / g_video.count, g_video.longest, g_video.size >> 10);
    show_pace("Cadena completa", &pace, R_FAILED(rc) ? rc : g_video.rc);
    save_headers("cadena.h264");
    save("cadena.h264", "ab", g_video.data, g_video.size);
    free(g_video.data);
}

// Si la consola se colgó hace poco, Atmosphère dejó un informe: se manda con los resultados.
static void collect_reports(void) {
    static const char *const folders[] = { "crash_reports", "fatal_reports", "fatal_errors" };
    const time_t now = time(NULL);
    for (u32 i = 0; i < COUNT(folders); i++) {
        char folder[64];
        snprintf(folder, sizeof(folder), "sdmc:/atmosphere/%s", folders[i]);
        DIR *dir = opendir(folder);
        for (struct dirent *entry; dir && (entry = readdir(dir));) {
            char path[400], name[80];
            struct stat info;
            snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name);
            if (stat(path, &info) || !S_ISREG(info.st_mode) || info.st_size > 0x100000 || now - info.st_mtime > 6 * 3600)
                continue;
            note("informe reciente de la consola: %s/%s", folders[i], entry->d_name);
            u8 *data = malloc((size_t)info.st_size);
            FILE *file = data ? fopen(path, "rb") : NULL;
            if (file && fread(data, 1, (size_t)info.st_size, file) == (size_t)info.st_size) {
                snprintf(name, sizeof(name), "consola-%.50s", entry->d_name);
                save(name, "wb", data, (size_t)info.st_size);
            }
            if (file)
                fclose(file);
            free(data);
        }
        if (dir)
            closedir(dir);
    }
}

static bool open_screen(void) {
    const Result rc = hw_screen_open(&g_shared, &g_vic);
    result("Memoria de la pantalla: 0x%x", rc);
    return R_SUCCEEDED(rc);
}

// MARK: Captura atascada

static bool try_way(const char *name, u32 stack, u64 wait_ns) {
    const u64 start = armGetSystemTick();
    const Result rc = hw_screen_capture(SCREEN_SLOT, (ViLayerStack)stack, wait_ns);
    note("  %s: 0x%x en %u ms", name, rc, since_us(start) / 1000);
    return R_SUCCEEDED(rc);
}

// Dice si la consola entrega la pantalla. Solo pregunta: la orden 3 (indicarle la memoria) atasca la captura hasta reiniciar.
static void test_stuck(void) {
    if (R_FAILED(capsscInitialize()))
        return;
    note("captura de la pantalla");
    const bool works = try_way("normal", ViLayerStack_Default, CAPTURE_NS);
    u8 *jpeg = works ? NULL : malloc(0x80000);
    if (jpeg) {
        u64 size = 0;
        const u64 start = armGetSystemTick();
        const Result rc = capsscCaptureJpegScreenShot(&size, jpeg, 0x80000, ViLayerStack_Default, 1000000000);
        note("  foto: 0x%x en %u ms, %lu KB", rc, since_us(start) / 1000, size >> 10);
        free(jpeg);
    }
    result("Captura: %s", works ? "funciona" : "sigue atascada");
    capsscExit();
}

// Cuántos programas más caben en el servicio de captura. Se sueltan enseguida: la consola también lo usa.
static u32 free_places(Result *stopped) {
    enum { MOST = 12 };
    Service places[MOST];
    u32 got = 0;
    *stopped = 0;
    while (got < MOST && R_SUCCEEDED(*stopped = smGetService(&places[got], "caps:sc")))
        got++;
    for (u32 i = 0; i < got; i++)
        serviceClose(&places[i]);
    return got;
}

static void show_places(const char *when) {
    const u64 start = armGetSystemTick();
    Result rc;
    const u32 got = free_places(&rc);
    result("Sitios libres %s: %u (0x%x) en %u ms", when, got, rc, since_us(start) / 1000);
}

// Los módulos que están en marcha ahora y la versión de cada overlay: alguno puede tener ocupado el servicio.
static void show_programs(void) {
    DIR *dir = opendir("sdmc:/atmosphere/contents");
    for (struct dirent *entry; dir && (entry = readdir(dir));) {
        char *end;
        u64 pid = 0;
        const u64 id = strtoull(entry->d_name, &end, 16);
        if (!*end && end - entry->d_name == 16 && R_SUCCEEDED(pmdmntGetProcessId(&pid, id)))
            note("  modulo en marcha: %s", entry->d_name);
    }
    if (dir)
        closedir(dir);
    dir = opendir("sdmc:/switch/.overlays");
    for (struct dirent *entry; dir && (entry = readdir(dir));) {
        char path[320];
        snprintf(path, sizeof(path), "sdmc:/switch/.overlays/%s", entry->d_name);
        FILE *file = strstr(entry->d_name, ".ovl") ? fopen(path, "rb") : NULL;
        if (!file)
            continue;
        static NacpStruct nacp;
        u32 size = 0;
        NroAssetHeader assets;
        const bool found = !fseek(file, 0x18, SEEK_SET) && fread(&size, 4, 1, file) && !fseek(file, size, SEEK_SET) &&
                           fread(&assets, sizeof(assets), 1, file) && assets.magic == NROASSETHEADER_MAGIC &&
                           !fseek(file, (long)(size + assets.nacp.offset), SEEK_SET) && fread(&nacp, sizeof(nacp), 1, file);
        fclose(file);
        note("  overlay: %s %.15s", entry->d_name, found ? nacp.display_version : "?");
    }
    if (dir)
        closedir(dir);
}

// ¿Contesta el módulo a la app de LiteCast? Pregunta quién juega, como ella, por la dirección interna y por la del wifi.
static void ask_players(const char *address) {
    const u64 start = armGetSystemTick();
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(8080) };
    const struct timeval limit = { .tv_usec = 400000 };
    char text[600], *line;
    const int size = snprintf(text, sizeof(text), "GET /jugadores HTTP/1.1\r\nHost: %s:8080\r\n\r\n", address);
    size_t len = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    inet_pton(AF_INET, address, &to.sin_addr);
    if (!connect(fd, (struct sockaddr *)&to, sizeof(to)) && send(fd, text, (size_t)size, 0) == size)
        for (ssize_t n; len < sizeof(text) - 1 && (n = recv(fd, text + len, sizeof(text) - 1 - len, 0)) > 0;)
            len += (size_t)n;
    close(fd);
    text[len] = 0;
    while ((line = strpbrk(text, "\r\n")))
        *line = ' ';
    result("Jugadores por %s: %u bytes en %u ms", address, (u32)len, since_us(start) / 1000);
    note("  %.200s", strstr(text, "2 ") ? text : "sin respuesta");
}

// ¿Quién ocupa el servicio de captura? Se cuenta con LiteCast en marcha y parado, y luego se le ocupa 15 s al volver a encenderlo.
static void test_sessions(void) {
    const u64 module = 0x00FF00004C434153ull;
    u64 pid = 0;
    note("LiteCast: %s", R_SUCCEEDED(pmdmntGetProcessId(&pid, module)) ? "en marcha" : "parado");
    ask_players("127.0.0.1");
    ask_players(link_address());
    show_programs();
    show_places("al empezar");
    svcSleepThread(500000000);
    show_places("medio segundo despues");
    test_stuck();
    if (R_FAILED(pmshellInitialize()))
        return;
    link_let_go();
    pmshellTerminateProgram(module);
    for (int i = 0; i < 50 && R_SUCCEEDED(pmdmntGetProcessId(&pid, module)); i++)
        svcSleepThread(100000000);
    note("LiteCast: %s", R_SUCCEEDED(pmdmntGetProcessId(&pid, module)) ? "no se para" : "parado");
    u64 used = 0, most = 0;  // Con LiteCast parado tiene que haber al menos 14 MB más que con él en marcha.
    if (R_SUCCEEDED(svcGetSystemInfo(&most, SystemInfoType_TotalPhysicalMemorySize, INVALID_HANDLE, 2)) &&
        R_SUCCEEDED(svcGetSystemInfo(&used, SystemInfoType_UsedPhysicalMemorySize, INVALID_HANDLE, 2)))
        result("Memoria de sistema con LiteCast parado: %u KB libres", (u32)((most - used) / 1024));
    show_places("con LiteCast parado");
    test_stuck();
    // Como si otra app lo tuviera cogido cuando LiteCast arranca, y lo soltara un rato después.
    const bool held = R_SUCCEEDED(capsscInitialize());
    const NcmProgramLocation location = { .program_id = module, .storageID = NcmStorageId_None };
    const Result rc = pmshellLaunchProgram(0, &location, &pid);
    pmshellExit();
    result("LiteCast otra vez en marcha: 0x%x; sitio ocupado: %s", rc, held ? "si" : "no");
    svcSleepThread(15000000000ull);
    if (held)
        capsscExit();
    result("Sitio libre otra vez");
}

static void test_capture(void) {
    Result rc = open_chip();
    if (R_FAILED(rc)) {
        result("Chip de video: 0x%x", rc);
        return;
    }
    g_stack = -1;
    rc = viGetDisplayVsyncEvent(&g_display, &g_vsync);
    note("aviso de cambio de pantalla: 0x%x", rc);
    if (R_SUCCEEDED(rc) && open_engines()) {
        if (open_screen() && start_drawing()) {
            if (find_capture()) {
                test_stacks();
                if (g_stack >= 0)
                    test_delays();
                if (g_stack >= 0 && !g_vic.dead && !g_enc.dead)
                    test_chain();
            }
            stop_drawing();
        }
        hw_screen_close(&g_shared, &g_vic);
    }
    close_engines();
    close_chip();
    eventClose(&g_vsync);
}

// MARK: Sonido

// Escucha un programa durante un segundo y anota lo fuerte que suena.
static void hear(const char *name, u64 process_id) {
    static s16 all[48][SOUND_BLOCK / 2];
    HwSound sound;
    Result rc = hw_sound_open(&sound, process_id);
    if (R_FAILED(rc)) {
        result("Sonido de %s (%lu): 0x%x", name, process_id, rc);
        return;
    }
    u32 blocks = 0, peak = 0;
    const u64 start = armGetSystemTick();
    while (blocks < COUNT(all) && since_us(start) < 1500000 && R_SUCCEEDED(rc = hw_sound_read(&sound, all[blocks], 300000000)))
        blocks++;
    const u32 us = since_us(start);
    for (u32 i = 0; i < blocks * SOUND_BLOCK / 2; i++) {
        const u32 level = (u32)abs(all[0][i]);
        peak = level > peak ? level : peak;
    }
    result("Sonido de %s (%lu): %u bloques en %u ms, pico %u (0x%x)", name, process_id, blocks, us / 1000, peak, rc);
    note("  %u Hz, %u canales, formato %u, estado %u", sound.info.rate, sound.info.channels, sound.info.format, sound.info.state);
    hw_sound_close(&sound);
    char file[40];
    snprintf(file, sizeof(file), "sonido-%s.pcm", name);
    save(file, "wb", all, blocks * SOUND_BLOCK);
}

static void test_sound(void) {
    enum { SAMPLES = 48000 * 2 };
    const size_t size = (SAMPLES * 4 + 0xFFF) & ~0xFFFul;
    s16 *tone = memalign(0x1000, size);
    if (!tone)
        return;
    memset(tone, 0, size);
    for (u32 i = 0; i < SAMPLES; i++)  // Muy bajito: 440 Hz a la izquierda y 880 a la derecha
        for (u32 side = 0; side < 2; side++)
            tone[i * 2 + side] = (s16)(600 * sinf(2 * (float)M_PI * 440 * (float)(side + 1) * (float)(i % 48000) / 48000));
    armDCacheFlush(tone, size);
    AudioOutBuffer buffer = { .buffer = tone, .buffer_size = size, .data_size = SAMPLES * 4 };
    Result rc = audoutInitialize();
    if (R_SUCCEEDED(rc))
        rc = audoutStartAudioOut();
    if (R_SUCCEEDED(rc))
        rc = audoutAppendAudioOutBuffer(&buffer);
    note("tono de prueba: 0x%x", rc);
    hear("esta-app", appletGetAppletResourceUserId());
    u64 game = 0;
    rc = pmdmntGetApplicationProcessId(&game);
    if (R_SUCCEEDED(rc))
        hear("juego", game);
    else
        note("sin juego abierto: 0x%x", rc);
    hear("todo", 0);
    audoutStopAudioOut();
    audoutExit();
    free(tone);
}

// MARK: Retraso

enum { DELAY_SECONDS = 24 };
static u64 g_vsyncs[DRAW_LOG];
static u32 g_vsync_count;

static u64 now_us(void) {
    return armTicksToNs(armGetSystemTick()) / 1000;
}

// Un pitido cada segundo, oído con la misma pieza que usa LiteCast: cuánto pasa desde que se entrega hasta que se copia.
static void test_sound_delay(void) {
    enum { BEEPS = 4, SAMPLES = 4800 };
    static s16 block[SOUND_BLOCK / 2];
    const size_t size = (SAMPLES * 4 + 0xFFF) & ~0xFFFul;
    s16 *beep = memalign(0x1000, size);
    HwSound sound;
    Result rc = beep ? hw_sound_open(&sound, appletGetAppletResourceUserId()) : MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    if (R_FAILED(rc)) {
        result("Retraso del sonido: 0x%x", rc);
        free(beep);
        return;
    }
    for (u32 i = 0; i < SAMPLES * 2; i++)
        beep[i] = i / 2 % 48 < 24 ? 1200 : -1200;
    armDCacheFlush(beep, size);
    AudioOutBuffer buffer = { .buffer = beep, .buffer_size = size, .data_size = SAMPLES * 4 };
    rc = audoutInitialize();
    if (R_SUCCEEDED(rc))
        rc = audoutStartAudioOut();
    for (u32 n = 0; n < BEEPS && R_SUCCEEDED(rc); n++) {
        for (u64 quiet = now_us(); now_us() - quiet < 500000;)  // Vacía lo del pitido anterior
            hw_sound_read(&sound, block, 100000000);
        AudioOutBuffer *released;
        u32 count = 0;
        audoutGetReleasedAudioOutBuffer(&released, &count);
        const u64 sent = now_us();
        rc = audoutAppendAudioOutBuffer(&buffer);
        bool found = false;
        while (R_SUCCEEDED(rc) && !found && now_us() - sent < 500000) {
            if (R_FAILED(hw_sound_read(&sound, block, 100000000)))
                continue;
            const u64 stamp = now_us() - 21333;  // Como lo marca LiteCast
            for (u32 i = 0; i < SOUND_BLOCK / 4 && !found; i++) {
                if (abs(block[i * 2]) < 600)
                    continue;
                found = true;
                note("pitido %u: copiado %ld us despues de entregarlo; su hora en LiteCast, %+ld us", n, (long)(now_us() - sent),
                     (long)(stamp + i * 1000000ull / 48000 - sent));
            }
        }
        if (!found)
            note("pitido %u: no aparece", n);
    }
    result("Retraso del sonido: 0x%x", rc);
    audoutStopAudioOut();
    audoutExit();
    hw_sound_close(&sound);
    free(beep);
}

// La cuadrícula con número, mientras el Mac la recibe a través de LiteCast. Queda anotado cuándo se dibujó cada una y cuándo
// cambió la pantalla: con eso se sabe cuánto tarda cada imagen en llegar. Primero ligera y después tan pesada como un juego.
static void test_delay(void) {
    test_sound_delay();
    g_noise = malloc(IMAGE_SIZE + NOISE_STEP * NOISE_STEPS);
    u32 seed = 1;
    for (size_t i = 0; g_noise && i < (IMAGE_SIZE + NOISE_STEP * NOISE_STEPS) / 4; i += 4) {
        seed = seed * 1664525 + 1013904223;
        for (u32 k = 0; k < 4; k++)  // De cuatro en cuatro puntos: parecido al detalle de un juego
            ((u32 *)g_noise)[i + k] = 0xFF000000 | (seed >> 8 & 0x7F7F7F);
    }
    memset(g_queued, 0, sizeof(g_queued));
    g_vsync_count = 0;
    atomic_store(&g_heavy, false);
    if (start_drawing()) {
        Result rc = viGetDisplayVsyncEvent(&g_display, &g_vsync);
        const u64 start = now_us();
        result("Cuadricula durante %u s (0x%x)", DELAY_SECONDS, rc);
        while (R_SUCCEEDED(rc) && now_us() - start < DELAY_SECONDS * 1000000ull) {
            atomic_store(&g_heavy, now_us() - start > DELAY_SECONDS * 500000ull);
            if (R_SUCCEEDED(eventWait(&g_vsync, 100000000)) && g_vsync_count < DRAW_LOG)
                g_vsyncs[g_vsync_count++] = now_us();
        }
        if (R_SUCCEEDED(rc))
            eventClose(&g_vsync);
        note("dibujar: %u us, max. %u", atomic_load(&g_draw_us), atomic_load(&g_draw_max));
        stop_drawing();
        save("dibujos.bin", "wb", g_queued, (atomic_load(&g_drawn) - FIRST_NUMBER) * sizeof(u64));
        save("pantalla.bin", "wb", g_vsyncs, g_vsync_count * sizeof(u64));
    }
    free(g_noise);
    g_noise = NULL;
}

static void run(LinkEvent what) {
    mkdir("sdmc:/config/litecast/prueba", 0777);
    g_start = armGetSystemTick();
    g_summary_lines = 0;
    DIR *old = opendir(FOLDER);  // Lo de la prueba anterior: que no se mezcle.
    for (struct dirent *entry; old && (entry = readdir(old));) {
        char path[320];
        snprintf(path, sizeof(path), FOLDER "%s", entry->d_name);
        remove(path);
    }
    if (old)
        closedir(old);
    note("LiteCast Prueba " VERSION "%s", link_connected() ? ", con el Mac" : "");
    collect_reports();
    test_system();
    if (what == LINK_RUN_SESSIONS) {
        test_sessions();
    } else if (what == LINK_RUN_DELAY) {
        test_delay();
    } else {
        test_sound();
        if (what != LINK_RUN_SOUND) {
            test_stuck();
            test_capture();
        }
    }
    note("terminado");
    link_folder(FOLDER);
}

static void show(bool done) {
    consoleClear();
    printf("\x1b[3;5H\x1b[1mLITECAST - BANCO DE PRUEBAS " VERSION "\x1b[0m");
    printf("\x1b[6;5HDeja esta pantalla abierta: el Mac manda las pruebas por wifi.");
    if (!link_listening())
        printf("\x1b[9;5HSin wifi. Lo intento de nuevo cada pocos segundos.");
    else {
        printf("\x1b[9;5HDireccion:  \x1b[1;36m%s\x1b[0m     Clave:  \x1b[1;36m%s\x1b[0m", link_address(), link_key());
        printf("\x1b[11;5H%s", link_connected() ? "\x1b[1;32mMac conectado.\x1b[0m" : "Esperando al Mac.");
    }
    printf("\x1b[14;5HDurante cada prueba se ven unas barras de color moviendose.");
    for (int i = 0; done && i < g_summary_lines; i++)
        printf("\x1b[%d;3H%s", 17 + i, g_summary[i]);
    printf("\x1b[42;5HA  Empezar una prueba sin el Mac        +  Salir");
    consoleUpdate(NULL);
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    pmdmntInitialize();
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/litecast", 0777);
    appletSetMediaPlaybackState(true);  // Que no se duerma ni se apague la pantalla mientras espera
    link_start();
    u64 tried = armGetSystemTick();
    bool done = false, changed = true;
    consoleInit(NULL);
    while (appletMainLoop()) {
        if (!link_listening() && since_us(tried) > 3000000) {
            changed |= link_start();
            tried = armGetSystemTick();
        }
        const LinkEvent event = link_listening() ? link_poll() : LINK_NOTHING;
        if (event == LINK_RELOAD)
            break;
        padUpdate(&pad);
        const u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus)
            break;
        if (event == LINK_RUN || event == LINK_RUN_SOUND || event == LINK_RUN_DELAY || event == LINK_RUN_SESSIONS || (down & HidNpadButton_A)) {
            consoleExit(NULL);
            run(event);
            consoleInit(NULL);
            done = true;
            changed = true;
        }
        if (changed || event == LINK_CHANGED)
            show(done);
        changed = false;
        svcSleepThread(16000000);
    }
    consoleExit(NULL);
    link_stop();
    appletSetMediaPlaybackState(false);
    pmdmntExit();
    return 0;
}
