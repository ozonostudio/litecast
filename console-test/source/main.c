// Prueba del codificador propio de LiteCast. Se abre desde el menú homebrew, tarda menos de un minuto y deja
// los resultados en /config/litecast/prueba. No cambia ningún ajuste ni instala nada.
#include <malloc.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <switch.h>

#include "enc_hw.h"

#define FOLDER      "sdmc:/config/litecast/prueba/"
#define GRC_PROGRAM 0x0100000000000035ULL
#define INPUTS      8
#define COUNT(list) (sizeof(list) / sizeof(*(list)))

// Para el vídeo hace falta el acceso de los módulos del sistema; para la pantalla, el normal de una app.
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
    static const char *const pools[] = { "juegos", "applets", "sistema", "video" };
    for (u32 i = 0; i < COUNT(pools); i++) {
        u64 total = 0, used = 0;
        Result rc = svcGetSystemInfo(&total, 0, INVALID_HANDLE, i);
        if (R_SUCCEEDED(rc))
            rc = svcGetSystemInfo(&used, 1, INVALID_HANDLE, i);
        note("memoria de %s: %lu KB, libres %lu KB (0x%x)", pools[i], total >> 10, (total - used) >> 10, rc);
    }
}

static void test_screenshot(void) {
    note("captura de pantalla normal");
    Result rc = capsscInitialize();
    u8 *jpeg = malloc(CAPSSC_JPEG_BUFFER_SIZE);
    if (R_SUCCEEDED(rc) && jpeg) {
        u64 size = 0, total = 0;
        int count = 0;
        for (; count < 10; count++) {
            u64 start = armGetSystemTick();
            rc = capsscCaptureJpegScreenShot(&size, jpeg, CAPSSC_JPEG_BUFFER_SIZE, ViLayerStack_Screenshot, 1000000000);
            if (R_FAILED(rc))
                break;
            total += armTicksToNs(armGetSystemTick() - start) / 1000;
        }
        if (count) {
            result("Captura normal: %lu ms cada una, %lu KB", total / count / 1000, size >> 10);
            save("captura.jpg", "wb", jpeg, size);
        }
    }
    if (R_FAILED(rc))
        result("Captura normal: error 0x%x", rc);
    free(jpeg);
    capsscExit();
}

// Con un juego abierto, la grabadora de la consola tiene lista su propia configuración del mismo chip. Se copia,
// sin cambiar nada, para comparar con la de LiteCast si algo no sale.
static void test_reference(void) {
    note("configuracion de la grabadora");
    u64 pid = 0;
    Handle debug;
    Result rc = pmdmntGetProcessId(&pid, GRC_PROGRAM);
    if (R_SUCCEEDED(rc))
        rc = svcDebugActiveProcess(&debug, pid);
    if (R_FAILED(rc)) {
        note("no se pudo mirar: 0x%x", rc);
        return;
    }
    enum { CHUNK = 0x100000, FOUND = 8, SIZE = 0x1000 };
    u8 *chunk = malloc(CHUNK), *found = calloc(FOUND, SIZE);
    u64 where[FOUND], read = 0, start = armGetSystemTick();
    u32 count = 0;
    // Mientras tanto la grabadora está parada, así que no se escribe en la tarjeta y hay un límite de tiempo.
    for (u64 at = 0; chunk && found && count < FOUND;) {
        MemoryInfo info;
        u32 page;
        if (R_FAILED(svcQueryDebugProcessMemory(&info, &page, debug, at)) || info.addr + info.size <= at)
            break;
        at = info.addr + info.size;
        if ((info.perm & Perm_Rw) != Perm_Rw || (info.type & 0xFF) == MemType_Io)
            continue;
        for (u64 a = info.addr; a < at && count < FOUND; a += CHUNK) {
            u64 size = at - a < CHUNK ? at - a : CHUNK;
            if (armTicksToNs(armGetSystemTick() - start) > 2000000000ULL)
                goto done;
            if (R_FAILED(svcReadDebugProcessMemory(chunk, debug, a, size)))
                continue;
            read += size;
            for (u64 i = 0; i + 4 <= size && count < FOUND; i += 0x100) {
                if (!enc_is_setup(*(u32 *)(chunk + i)))
                    continue;
                u64 copy = size - i < SIZE ? size - i : SIZE;
                memcpy(found + count * SIZE, chunk + i, copy);
                where[count++] = a + i;
            }
        }
    }
done:
    svcCloseHandle(debug);
    note("mirados %lu KB en %lu ms", read >> 10, armTicksToNs(armGetSystemTick() - start) / 1000000);
    for (u32 i = 0; i < count; i++)
        note("  configuracion %u en 0x%lx", i, where[i]);
    result("Referencia de la grabadora: %u", count);
    if (count)
        save("grabadora.bin", "wb", found, count * SIZE);
    free(chunk);
    free(found);
}

