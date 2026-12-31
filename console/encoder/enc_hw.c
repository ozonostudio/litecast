#include "enc_hw.h"

#include <malloc.h>
#include <string.h>

// Órdenes de host1x, el bus por el que se manda trabajo a los motores de vídeo del Tegra
#define OP_SETCLASS(id)         ((id) << 6)
#define OP_INCR(offset, count)  (1u << 28 | (offset) << 16 | (count))
#define OP_NONINCR(offset, count) (2u << 28 | (offset) << 16 | (count))
#define REG_METHOD              0x10
#define REG_INCR_SYNCPT         0x0
#define WHEN_DONE               (1u << 8)
#define TIMEOUT_US              1000000
#define PATIENCE                120  // Esperas seguidas

#define COMMANDS_SIZE 0x4000

Result hw_open(HwEngine *engine, const char *device, u32 host_class) {
    memset(engine, 0, sizeof(*engine));
    engine->host_class = host_class;
    Result rc = nvChannelCreate(&engine->channel, device);
    if (R_SUCCEEDED(rc))
        rc = nvioctlChannel_GetSyncpt(engine->channel.fd, 0, &engine->syncpt);
    if (R_SUCCEEDED(rc))
        rc = hw_alloc(&engine->commands, COMMANDS_SIZE, false);
    return rc;
}

void hw_close(HwEngine *engine) {
    nvChannelClose(&engine->channel);
    hw_free(&engine->commands, NULL, NULL);
}

Result hw_alloc(HwBuffer *buffer, size_t size, bool blocks) {
    memset(buffer, 0, sizeof(*buffer));
    size = (size + 0xFFF) & ~(size_t)0xFFF;
    buffer->data = memalign(0x20000, size);
    if (!buffer->data)
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    memset(buffer->data, 0, size);
    return nvMapCreate(&buffer->map, buffer->data, (u32)size, 0x20000, blocks ? NvKind_Generic_16BX2 : NvKind_Pitch,
                       false);
}

Result hw_import(HwBuffer *buffer, u32 nvmap_id) {
    memset(buffer, 0, sizeof(*buffer));
    // Sin nvMapLoadRemote: también pregunta el tipo de memoria, y para la de la pantalla el sistema responde con un error.
    NvMap *map = &buffer->map;
    Result rc = nvioctlNvmap_FromId(nvMapGetFd(), nvmap_id, &map->handle);
    if (R_FAILED(rc))
        return rc;
    map->id = nvmap_id;
    map->has_init = true;
    rc = nvioctlNvmap_Param(nvMapGetFd(), map->handle, NvMapParam_Size, &map->size);
    if (R_FAILED(rc))
        nvMapClose(map);
    return rc;
}

Result hw_map(HwEngine *engine, HwBuffer *buffer, u32 *address) {
    if (*address)
        return 0;
    nvioctl_command_buffer_map map = { .handle = nvMapGetHandle(&buffer->map) };
    Result rc = nvioctlChannel_MapCommandBuffer(engine->channel.fd, &map, 1, false);
    if (R_SUCCEEDED(rc))
        *address = map.iova;
    return rc;
}

static void unmap(HwEngine *engine, HwBuffer *buffer, u32 *address) {
    if (!engine || !*address)
        return;
    nvioctl_command_buffer_map map = { .handle = nvMapGetHandle(&buffer->map), .iova = *address };
    nvioctlChannel_UnmapCommandBuffer(engine->channel.fd, &map, 1, false);
    *address = 0;
}

void hw_free(HwBuffer *buffer, HwEngine *enc, HwEngine *vic) {
    unmap(enc, buffer, &buffer->enc);
    unmap(vic, buffer, &buffer->vic);
    // Un motor que no respondió puede seguir escribiendo aquí: esa memoria ya no se reutiliza.
    bool busy = (enc && enc->dead) || (vic && vic->dead);
    if (!busy) {
        nvMapClose(&buffer->map);
        free(buffer->data);
    }
    memset(buffer, 0, sizeof(*buffer));
}

static void word(HwEngine *engine, u32 value) {
    ((u32 *)engine->commands.data)[engine->words++] = value;
}

void hw_begin(HwEngine *engine) {
    engine->words = 0;
    word(engine, OP_SETCLASS(engine->host_class));
}

void hw_method(HwEngine *engine, u32 method, u32 value) {
    word(engine, OP_INCR(REG_METHOD, 2));
    word(engine, method >> 2);
    word(engine, value);
}

Result hw_run(HwEngine *engine, u32 *us) {
    if (engine->dead)
        return MAKERESULT(Module_Libnx, LibnxError_NotInitialized);
    word(engine, OP_NONINCR(REG_INCR_SYNCPT, 1));
    word(engine, WHEN_DONE | engine->syncpt);
    __asm__ __volatile__("dsb sy" ::: "memory");

    nvioctl_cmdbuf commands = { .mem = nvMapGetHandle(&engine->commands.map), .words = engine->words };
    nvioctl_syncpt_incr incr = { .syncpt_id = engine->syncpt, .syncpt_incrs = 1, .waitbase_id = UINT32_MAX,
                                 .next = UINT32_MAX, .prev = UINT32_MAX };
    // La biblioteca copia estas dos listas aunque estén vacías.
    nvioctl_reloc no_relocs[1];
    nvioctl_reloc_shift no_shifts[1];
    nvioctl_fence fence;
    u64 start = armGetSystemTick();
    Result rc = nvioctlChannel_Submit(engine->channel.fd, &commands, 1, no_relocs, no_shifts, 0, &incr, 1, &fence, 1);
    if (R_FAILED(rc))
        return rc;
    // Al cerrar un juego el chip puede quedarse parado muchos segundos y luego seguir. Medido: cerrarlo a medias bloquea la
    // consola entera, así que se espera.
    const Result late = MAKERESULT(Module_LibnxNvidia, LibnxNvidiaError_Timeout);
    rc = late;
    for (int i = 0; i < PATIENCE && rc == late; i++)
        rc = nvFenceWait(&fence, TIMEOUT_US);
    *us = (u32)(armTicksToNs(armGetSystemTick() - start) / 1000);
    engine->dead = R_FAILED(rc);
    return rc;
}

