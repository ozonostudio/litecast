#include "sound_hw.h"

#include <malloc.h>
#include <string.h>

// FinalOutputRecorderBuffer, según switchbrew.org
typedef struct {
    u64 released, next, data, capacity, size, offset;
} RecorderBuffer;

static Result append(HwSound *sound, u64 block) {
    const RecorderBuffer buffer = { .data = (u64)(sound->memory + block * SOUND_BLOCK), .capacity = SOUND_BLOCK,
                                    .size = SOUND_BLOCK };
    const u64 id = block + 1;
    armDCacheFlush((void *)buffer.data, SOUND_BLOCK);
    return serviceDispatchIn(&sound->recorder, 3, id,
        .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_In },
        .buffers = { { &buffer, sizeof(buffer) } },
    );
}

Result hw_sound_open(HwSound *sound, u64 process_id) {
    memset(sound, 0, sizeof(*sound));
    sound->memory = memalign(0x1000, SOUND_BLOCKS * SOUND_BLOCK);
    if (!sound->memory)
        return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
    memset(sound->memory, 0, SOUND_BLOCKS * SOUND_BLOCK);
    Result rc = smGetService(&sound->manager, "audrec:u");
    const struct { u32 rate, channels; u64 process_id; } in = { 48000, 2, process_id };
    if (R_SUCCEEDED(rc))
        rc = serviceDispatchInOut(&sound->manager, 0, in, sound->info,
            .in_num_handles = 1,
            .in_handles = { CUR_PROCESS_HANDLE },
            .out_num_objects = 1,
            .out_objects = &sound->recorder,
        );
    Handle event = INVALID_HANDLE;
    if (R_SUCCEEDED(rc))
        rc = serviceDispatch(&sound->recorder, 4, .out_handle_attrs = { SfOutHandleAttr_HipcCopy }, .out_handles = &event);
    if (R_SUCCEEDED(rc))
        eventLoadRemote(&sound->released, event, true);
    for (u64 i = 0; i < SOUND_BLOCKS && R_SUCCEEDED(rc); i++)
        rc = append(sound, i);
    if (R_SUCCEEDED(rc))
        rc = serviceDispatch(&sound->recorder, 1);
    if (R_FAILED(rc))
        hw_sound_close(sound);
    return rc;
}

void hw_sound_close(HwSound *sound) {
    if (serviceIsActive(&sound->recorder))
        serviceDispatch(&sound->recorder, 2);
    if (eventActive(&sound->released))
        eventClose(&sound->released);
    serviceClose(&sound->recorder);
    serviceClose(&sound->manager);
    free(sound->memory);
    sound->memory = NULL;
}

Result hw_sound_read(HwSound *sound, void *block, u64 timeout_ns) {
    if (sound->done_next == sound->done_count) {
        struct { u64 count, time; } out = { 0 };
        for (int attempt = 0; attempt < 2; attempt++) {
            memset(sound->done, 0, sizeof(sound->done));
            Result rc = serviceDispatchOut(&sound->recorder, 5, out,
                .buffer_attrs = { SfBufferAttr_HipcMapAlias | SfBufferAttr_Out },
                .buffers = { { sound->done, sizeof(sound->done) } },
            );
            if (R_FAILED(rc))
                return rc;
            sound->done_next = 0;
            sound->done_count = (u32)out.count < SOUND_BLOCKS ? (u32)out.count : SOUND_BLOCKS;
            if (sound->done_count || attempt)
                break;
            if (R_FAILED(rc = eventWait(&sound->released, timeout_ns)))
                return rc;
        }
        if (!sound->done_count)
            return KERNELRESULT(TimedOut);
    }
    const u64 id = sound->done[sound->done_next++];
    if (id < 1 || id > SOUND_BLOCKS)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    armDCacheFlush(sound->memory + (id - 1) * SOUND_BLOCK, SOUND_BLOCK);
    memcpy(block, sound->memory + (id - 1) * SOUND_BLOCK, SOUND_BLOCK);
    return append(sound, id - 1);
}