static HwEngine g_enc, g_vic;
static HwEncoder g_encoder;
static HwBuffer g_inputs[INPUTS], g_pitch;
static EncVariant g_best = { .name = "bloques log2", .block_height = 2, .mbc_mb_size = 80 };

static Result encode(const HwBuffer *input, const EncVariant *variant, bool idr, u32 index, int qp, EncStatus *status,
                     u32 *us) {
    static u32 idr_id;
    idr_id += idr;
    const EncFrame frame = { .idr = idr, .index = index, .idr_id = idr_id, .qp = qp,
                             .bitstream_size = HW_BITSTREAM_SIZE };
    return hw_encode(&g_encoder, &g_enc, input, variant, &frame, status, us);
}

static u32 frame_size(const EncStatus *status) {
    u32 size = (status->bits + 7) / 8;
    return size < HW_BITSTREAM_SIZE ? size : HW_BITSTREAM_SIZE;
}

static bool prepare_encoder(void) {
    note("abriendo el codificador");
    Result rc = hw_open(&g_enc, "/dev/nvhost-msenc", 0x21);
    note("codificador: 0x%x, contador %u", rc, g_enc.syncpt);
    if (R_SUCCEEDED(rc))
        rc = hw_encoder_init(&g_encoder, &g_enc);
    for (u32 i = 0; i < INPUTS && R_SUCCEEDED(rc); i++) {
        rc = hw_alloc(&g_inputs[i], ENC_NV12_SIZE, true);
        if (R_SUCCEEDED(rc))
            rc = hw_map(&g_enc, &g_inputs[i], &g_inputs[i].enc);
        if (R_SUCCEEDED(rc))
            test_nv12(g_inputs[i].data, i, false);
    }
    if (R_SUCCEEDED(rc))
        rc = hw_alloc(&g_pitch, ENC_NV12_SIZE, false);
    if (R_SUCCEEDED(rc))
        rc = hw_map(&g_enc, &g_pitch, &g_pitch.enc);
    if (R_SUCCEEDED(rc))
        test_nv12(g_pitch.data, 0, true);
    if (R_FAILED(rc))
        result("Codificador: no se pudo abrir (0x%x)", rc);
    note("memoria preparada: 0x%x", rc);
    return R_SUCCEEDED(rc);
}

static void test_layouts(void) {
    static const EncVariant list[] = {
        { .name = "bloques log2", .block_height = 2 },
        { .name = "bloques en GOB", .block_height = 4 },
        { .name = "bloques log2, modo 1", .block_height = 2, .bl_mode = 1 },
        { .name = "bloques en GOB, modo 1", .block_height = 4, .bl_mode = 1 },
        { .name = "bloques log2 mas 1", .block_height = 3 },
        { .name = "bloques en lineas", .block_height = 32 },
        { .name = "sin bloques", .pitch = true },
    };
    int best = -1;
    for (u32 i = 0; i < COUNT(list) && !g_enc.dead; i++) {
        EncVariant variant = list[i];
        variant.mbc_mb_size = 80;
        EncStatus status = { 0 };
        u32 us = 0;
        note("imagen completa, %s", variant.name);
        Result rc = encode(variant.pitch ? &g_pitch : &g_inputs[0], &variant, true, 0, 26, &status, &us);
        if (R_FAILED(rc)) {
            result("Imagen, %s: error 0x%x", variant.name, rc);
            continue;
        }
        const u8 *reference = g_encoder.ref[g_encoder.last].data;
        int match = enc_match(reference, 0);
        note("  error %u/%u, %u bytes, QP %u, %u us, parecido %d.%02d dB, intra %u inter %u, %u ciclos", status.error,
             status.ucode_error, frame_size(&status), status.qp, us, match / 100, match % 100, status.intra, status.inter,
             status.cycles);
        char name[32];
        snprintf(name, sizeof(name), "imagen-%u.h264", i);
        save_headers(name);
        save(name, "ab", g_encoder.bitstream.data, frame_size(&status));
        if (i == 0)
            save("imagen-0-referencia.bin", "wb", reference, ENC_REF_SIZE);
        if (match > best) {
            best = match;
            g_best = variant;
        }
    }
    result("Imagen: %d.%02d dB con %s", best / 100, best < 0 ? 0 : best % 100, g_best.name);
}

