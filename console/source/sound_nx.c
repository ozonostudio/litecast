#include "sound_nx.h"
#include "platform.h"
#include "sound_hw.h"

#define GAME_CHECK_MS 1000
#define BLOCK_US      21333
#define BLOCK_WAIT_NS 200000000

static struct {
    bool open, heard;
    u64 game;        // 0: ninguno
    u32 checked_ms;  // Última vez que se miró qué juego hay
    HwSound sound;
} g_sound;

static u64 current_game(void) {
    u64 id = 0;
    if (R_FAILED(pmdmntInitialize()))
        return 0;
    if (R_FAILED(pmdmntGetApplicationProcessId(&id)))
        id = 0;
    pmdmntExit();
    return id;
}

void own_sound_close(void) {
    if (g_sound.open)
        hw_sound_close(&g_sound.sound);
    g_sound.open = false;
    g_sound.game = 0;
    g_sound.checked_ms = 0;
}

Result own_sound_read(void *buf, size_t max, size_t *size, u64 *timestamp_us) {
    *size = 0;
    if (max < SOUND_BLOCK)
        return MAKERESULT(Module_Libnx, LibnxError_BadInput);
    const u32 now = plat_now_ms();
    if (!g_sound.checked_ms || now - g_sound.checked_ms >= GAME_CHECK_MS) {
        const u64 game = current_game();
        if (game != g_sound.game)
            own_sound_close();
        g_sound.game = game;
        g_sound.checked_ms = now ? now : 1;
    }
    if (!g_sound.game) {
        plat_sleep_ms(50);
        return 0;
    }
    if (!g_sound.open) {
        const Result rc = hw_sound_open(&g_sound.sound, g_sound.game);
        if (R_FAILED(rc)) {
            own_sound_close();
            return rc;
        }
        plat_log("sonido propio: abierto, %u Hz, %u canales, formato %u", g_sound.sound.info.rate,
                 g_sound.sound.info.channels, g_sound.sound.info.format);
        g_sound.open = true;
        g_sound.heard = false;
    }
    const Result rc = hw_sound_read(&g_sound.sound, buf, BLOCK_WAIT_NS);
    if (R_VALUE(rc) == KERNELRESULT(TimedOut))
        return 0;  // El juego está en pausa o no suena nada
    if (R_FAILED(rc)) {
        own_sound_close();
        return rc;
    }
    if (!g_sound.heard)
        plat_log("sonido propio: llega el primer bloque");
    g_sound.heard = true;
    *size = SOUND_BLOCK;
    *timestamp_us = armTicksToNs(armGetSystemTick()) / 1000 - BLOCK_US;
    return 0;
}
