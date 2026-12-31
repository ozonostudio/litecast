#include "screen_hw.h"

#include <string.h>

// Busca la memoria de la pantalla por su tamaño. De las demás solo se mira cuánto ocupan: leer algunas cuelga la consola.
// Se crea al arrancar, así que es de las primeras.
static Result find_memory(HwBuffer *memory) {
    HwBuffer own;
    Result rc = hw_alloc(&own, 0x1000, false);
    const u32 last = nvMapGetId(&own.map);
    hw_free(&own, NULL, NULL);
    for (u32 id = 1; R_SUCCEEDED(rc) && id < last; id++) {
        if (R_FAILED(hw_import(memory, id)))
            continue;
        if (nvMapGetSize(&memory->map) == SCREEN_SLOTS * SCREEN_SLOT_SIZE)
            return 0;
        hw_free(memory, NULL, NULL);
    }
    return R_FAILED(rc) ? rc : MAKERESULT(Module_Libnx, LibnxError_NotFound);
}

Result hw_screen_open(HwScreen *screen, HwEngine *vic) {
    memset(screen, 0, sizeof(*screen));
    Result rc = capsscInitialize();
    screen->caps = R_SUCCEEDED(rc);
    if (R_SUCCEEDED(rc))
        rc = find_memory(&screen->memory);
    if (R_SUCCEEDED(rc))
        rc = hw_map(vic, &screen->memory, &screen->memory.vic);
    return rc;
}

void hw_screen_close(HwScreen *screen, HwEngine *vic) {
    hw_free(&screen->memory, NULL, vic);
    if (screen->caps)
        capsscExit();
    screen->caps = false;
}

Result hw_screen_capture(u32 slot, ViLayerStack stack, u64 timeout_ns) {
    // caps:sc 5, CaptureRawImageToAttachedSharedBuffer. La documentación solo dice que recibe 16 bytes; el orden de los
    // dos primeros datos se averiguó probando.
    const struct { u32 slot, stack; u64 timeout; } in = { slot, stack, timeout_ns };
    return serviceDispatchIn(capsscGetServiceSession(), 5, in);
}

Result hw_screen_convert(HwScreen *screen, HwConverter *converter, HwEngine *vic, u32 slot, const HwBuffer *output, u32 *us) {
    const VicSource source = { .width = ENC_W, .height = ENC_H, .pitch = ENC_W * 4, .rows = 768, .block_gobs_log2 = 4,
                               .cache_width = 2, .format = 31, .to_yuv = true };
    return hw_convert(converter, vic, &screen->memory, slot * SCREEN_SLOT_SIZE, &source, output, us);
}