static void test_motion(void) {
    static const EncVariant list[] = {
        { .name = "80", .mbc_mb_size = 80 },
        { .name = "80 con historia", .mbc_mb_size = 80, .temporal = true },
        { .name = "45", .mbc_mb_size = 45 },
        { .name = "128", .mbc_mb_size = 128 },
        { .name = "256", .mbc_mb_size = 256 },
        { .name = "0", .mbc_mb_size = 0 },
    };
    if (g_best.pitch)  // El resto de pruebas usan imágenes por bloques.
        g_best = (EncVariant){ .name = "bloques log2", .block_height = 2 };
    u32 best_size = UINT32_MAX;
    const EncVariant layout = g_best;
    for (u32 i = 0; i < COUNT(list) && !g_enc.dead; i++) {
        EncVariant variant = layout;
        variant.mbc_mb_size = list[i].mbc_mb_size;
        variant.temporal = list[i].temporal;
        char name[32];
        snprintf(name, sizeof(name), "movimiento-%u.h264", i);
        save_headers(name);
        note("movimiento, busqueda %s", list[i].name);
        u32 total = 0, longest = 0;
        int match = 9999;
        bool ok = true;
        for (u32 n = 0; n < INPUTS && ok; n++) {
            EncStatus status = { 0 };
            u32 us = 0;
            Result rc = encode(&g_inputs[n], &variant, n == 0, n, 26, &status, &us);
            ok = R_SUCCEEDED(rc) && !status.error && !status.ucode_error;
            note("  %u: 0x%x, error %u/%u, %u bytes, %u us, intra %u inter %u", n, rc, status.error, status.ucode_error,
                 frame_size(&status), us, status.intra, status.inter);
            if (R_FAILED(rc))
                break;
            save(name, "ab", g_encoder.bitstream.data, frame_size(&status));
            int m = enc_match(g_encoder.ref[g_encoder.last].data, n);
            match = m < match ? m : match;
            if (n)
                total += frame_size(&status);
            longest = us > longest ? us : longest;
        }
        note("  %s: %u bytes por fotograma, hasta %u us, parecido minimo %d.%02d dB", ok ? "bien" : "mal",
             total / (INPUTS - 1), longest, match / 100, match % 100);
        if (ok && match > 2500 && total < best_size) {
            best_size = total;
            g_best = variant;
        }
    }
    if (best_size == UINT32_MAX)
        result("Movimiento: ninguna variante sirve");
    else
        result("Movimiento: bien con busqueda %u%s", g_best.mbc_mb_size, g_best.temporal ? " e historia" : "");
}

static void test_speed(const char *label, const char *file) {
    enum { FRAMES = 120 };
    note("velocidad, %s", label);
    if (file)
        save_headers(file);
    u64 total = 0, bytes = 0;
    u32 longest = 0, n = 0;
    for (; n < FRAMES; n++) {
        EncStatus status = { 0 };
        u32 us = 0;
        // Va y vuelve por las imágenes, para que el movimiento sea continuo.
        u32 step = n % (2 * INPUTS - 2), input = step < INPUTS ? step : 2 * INPUTS - 2 - step;
        if (R_FAILED(encode(&g_inputs[input], &g_best, n == 0, n, 26, &status, &us)) || status.error)
            break;
        if (file)
            save(file, "ab", g_encoder.bitstream.data, frame_size(&status));
        total += us;
        bytes += frame_size(&status);
        longest = us > longest ? us : longest;
    }
    if (n < FRAMES)
        result("Velocidad, %s: fallo en el fotograma %u", label, n);
    else
        result("%s: %lu us por fotograma, max. %u, %lu Mbps a 60", label, total / n, longest, bytes / n * 480 / 1000000);
}

