// LiteCast: módulo de sistema que sirve por wifi la imagen y el sonido del juego en curso.
#include <switch.h>

#include "platform.h"
#include "platform_nx.h"
#include "protocol.h"
#include "server.h"

// Solo lo usa libnx para los sockets: (128K + 8K + 9K + 9K) * 4 = 624K, más margen.
#define INNER_HEAP_SIZE 0xB0000

#define BOOT_WINDOW_MS 60000

static const SocketInitConfig g_socket_config = {
    .tcp_tx_buf_size     = 0x8000,
    .tcp_rx_buf_size     = 0x2000,
    .tcp_tx_buf_max_size = 0x20000,
    .tcp_rx_buf_max_size = 0,
    .udp_tx_buf_size     = 0x2400,
    .udp_rx_buf_size     = 0x2400,
    .sb_efficiency       = 4,
    .num_bsd_sessions    = 3,  // Dos hilos de envío más el principal.
    .bsd_service_type    = BsdServiceType_Auto,  // bsd:s si se puede: el puerto 80 suele estar reservado.
};

u32 __nx_applet_type = AppletType_None;
u32 __nx_fs_num_sessions = 1;

void __libnx_initheap(void) {
    static u8 heap[INNER_HEAP_SIZE] __attribute__((aligned(0x1000)));
    extern void *fake_heap_start;
    extern void *fake_heap_end;
    fake_heap_start = heap;
    fake_heap_end = heap + sizeof(heap);
}

void __appInit(void) {
    if (R_FAILED(smInitialize()))
        svcExitProcess();
    if (R_SUCCEEDED(setsysInitialize())) {
        SetSysFirmwareVersion fw;
        if (R_SUCCEEDED(setsysGetFirmwareVersion(&fw)))
            hosversionSet(MAKEHOSVERSION(fw.major, fw.minor, fw.micro));
        setsysExit();
    }
    if (R_SUCCEEDED(fsInitialize()))
        platform_log_open();
}

void __appExit(void) {
    platform_capture_close();
    nifmExit();
    socketExit();
    platform_log_close();
    fsExit();
    smExit();
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;

    const u16 player_code = platform_new_player_code();

    // Al arrancar la consola se deja terminar al sistema antes de pedir memoria y red.
    // Si se enciende más tarde, desde la app o Ultrahand, no hace falta esperar.
    if (plat_now_ms() < BOOT_WINDOW_MS)
        plat_sleep_ms(15000);

    if (hosversionBefore(6, 0, 0)) {
        plat_log("hace falta firmware 6.0.0 o superior");
        return 0;
    }

    Result rc;
    while (R_FAILED(rc = platform_capture_open())) {
        plat_log("grc:d no disponible: 0x%x", rc);
        plat_sleep_ms(10000);
    }
    while (R_FAILED(rc = socketInitialize(&g_socket_config))) {
        plat_log("red no disponible: 0x%x", rc);
        plat_sleep_ms(10000);
    }
    if (R_FAILED(rc = nifmInitialize(NifmServiceType_User)))
        plat_log("sin codigo de conexion: 0x%x", rc);  // Se puede seguir entrando con la dirección
    server_run(LC_PORT, LC_WEB_PORT, player_code);
    return 0;
}
