// App de LiteCast para el menú homebrew: muestra el QR para el móvil y el código para la TV,
// el código para jugar desde el móvil,
// y permite encender o apagar el módulo sin reiniciar la consola.
#include <stdarg.h>
#include <stdio.h>
#include <arpa/inet.h>
#include <switch.h>

#include "connect_code.h"
#include "protocol.h"
#include "qr.h"

#define PROGRAM_ID  0x00FF00004C434153ULL
#define STATUS_PATH "sdmc:/config/litecast/status.ini"

static bool module_running(void) {
    u64 pid = 0;
    return R_SUCCEEDED(pmdmntGetProcessId(&pid, PROGRAM_ID)) && pid;
}

static Result toggle_module(void) {
    if (module_running())
        return pmshellTerminateProgram(PROGRAM_ID);
    const NcmProgramLocation location = { .program_id = PROGRAM_ID, .storageID = NcmStorageId_None };
    u64 pid;
    return pmshellLaunchProgram(0, &location, &pid);
}

// El código lo inventa el módulo cada vez que arranca. Devuelve -1 si todavía no lo ha escrito.
static int read_player_code(void) {
    int code = -1;
    FILE *file = fopen(STATUS_PATH, "r");
    if (file) {
        if (fscanf(file, "[litecast]\ncodigo=%4d", &code) != 1)
            code = -1;
        fclose(file);
    }
    return code;
}

// Texto a la izquierda y QR a la derecha; la pantalla tiene 80x45 caracteres cuadrados.
#define TEXT_COLUMN  4
#define QR_ROW       6
#define QR_COLUMN    43
#define QR_MARGIN    4   // Los lectores necesitan un borde blanco de cuatro módulos.

static void draw_qr(const char *url) {
    uint8_t qr[QR_SIZE][QR_SIZE];
    if (!qr_encode(url, qr))
        return;
    for (int y = -QR_MARGIN; y < QR_SIZE + QR_MARGIN; y++) {
        printf("\x1b[%d;%dH", QR_ROW + QR_MARGIN + y, QR_COLUMN);
        for (int x = -QR_MARGIN; x < QR_SIZE + QR_MARGIN; x++) {
            bool black = y >= 0 && y < QR_SIZE && x >= 0 && x < QR_SIZE && qr[y][x];
            printf(black ? "\x1b[0m " : "\x1b[107m ");
        }
    }
    printf("\x1b[0m");
}

static void draw_line(int row, const char *fmt, ...) {
    printf("\x1b[%d;%dH", row, TEXT_COLUMN);
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
}

static void draw(bool running, Result last_error) {
    u32 ip = 0;
    bool online = R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip;

    consoleClear();
    draw_line(4, "\x1b[1mLITECAST\x1b[0m");
    if (!online) {
        draw_line(7, "\x1b[33mLa consola no tiene conexion.\x1b[0m");
        draw_line(8, "Conectala al wifi de casa.");
    } else if (running) {
        const char *address = inet_ntoa((struct in_addr){ .s_addr = ip });
        char url[QR_MAX_TEXT + 1];
        int code = read_player_code();
        int len = snprintf(url, sizeof(url), "http://%s:%d", address, LC_PORT);
        if (code >= 0)
            snprintf(url + len, sizeof(url) - len, "/#%04d", code);
        draw_qr(url);
        draw_line(7, "\x1b[1mMOVIL O TABLET\x1b[0m");
        draw_line(9, "Conectalo al mismo wifi que la consola");
        draw_line(10, "y escanea el codigo con la camara.");
        draw_line(12, "\x1b[1mTV U ORDENADOR\x1b[0m");
        const u32 connect = connect_code(ntohl(ip));
        if (connect != NO_CONNECT_CODE) {
            char text[10];
            connect_code_text(connect, text);
            draw_line(14, "En el mismo wifi, abre el navegador en");
            draw_line(15, "\x1b[32m" CONNECT_PAGE "\x1b[0m");
            draw_line(16, "y escribe este codigo:");
            draw_line(18, "   \x1b[1;32m%s\x1b[0m", text);
            draw_line(20, "O escribe solo: \x1b[32m%s\x1b[0m", address);
        } else {
            draw_line(14, "En el mismo wifi, abre el navegador y");
            draw_line(15, "escribe solo esto:");
            draw_line(17, "   \x1b[1;32m%s\x1b[0m", address);
        }
        draw_line(21, "Si no abre: \x1b[32m%s:%d\x1b[0m", address, LC_PORT);
        if (code >= 0) {
            draw_line(23, "\x1b[1mJUGADOR 2\x1b[0m");
            draw_line(25, "Pulsa Jugar en el movil antes de abrir");
            draw_line(26, "el juego. Codigo: \x1b[1;32m%04d\x1b[0m", code);
        }
        draw_line(29, "Luego ve al menu HOME y abre el juego.");
    } else {
        draw_line(7, "Enciende la transmision para ver como");
        draw_line(8, "conectar la TV, el movil o el ordenador.");
    }
    draw_line(32, "Transmision: %s", running ? "\x1b[32mencendida\x1b[0m" : "\x1b[31mapagada\x1b[0m");
    if (R_FAILED(last_error)) {
        draw_line(34, "\x1b[31mNo se pudo cambiar (error 0x%x).\x1b[0m", last_error);
        draw_line(35, "Copiaste la carpeta atmosphere?");
    } else if (running) {
        draw_line(34, "Al arrancar la consola tarda unos 15");
        draw_line(35, "segundos en responder.");
    }
    draw_line(39, "A  %s la transmision", running ? "Apagar" : "Encender");
    draw_line(41, "+  Salir");
    consoleUpdate(NULL);
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    consoleInit(NULL);
    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    nifmInitialize(NifmServiceType_User);
    pmdmntInitialize();
    pmshellInitialize();

    Result last_error = 0;
    for (u32 frame = 0; appletMainLoop(); frame++) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus)
            break;
        if (down & HidNpadButton_A)
            last_error = toggle_module();
        if (frame % 60 == 0 || down)
            draw(module_running(), last_error);
        svcSleepThread(16000000);
    }

    pmshellExit();
    pmdmntExit();
    nifmExit();
    consoleExit(NULL);
    return 0;
}