static void test_clock(void) {
    test_speed("Reloj normal", "video.h264");
    MmuRequest request;
    Result rc = mmuInitialize();
    if (R_FAILED(rc)) {
        note("reloj del codificador: 0x%x", rc);
        return;
    }
    rc = mmuRequestInitialize(&request, MmuModuleId_Nvenc, 8, false);
    if (R_SUCCEEDED(rc)) {
        u32 hz = 0;
        rc = mmuRequestSetAndWait(&request, 716800000, -1);
        mmuRequestGet(&request, &hz);
        note("reloj pedido: 0x%x, ahora %u Hz", rc, hz);
        test_speed("Reloj alto", NULL);
        mmuRequestSetAndWait(&request, 0, -1);
        mmuRequestFinalize(&request);
    }
    mmuExit();
}

static HwBuffer g_converted;
static HwConverter g_converter;
static int g_matrix = 1;

static bool prepare_converter(void) {
    note("abriendo el conversor");
    Result rc = hw_open(&g_vic, "/dev/nvhost-vic", 0x5D);
    note("conversor: 0x%x, contador %u", rc, g_vic.syncpt);
    if (R_SUCCEEDED(rc))
        rc = hw_alloc(&g_converted, ENC_NV12_SIZE, true);
    if (R_SUCCEEDED(rc))
        rc = hw_map(&g_vic, &g_converted, &g_converted.vic);
    if (R_SUCCEEDED(rc) && !g_enc.dead && g_enc.syncpt)
        rc = hw_map(&g_enc, &g_converted, &g_converted.enc);
    if (R_FAILED(rc))
        result("Conversor: no se pudo abrir (0x%x)", rc);
    return R_SUCCEEDED(rc);
}

static void test_convert(void) {
    enum { ROWS = 768, GOBS = 16 };
    HwBuffer rgba;
    Result rc = hw_alloc(&rgba, ENC_W * 4 * ROWS, true);
    if (R_SUCCEEDED(rc))
        rc = hw_map(&g_vic, &rgba, &rgba.vic);
    if (R_FAILED(rc)) {
        note("imagen de color: 0x%x", rc);
        return;
    }
    for (u32 y = 0; y < ENC_H; y++)
        for (u32 x = 0; x < ENC_W; x++)
            test_rgba(x, y, 0, (u8 *)rgba.data + bl_offset(x * 4, y, ENC_W * 4, GOBS));
    u32 best = UINT32_MAX, time = 0;
    for (int matrix = 0; matrix <= 2 && !g_vic.dead; matrix++) {
        const VicSource source = { ENC_W, ENC_H, ENC_W * 4, ROWS, 4, 31, matrix };
        u32 us = 0, error = 0;
        note("conversion de color %d", matrix);
        rc = hw_convert(&g_converter, &g_vic, &rgba, 0, &source, &g_converted, &us);
        note("  0x%x, %u us", rc, us);
        if (R_FAILED(rc))
            continue;
        const u8 *luma = g_converted.data, *chroma = luma + ENC_LUMA_SIZE;
        for (u32 bar = 0; bar < 8; bar++) {
            u32 x = bar * ENC_W / 8 + 80, y = 90;
            size_t at = bl_offset(x, y / 2, ENC_W, ENC_BLOCK_GOBS);
            u8 got[3] = { luma[bl_offset(x, y, ENC_W, ENC_BLOCK_GOBS)], chroma[at], chroma[at + 1] }, want[3];
            test_yuv(x, y, 0, want);
            note("  barra %u: %u %u %u, esperado %u %u %u", bar, got[0], got[1], got[2], want[0], want[1], want[2]);
            for (int i = 0; i < 3; i++)
                error += (u32)abs(got[i] - want[i]);
        }
        char name[32];
        snprintf(name, sizeof(name), "color-%d.nv12", matrix);
        save(name, "wb", g_converted.data, ENC_NV12_SIZE);
        if (matrix && error < best) {
            best = error;
            g_matrix = matrix;
            time = us;
        }
    }
    if (best == UINT32_MAX)
        result("Conversion de color: ninguna sirve");
    else
        result("Conversion de color %d: %u us, diferencia media %u", g_matrix, time, best / 24);
    hw_free(&rgba, NULL, &g_vic);
}

