#include "players.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#include "protocol.h"

static bool ask(const char *order, const char *address, char *answer, size_t max) {
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return false;
    const struct timeval limit = { .tv_usec = 400000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof(limit));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &limit, sizeof(limit));
    struct sockaddr_in to = { .sin_family = AF_INET, .sin_port = htons(LC_PORT) };
    char request[128];
    const int size = snprintf(request, sizeof(request), "GET /%s HTTP/1.1\r\nHost: %s:%d\r\n\r\n", order, address, LC_PORT);
    size_t len = 0;
    if (inet_pton(AF_INET, address, &to.sin_addr) == 1 && !connect(fd, (struct sockaddr *)&to, sizeof(to)) &&
        send(fd, request, (size_t)size, 0) == size)
        for (ssize_t n; len < max - 1 && (n = recv(fd, answer + len, max - 1 - len, 0)) > 0;)
            len += (size_t)n;
    close(fd);
    answer[len] = '\0';
    return !strncmp(answer, "HTTP/1.1 200", 12);
}

static bool read_list(const char *answer, PlayerList *list) {
    const char *line = strstr(answer, "\r\n\r\n");
    if (!line)
        return false;
    bool ended = false;
    for (line += 4; *line; line += strcspn(line, "\n"), line += *line == '\n') {
        int number;
        char state[12], kind[24];
        unsigned seconds;
        if (sscanf(line, "fuera %d", &list->out) == 1)
            ended = true;  // La última línea: ha llegado entera.
        else if (sscanf(line, "mirando %d", &list->watching) != 1 &&
                 sscanf(line, "%d %11s %u %23[^\n]", &number, state, &seconds, kind) == 4 && number >= 2 &&
                 number < 2 + UI_PLAYERS) {
            PlayerCard *card = &list->card[number - 2];
            card->state = !strcmp(state, "jugando") ? PLAYER_HERE : !strcmp(state, "ausente") ? PLAYER_AWAY : PLAYER_FREE;
            card->minutes = card->state == PLAYER_HERE ? seconds / 60 : 0;
            if (card->state != PLAYER_FREE)
                strcpy(card->kind, kind);
        }
    }
    return ended;
}

bool players_ask(const char *order, const char *address, PlayerList *list) {
    static bool outside;  // La dirección interna no vale en esta consola
    char answer[1024];
    memset(list, 0, sizeof(*list));
    bool found = !outside && ask(order, "127.0.0.1", answer, sizeof(answer));
    if (!found && address[0] && ask(order, address, answer, sizeof(answer)))
        found = outside = true;
    list->ready = found && read_list(answer, list);
    return list->ready;
}