static Result encoder_buffer(HwEngine *engine, HwBuffer *buffer, size_t size) {
    Result rc = hw_alloc(buffer, size, false);
    return R_SUCCEEDED(rc) ? hw_map(engine, buffer, &buffer->enc) : rc;
}

Result hw_encoder_init(HwEncoder *e, HwEngine *engine) {
    memset(e, 0, sizeof(*e));
    struct { HwBuffer *buffer; size_t size; } list[] = {
        { &e->setup, ENC_SETUP_SIZE }, { &e->status, ENC_STATUS_SIZE + ENC_BLOCKS * 16 }, { &e->history, ENC_HISTORY_SIZE },
        { &e->coloc[0], ENC_BLOCKS * 64 }, { &e->coloc[1], ENC_BLOCKS * 64 },
        { &e->mepred[0], ENC_BLOCKS * 64 }, { &e->mepred[1], ENC_BLOCKS * 64 }, { &e->rc, 0x10000 },
        { &e->ref[0], ENC_REF_SIZE }, { &e->ref[1], ENC_REF_SIZE }, { &e->bitstream, HW_BITSTREAM_SIZE },
    };
    for (size_t i = 0; i < sizeof(list) / sizeof(*list); i++) {
        Result rc = encoder_buffer(engine, list[i].buffer, list[i].size);
        if (R_FAILED(rc))
            return rc;
    }
    return 0;
}

void hw_encoder_exit(HwEncoder *e, HwEngine *engine) {
    HwBuffer *list[] = { &e->setup, &e->status, &e->history, &e->coloc[0], &e->coloc[1], &e->mepred[0],
                         &e->mepred[1], &e->rc, &e->ref[0], &e->ref[1], &e->bitstream };
    for (size_t i = 0; i < sizeof(list) / sizeof(*list); i++)
        if (list[i]->data)
            hw_free(list[i], engine, NULL);
}

Result hw_encode(HwEncoder *e, HwEngine *engine, const HwBuffer *input, const EncFrame *frame,
                 EncStatus *status, u32 *us) {
    const u32 from = e->last, to = !e->last;
    enc_setup(e->setup.data, frame);
    memset(e->status.data, 0, 0x100);

    hw_begin(engine);
    hw_method(engine, 0x200, 1);                                   // H.264
    // Guarda la referencia y el movimiento; el bit 12 deja que el propio chip corte si tarda demasiado.
    hw_method(engine, 0x700, 3 | 1 << 8 | 1 << 9 | 1 << 12);
    hw_method(engine, 0x704, frame->index);
    hw_method(engine, 0x710, e->setup.enc >> 8);
    hw_method(engine, 0x718, e->status.enc >> 8);
    hw_method(engine, 0x71C, e->bitstream.enc >> 8);
    hw_method(engine, 0x720, e->history.enc >> 8);
    hw_method(engine, 0x724, e->rc.enc >> 8);
    hw_method(engine, 0x728, e->coloc[from].enc >> 8);
    hw_method(engine, 0x72C, e->coloc[to].enc >> 8);
    hw_method(engine, 0x738, e->mepred[from].enc >> 8);
    hw_method(engine, 0x73C, e->mepred[to].enc >> 8);
    // El color de las referencias se indica desde el principio del brillo: su distancia ya va en enc_setup().
    hw_method(engine, 0x730, e->ref[to].enc >> 8);
    hw_method(engine, 0x74C, e->ref[to].enc >> 8);
    hw_method(engine, 0x734, input->enc >> 8);
    hw_method(engine, 0x740, (input->enc + ENC_LUMA_SIZE) >> 8);
    if (!frame->idr) {
        hw_method(engine, 0x400, e->ref[from].enc >> 8);
        hw_method(engine, 0x440, e->ref[from].enc >> 8);
    }
    hw_method(engine, 0x300, 1 << 8);
    Result rc = hw_run(engine, us);
    if (R_FAILED(rc))
        return rc;
    *status = enc_status(e->status.data);
    e->last = to;
    return 0;
}

Result hw_convert(HwConverter *c, HwEngine *engine, const HwBuffer *input, u32 offset, const VicSource *source,
                  const HwBuffer *output, u32 *us) {
    Result rc = 0;
    if (!c->config.data)
        rc = hw_alloc(&c->config, VIC_CONFIG_SIZE, false);
    if (R_SUCCEEDED(rc))
        rc = hw_map(engine, &c->config, &c->config.vic);
    if (R_FAILED(rc))
        return rc;
    size_t size = vic_setup(c->config.data, source);
    hw_begin(engine);
    hw_method(engine, 0x200, 1);
    hw_method(engine, 0x704, (u32)(size / 16) << 16);
    hw_method(engine, 0x708, c->config.vic >> 8);
    hw_method(engine, 0x720, output->vic >> 8);
    hw_method(engine, 0x724, (output->vic + ENC_LUMA_SIZE) >> 8);
    hw_method(engine, 0x400, (input->vic + offset) >> 8);
    hw_method(engine, 0x300, 1 << 8);
    return hw_run(engine, us);
}