// La memoria en la que el sistema dibuja HOME y sus menús
typedef struct {
    s32 count, unused;
    struct { u64 offset, size; s32 width, height; } slots[16];
} SharedLayout;

static Result shared_buffer(u64 id, u32 *nvmap, u64 *size, SharedLayout *layout) {
    const struct { u64 id, aruid; } in = { id, appletGetAppletResourceUserId() };
    struct { u32 nvmap, unused; u64 size; } out = { 0 };
    Result rc = serviceDispatchInOut(viGetSession_ISystemDisplayService(), 8225, in, out,
        .in_send_pid = true,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
        .buffers = { { layout, sizeof(*layout) } },
    );
    *nvmap = out.nvmap;
    *size = out.size;
    return rc;
}

static void test_home(void) {
    note("imagen de HOME");
    u64 handle = 0, size = 0;
    u32 nvmap = 0;
    SharedLayout layout = { 0 };
    Result rc = appletGetSystemSharedBufferHandle(&handle);
    note("identificador: 0x%x, %lu", rc, handle);
    rc = viInitialize(ViServiceType_Default);
    if (R_FAILED(rc)) {
        result("HOME: pantalla no disponible (0x%x)", rc);
        return;
    }
    // Si el sistema no da el identificador a esta app, se prueban los primeros: son números pequeños.
    rc = handle ? shared_buffer(handle, &nvmap, &size, &layout) : MAKERESULT(Module_Libnx, LibnxError_NotFound);
    note("identificador %lu: 0x%x", handle, rc);
    for (u64 id = 0; R_FAILED(rc) && id < 16; id++) {
        rc = shared_buffer(id, &nvmap, &size, &layout);
        note("identificador %lu: 0x%x", id, rc);
    }
    if (R_FAILED(rc)) {
        result("HOME: el sistema no da su imagen (0x%x)", rc);
        viExit();
        return;
    }
    note("memoria %u, %lu KB, %d imagenes", nvmap, size >> 10, layout.count);
    HwBuffer shared;
    rc = hw_import(&shared, nvmap);
    note("compartida: 0x%x, %u KB, tipo 0x%x", rc, shared.map.size >> 10, (u32)shared.map.kind);
    if (R_SUCCEEDED(rc))
        rc = hw_map(&g_vic, &shared, &shared.vic);
    u32 done = 0;
    for (int i = 0; R_SUCCEEDED(rc) && i < layout.count && i < 16 && !g_vic.dead; i++) {
        const u32 width = (u32)layout.slots[i].width, height = (u32)layout.slots[i].height;
        note("  %d: %ux%u, posicion 0x%lx, %lu bytes", i, width, height, layout.slots[i].offset, layout.slots[i].size);
        u32 rows = (height + 127) & ~127u;
        // Solo se lee lo que encaja con seguridad dentro de la memoria compartida.
        if (width != ENC_W || height != ENC_H || layout.slots[i].offset % 256 ||
            layout.slots[i].offset + (u64)width * 4 * rows > shared.map.size)
            continue;
        const VicSource source = { width, height, width * 4, rows, 4, 31, g_matrix };
        u32 us = 0;
        Result step = hw_convert(&g_converter, &g_vic, &shared, (u32)layout.slots[i].offset, &source, &g_converted, &us);
        note("  conversion: 0x%x, %u us", step, us);
        if (R_FAILED(step))
            break;
        char name[32];
        snprintf(name, sizeof(name), "home-%d.nv12", i);
        save(name, "wb", g_converted.data, ENC_NV12_SIZE);
        if (!g_converted.enc || g_enc.dead)
            continue;
        EncStatus status = { 0 };
        step = encode(&g_converted, &g_best, true, 0, 24, &status, &us);
        note("  codificada: 0x%x, error %u/%u, %u bytes, %u us", step, status.error, status.ucode_error,
             frame_size(&status), us);
        if (R_FAILED(step))
            continue;
        snprintf(name, sizeof(name), "home-%d.h264", i);
        save_headers(name);
        save(name, "ab", g_encoder.bitstream.data, frame_size(&status));
        done++;
    }
    result("HOME: %u de %d imagenes (0x%x)", done, layout.count, rc);
    hw_free(&shared, NULL, &g_vic);
    viExit();
}

