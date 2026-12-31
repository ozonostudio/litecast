// App de LiteCast para el menú homebrew: muestra el código y su QR, permite cambiarlo,
// y enciende o apaga el módulo sin reiniciar la consola.
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <switch.h>

#include "connect_code.h"
#include "protocol.h"
#include "ui.h"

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

static Framebuffer fb;

static bool init_screen(void) {
    PlFontData font;
    if (R_FAILED(plInitialize(PlServiceType_User))) return false;
    if (R_SUCCEEDED(plGetSharedFontByType(&font, PlSharedFontType_Standard)) && ui_init(font.address) &&
        R_SUCCEEDED(framebufferCreate(&fb, nwindowGetDefault(), UI_WIDTH, UI_HEIGHT, PIXEL_FORMAT_RGBA_8888, 2))) {
        if (R_SUCCEEDED(framebufferMakeLinear(&fb))) return true;
        framebufferClose(&fb);
    }
    plExit();
    return false;
}

static void draw(bool graphical, bool running, Result last_error) {
    static ConnectionScreen previous;
    static bool drawn;
    ConnectionScreen screen = { .running = running, .error = last_error };
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip) {
        inet_ntop(AF_INET, &ip, screen.address, sizeof(screen.address));
        if (running && read_code(screen.code))
            snprintf(screen.url, sizeof(screen.url), "http://%.15s:%d/#%.4s%.4s",
                     screen.address, LC_PORT, screen.code, screen.code + 5);
    }
    if (drawn && !memcmp(&screen, &previous, sizeof(screen))) return;
    previous = screen;
    drawn = true;
    if (graphical) {
        u32 stride;
        u32 *buffer = framebufferBegin(&fb, &stride);
        ui_draw(buffer, stride, &screen);
        framebufferEnd(&fb);
    } else {
        // Si no se puede abrir la fuente compartida, se conserva el acceso manual.
        consoleClear();
        printf("\n   LiteCast  |  %s\n\n", running ? "Encendida" : "Apagada");
        if (!screen.address[0]) printf("   Sin wifi. Conecta la consola.\n");
        else if (running) printf("   Codigo: %s\n   " CONNECT_PAGE "  |  %s:%d\n",
                                 screen.code[0] ? screen.code : "Preparando...", screen.address, LC_PORT);
        if (last_error) printf("   Error 0x%x. Revisa la carpeta atmosphere.\n", last_error);
        printf("\n   A  %s   %s   +  Salir", running ? "Apagar" : "Encender", running ? "Y  Cambiar codigo" : "");
        consoleUpdate(NULL);
    }
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    bool graphical = init_screen();
    if (!graphical) consoleInit(NULL);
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
            draw(graphical, module_running(), last_error);
        svcSleepThread(16000000);
    }

    pmshellExit();
    pmdmntExit();
    nifmExit();
    if (graphical) {
        framebufferClose(&fb);
        plExit();
    } else consoleExit(NULL);
    return 0;
}
