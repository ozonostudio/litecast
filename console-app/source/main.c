// App de LiteCast para el menú homebrew: muestra el código y su QR, permite cambiarlo,
// y enciende o apaga el módulo sin reiniciar la consola.
#include <stdarg.h>
#include <stdio.h>
#include <arpa/inet.h>
#include <switch.h>

#include "connect_code.h"
#include "protocol.h"
#include "qr.h"

#define PROGRAM_ID  0x00FF00004C434153ULL
#define STATUS_PATH "sdmc:/config/litecast/status.ini"
#define KEY_PATH    "sdmc:/config/litecast/clave.bin"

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

// El módulo inventa otra clave al arrancar si no encuentra la suya, y con ella cambia el código.
static Result change_code(void) {
    Result rc = 0;
    if (module_running())
        rc = pmshellTerminateProgram(PROGRAM_ID);
    remove(STATUS_PATH);
    remove(KEY_PATH);
    svcSleepThread(500000000);
    return R_SUCCEEDED(rc) ? toggle_module() : rc;
}

// El código lo calcula el módulo. Devuelve false si todavía no lo ha escrito.
static bool read_code(char text[10]) {
    unsigned a, b;
    FILE *file = fopen(STATUS_PATH, "r");
    if (!file)
        return false;
    const bool found = fscanf(file, "[litecast]\ncodigo=%4u %4u", &a, &b) == 2;
    fclose(file);
    if (found)
        connect_code_text(a * 10000 + b, text);
    return found;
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
        draw_line(7, "\x1b[33mSin wifi.\x1b[0m Conecta la consola.");
    } else if (running) {
        const char *address = inet_ntoa((struct in_addr){ .s_addr = ip });
        char url[QR_MAX_TEXT + 1], code[10];
        if (read_code(code)) {
            snprintf(url, sizeof(url), "http://%s:%d/#%.4s%s", address, LC_PORT, code, code + 5);
            draw_qr(url);
            draw_line(8, "\x1b[1mTU CODIGO\x1b[0m");
            draw_line(10, "   \x1b[1;32m%s\x1b[0m", code);
        } else {
            draw_line(8, "Preparando el codigo...");
        }
        draw_line(14, "\x1b[1mMOVIL\x1b[0m");
        draw_line(16, "Escanea el QR");
        draw_line(19, "\x1b[1mTV U ORDENADOR\x1b[0m");
        draw_line(21, "\x1b[32m" CONNECT_PAGE "\x1b[0m");
        draw_line(23, "Si no abre: \x1b[32m%s:%d\x1b[0m", address, LC_PORT);
        draw_line(27, "Usa el mismo wifi que la consola.");
    } else {
        draw_line(7, "Enciendela para ver como conectarte.");
    }
    draw_line(32, "Transmision: %s", running ? "\x1b[32mencendida\x1b[0m" : "\x1b[31mapagada\x1b[0m");
    if (R_FAILED(last_error)) {
        draw_line(34, "\x1b[31mNo se pudo cambiar (0x%x).\x1b[0m", last_error);
        draw_line(35, "Falta la carpeta atmosphere?");
    }
    draw_line(39, "A  %s la transmision", running ? "Apagar" : "Encender");
    if (running)
        draw_line(41, "Y  Cambiar el codigo");
    draw_line(43, "+  Salir");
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
        if ((down & HidNpadButton_Y) && module_running())
            last_error = change_code();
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