static void run(void) {
    mkdir("sdmc:/config", 0777);
    mkdir("sdmc:/config/litecast", 0777);
    mkdir("sdmc:/config/litecast/prueba", 0777);
    g_start = armGetSystemTick();
    g_summary_lines = 0;
    remove(FOLDER "informe.txt");
    note("LiteCast Prueba 0.1");
    test_system();
    test_screenshot();
    test_reference();

    if (serviceIsActive(nvGetServiceSession()))
        note("aviso: el acceso al chip de la pantalla seguia abierto");
    __nx_nv_service_type = NvServiceType_System;
    Result rc = nvInitialize();
    if (R_SUCCEEDED(rc))
        rc = nvMapInit();
    if (R_SUCCEEDED(rc))
        rc = nvFenceInit();
    note("acceso al chip de video: 0x%x", rc);
    if (R_FAILED(rc)) {
        result("Chip de video: sin acceso (0x%x)", rc);
    } else {
        bool encoder = prepare_encoder();
        if (encoder) {
            test_layouts();
            test_motion();
            test_clock();
        }
        if (prepare_converter()) {
            test_convert();
            if (!g_vic.dead)
                test_home();
        }
    }
    note("cerrando");
    hw_free(&g_converter.config, NULL, &g_vic);
    if (g_converted.owned)
        hw_free(&g_converted, &g_enc, &g_vic);
    for (u32 i = 0; i < INPUTS; i++)
        if (g_inputs[i].owned)
            hw_free(&g_inputs[i], &g_enc, NULL);
    if (g_pitch.owned)
        hw_free(&g_pitch, &g_enc, NULL);
    hw_encoder_exit(&g_encoder, &g_enc);
    hw_close(&g_vic);
    hw_close(&g_enc);
    nvFenceExit();
    nvMapExit();
    nvExit();
    __nx_nv_service_type = NvServiceType_Auto;
    note("terminado");
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    PadState pad;
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    padInitializeDefault(&pad);
    pmdmntInitialize();
    bool done = false, waiting = true;
    consoleInit(NULL);
    while (appletMainLoop()) {
        if (waiting) {
            consoleClear();
            printf("\x1b[4;5H\x1b[1mLITECAST - PRUEBA DE VIDEO\x1b[0m");
            if (!done) {
                printf("\x1b[7;5HComprueba si tu consola puede usar el video propio de LiteCast.");
                printf("\x1b[8;5HNo instala nada ni cambia ajustes.");
                printf("\x1b[11;5HMejor con un juego abierto en segundo plano.");
                printf("\x1b[12;5HLa pantalla se quedara quieta o en negro menos de un minuto.");
                printf("\x1b[15;5HSi pasan dos minutos sin cambios, manten pulsado el boton de");
                printf("\x1b[16;5Hencendido 12 segundos. El informe se guarda igualmente.");
                printf("\x1b[20;5H\x1b[1;32mA\x1b[0m  Empezar");
            } else {
                for (int i = 0; i < g_summary_lines; i++)
                    printf("\x1b[%d;3H%s", 7 + i, g_summary[i]);
                printf("\x1b[34;5HListo. Los resultados estan en la microSD:");
                printf("\x1b[35;5H/config/litecast/prueba");
            }
            printf("\x1b[40;5H+  Salir");
            consoleUpdate(NULL);
            waiting = false;
        }
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus)
            break;
        if ((down & HidNpadButton_A) && !done) {
            consoleExit(NULL);
            appletSetMediaPlaybackState(true);  // Que no se duerma a mitad
            run();
            appletSetMediaPlaybackState(false);
            consoleInit(NULL);
            done = waiting = true;
        }
        svcSleepThread(16000000);
    }
    consoleExit(NULL);
    pmdmntExit();
    return 0;
}
