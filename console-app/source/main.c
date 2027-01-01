// App de LiteCast para el menú homebrew: muestra el código y su QR, permite cambiarlo, enseña quién juega y deja sacarlo,
// y enciende o apaga el módulo sin reiniciar la consola.
#include <string.h>
#include <stdio.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <switch.h>

#include "connect_code.h"
#include "players.h"
#include "protocol.h"
#include "ui.h"

#define PROGRAM_ID  0x00FF00004C434153ULL
#define STATUS_PATH "sdmc:/config/litecast/status.ini"
#define KEY_PATH    "sdmc:/config/litecast/clave.bin"

static bool module_running(void) {
    u64 pid = 0;
    return R_SUCCEEDED(pmdmntGetProcessId(&pid, PROGRAM_ID)) && pid;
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

static struct {
    bool open, asking;   // La pantalla de jugadores; y si se está preguntando si sacar al señalado
    int chosen;
    PlayerList list;
} players;

// Manda lo que haga falta al módulo y se queda con la lista que contesta.
static void update_players(const char *order) {
    char address[16] = "";
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip)
        inet_ntop(AF_INET, &ip, address, sizeof(address));
    if (!module_running())
        memset(&players.list, 0, sizeof(players.list));
    else
        players_ask(order, address, &players.list);
    if (players.list.card[players.chosen].state == PLAYER_FREE)
        players.asking = false;
}

// Antes de apagarlo quita los mandos de los que juegan: si no, la consola no recupera su memoria y no vuelve a encender.
static Result stop_module(void) {
    update_players("soltar");
    svcSleepThread(700000000);
    return pmshellTerminateProgram(PROGRAM_ID);
}

static Result toggle_module(void) {
    if (module_running())
        return stop_module();
    const NcmProgramLocation location = { .program_id = PROGRAM_ID, .storageID = NcmStorageId_None };
    u64 pid;
    return pmshellLaunchProgram(0, &location, &pid);
}

// El módulo inventa otra clave al arrancar si no encuentra la suya, y con ella cambia el código.
static Result change_code(void) {
    Result rc = 0;
    if (module_running())
        rc = stop_module();
    remove(STATUS_PATH);
    remove(KEY_PATH);
    svcSleepThread(500000000);
    return R_SUCCEEDED(rc) ? toggle_module() : rc;
}

static void draw(bool graphical, bool running, Result last_error) {
    static struct { ConnectionScreen screen; PlayerList list; int chosen; bool open, asking; } previous, now;
    static bool drawn;
    ConnectionScreen screen = { .running = running, .error = last_error };
    for (int i = 0; i < UI_PLAYERS; i++)
        screen.playing += players.list.card[i].state == PLAYER_HERE;
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip) {
        inet_ntop(AF_INET, &ip, screen.address, sizeof(screen.address));
        if (running && read_code(screen.code))
            snprintf(screen.url, sizeof(screen.url), "http://%.15s:%d/#%.4s%.4s",
                     screen.address, LC_PORT, screen.code, screen.code + 5);
    }
    memset(&now, 0, sizeof(now));
    now.screen = screen;
    now.open = players.open;
    if (players.open) {
        now.list = players.list;
        now.chosen = players.chosen;
        now.asking = players.asking;
    }
    if (drawn && !memcmp(&now, &previous, sizeof(now))) return;
    previous = now;
    drawn = true;
    if (graphical) {
        u32 stride;
        u32 *buffer = framebufferBegin(&fb, &stride);
        if (players.open)
            ui_draw_players(buffer, stride, &screen, &players.list, players.chosen, players.asking);
        else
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

// Botones de la pantalla de jugadores.
static void handle_players(u64 down) {
    const bool taken = players.list.card[players.chosen].state != PLAYER_FREE;
    if (!players.asking && (down & HidNpadButton_AnyLeft))
        players.chosen = (players.chosen + UI_PLAYERS - 1) % UI_PLAYERS;
    else if (!players.asking && (down & HidNpadButton_AnyRight))
        players.chosen = (players.chosen + 1) % UI_PLAYERS;
    else if (down & HidNpadButton_B) {
        players.open = players.asking;
        players.asking = false;
    } else if ((down & HidNpadButton_A) && players.asking) {
        char order[20];
        snprintf(order, sizeof(order), "sacar?%d", players.chosen + 2);
        players.asking = false;
        update_players(order);
        svcSleepThread(250000000);  // Lo hace enseguida, pero después de contestar.
        update_players("jugadores");
    } else if ((down & HidNpadButton_A) && taken)
        players.asking = true;
    else if ((down & HidNpadButton_X) && !players.asking && players.list.out)
        update_players("perdonar");
}

int main(int argc, char *argv[]) {
    (void)argc;
    (void)argv;
    bool graphical = init_screen();
    if (!graphical) consoleInit(NULL);
    // Con esta app abierta, la consola quita los mandos que la app no admita, también los de los jugadores conectados.
    // Se admiten todos, pero solo la maneja el primero.
    padConfigureInput(8, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);
    nifmInitialize(NifmServiceType_User);
    const bool network = R_SUCCEEDED(socketInitializeDefault());
    pmdmntInitialize();
    pmshellInitialize();

    Result last_error = 0;
    for (u32 frame = 0; appletMainLoop(); frame++) {
        padUpdate(&pad);
        u64 down = padGetButtonsDown(&pad);
        if (down & HidNpadButton_Plus)
            break;
        if (players.open)
            handle_players(down);
        else {
            if (down & HidNpadButton_A)
                last_error = toggle_module();
            if ((down & HidNpadButton_Y) && module_running())
                last_error = change_code();
            players.open = graphical && network && (down & HidNpadButton_X) && module_running();
        }
        if (network && graphical && frame % 60 == 0)
            update_players("jugadores");
        if (frame % 60 == 0 || down)
            draw(graphical, module_running(), last_error);
        svcSleepThread(16000000);
    }

    if (network)
        socketExit();
    pmshellExit();
    pmdmntExit();
    nifmExit();
    if (graphical) {
        framebufferClose(&fb);
        plExit();
    } else consoleExit(NULL);
    return 0;
}
