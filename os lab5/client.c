#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <ctype.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>

#define SRV_FIFO "/tmp/bs_server.fifo"
#define BS 10
#define FLEET_N 10

static const int FLEET[FLEET_N] = {4,3,3,2,2,2,1,1,1,1};

enum { ST_LOGIN, ST_LOBBY, ST_PLACE, ST_BATTLE, ST_OVER };

static char login[32];
static char myfifo[96];
static int  fifofd = -1, srvfd = -1;
static int  state = ST_LOGIN;
static char own[BS][BS], enemy[BS][BS];   
static int  myvals[4 * FLEET_N];          

static void send_srv(const char *fmt, ...) {
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof buf - 2, fmt, ap);
    va_end(ap);
    buf[n] = '\n'; buf[n + 1] = '\0';
    write(srvfd, buf, (size_t)n + 1);     
}

static void print_boards(void) {
    printf("\n      ВАШ ФЛОТ                  ПРОТИВНИК\n   ");
    for (int i = 0; i < BS; i++) printf("%c ", 'a' + i);
    printf("      ");
    for (int i = 0; i < BS; i++) printf("%c ", 'a' + i);
    printf("\n");
    for (int y = 0; y < BS; y++) {
        printf("%2d ", y + 1);
        for (int x = 0; x < BS; x++) printf("%c ", own[y][x]);
        printf("   %2d ", y + 1);
        for (int x = 0; x < BS; x++) printf("%c ", enemy[y][x]);
        printf("\n");
    }
    fflush(stdout);
}

static int parse_cell(const char *s, int *x, int *y) {
    char a[16] = "", b[16] = "";
    int n = sscanf(s, "%15s %15s", a, b);
    if (n == 2 && isalpha((unsigned char)a[0]) && a[1] == '\0' &&
        isdigit((unsigned char)b[0])) {
        *x = tolower((unsigned char)a[0]) - 'a';
        *y = atoi(b) - 1;
    } else if (n == 2 && isdigit((unsigned char)a[0]) && isdigit((unsigned char)b[0])) {
        *x = atoi(a) - 1; *y = atoi(b) - 1;
    } else if (n == 1 && isalpha((unsigned char)a[0]) &&
               isdigit((unsigned char)a[1])) {
        *x = tolower((unsigned char)a[0]) - 'a';
        *y = atoi(a + 1) - 1;
    } else return -1;
    return (*x >= 0 && *x < BS && *y >= 0 && *y < BS) ? 0 : -1;
}

static void menu(void) {
    printf("\n=== Лобби (%s) ===\n"
           "1 — создать игру\n2 — список игр\n"
           "3 — присоединиться к игре\n4 — пригласить игрока по логину\n"
           "0 — выход\n> ", login);
    fflush(stdout);
}

static void handle_fire_input(void) {
    for (;;) {
        printf("> "); fflush(stdout);
        char line[128];
        if (!fgets(line, sizeof line, stdin)) { send_srv("%s quit", login); exit(0); }
        int x, y;
        if (parse_cell(line, &x, &y) == 0) {
            send_srv("%s fire %d %d", login, x, y);
            return;
        }
        printf("Формат: b 7 | 2 5\n");
    }
}

static void do_placement(void) {
    state = ST_PLACE;
    memset(own, ' ', sizeof own);
    memset(enemy, ' ', sizeof enemy);
    printf("\nРазместите флот: 1 линкор(4), 2 крейсера(3), 3 эсминца(2), 4 катера(1).\n"
           "h — вправо, v — вниз. Корабли не должны касаться друг друга.\n");
    for (int i = 0; i < FLEET_N; i++) {
        for (;;) {
            printf("Корабль %d/%d: размер %d (пример: b 3 h): ",
                   i + 1, FLEET_N, FLEET[i]);
            fflush(stdout);
            char line[128], c1[8], c2[8], c3[8];
            if (!fgets(line, sizeof line, stdin)) { send_srv("%s quit", login); exit(0); }
            if (sscanf(line, "%7s %7s %7s", c1, c2, c3) != 3) { puts("нужно 3 поля"); continue; }
            if (!isalpha((unsigned char)c1[0]) || c1[1] != '\0') { puts("столбец — одна буква a..j"); continue; }
            int x = tolower((unsigned char)c1[0]) - 'a';
            int y = atoi(c2) - 1;
            int dir = (tolower((unsigned char)c3[0]) == 'v');
            if (tolower((unsigned char)c3[0]) != 'h' && tolower((unsigned char)c3[0]) != 'v') {
                puts("ориентация: h или v"); continue;
            }
            if (x < 0 || x >= BS || y < 0 || y >= BS ||
                (dir ? y + FLEET[i] : x + FLEET[i]) > BS) {
                puts("корабль выходит за границу"); continue;
            }
            myvals[4*i] = FLEET[i]; myvals[4*i+1] = x;
            myvals[4*i+2] = y;      myvals[4*i+3] = dir;
            break;
        }
    }
    char cmd[512]; int pos = 0;
    pos += sprintf(cmd, "%s place", login);
    for (int i = 0; i < 4 * FLEET_N; i++)
        pos += sprintf(cmd + pos, " %d", myvals[i]);
    send_srv("%s", cmd);
    puts("Размещение отправлено на проверку...");
}

static void mark_own_ships(void) {
    for (int i = 0; i < FLEET_N; i++) {
        int sz = myvals[4*i], x = myvals[4*i+1], y = myvals[4*i+2], dir = myvals[4*i+3];
        for (int k = 0; k < sz; k++) {
            int cx = dir ? x : x + k, cy = dir ? y + k : y;
            own[cy][cx] = '#';
        }
    }
}

static void on_line(char *l) {
    char cmd[32]; int off = 0;
    if (sscanf(l, "%31s%n", cmd, &off) != 1) return;
    char *rest = l + off;

    if (!strcmp(cmd, "OK")) {
        printf("Подключено как %s\n", login);
        state = ST_LOBBY; menu();
    } else if (!strcmp(cmd, "ERROR")) {
        printf("Ошибка: %s\n", rest[0] ? rest : "?");
        if (state == ST_LOGIN) exit(1);
        if (state == ST_LOBBY) menu();
    } else if (!strcmp(cmd, "GAMES")) {

    } else if (!strcmp(cmd, "GAME")) {
        printf("  %s\n", rest);
        fflush(stdout);
    } else if (!strcmp(cmd, "WAIT")) {
        puts("Ожидание второго игрока...");
    } else if (!strcmp(cmd, "START")) {
        do_placement();
    } else if (!strcmp(cmd, "PLACE_OK")) {
        mark_own_ships();
        print_boards();
        puts("Ждём размещения противника...");
    } else if (!strcmp(cmd, "YOUR_TURN")) {
        state = ST_BATTLE;
        puts("\nВАШ ХОД! (например: b 7)");
        handle_fire_input();
    } else if (!strcmp(cmd, "WAIT_OPP")) {
        state = ST_BATTLE;
        puts("Ход противника, ждём...");
    } else if (!strcmp(cmd, "RESULT")) {
        char res[16]; int x, y;
        if (sscanf(rest, "%15s %d %d", res, &x, &y) == 3) {
            enemy[y][x] = !strcmp(res, "miss") ? '.' : 'X';
            printf("Ваш выстрел %c%d: %s\n", 'a'+x, y+1,
                   !strcmp(res, "miss") ? "промах" :
                   !strcmp(res, "sunk") ? "ПОТОПЛЕН!" : "попадание");
            print_boards();
        }
    } else if (!strcmp(cmd, "OPP_RESULT")) {
        char res[16]; int x, y;
        if (sscanf(rest, "%15s %d %d", res, &x, &y) == 3) {
            own[y][x] = !strcmp(res, "miss") ? '.' : 'X';
            printf("Противник: %c%d — %s\n", 'a'+x, y+1,
                   !strcmp(res, "miss") ? "промах" :
                   !strcmp(res, "sunk") ? "ваш корабль потоплен" : "попадание по вам");
            print_boards();
        }
    } else if (!strcmp(cmd, "WIN")) {
        puts("\n*** ПОБЕДА! Флот противника уничтожен ***");
        state = ST_LOBBY; menu();
    } else if (!strcmp(cmd, "LOSE")) {
        puts("\n*** ПОРАЖЕНИЕ. Ваш флот уничтожен ***");
        state = ST_LOBBY; menu();
    } else if (!strcmp(cmd, "INVITE")) {
        char from[32], game[32];
        if (sscanf(rest, "%31s %31s", from, game) == 2) {
            printf("\n*** Приглашение в игру '%s' от %s. Принять? (y/n): ", game, from);
            fflush(stdout);
            char line[64];
            if (fgets(line, sizeof line, stdin)) {
                char ch = line[strspn(line, " \t")];
                if (ch == 'y' || ch == 'Y') send_srv("%s accept %s", login, from);
                else send_srv("%s decline %s", login, from);
            }
        }
    } else if (!strcmp(cmd, "INVITE_SENT")) {
        printf("Приглашение отправлено: %s\n", rest);
    } else if (!strcmp(cmd, "DECLINED")) {
        printf("%s отклонил приглашение\n", rest);
    } else if (!strcmp(cmd, "OPP_LEFT")) {
        puts("Противник покинул игру");
    } else {
        printf("[сервер] %s\n", l);
    }
    fflush(stdout);
}

static void handle_stdin(void) {
    char line[256];
    if (!fgets(line, sizeof line, stdin)) { send_srv("%s quit", login); exit(0); }
    if (state == ST_LOBBY) {
        char *t = strtok(line, " \t\n");
        int ch = t ? atoi(t) : -1;
        if (ch == 1 || ch == 3 || ch == 4) {
            char name[64];
            printf(ch == 1 ? "Имя игры: " : ch == 3 ? "Имя игры: " : "Логин игрока: ");
            fflush(stdout);
            if (!fgets(name, sizeof name, stdin)) return;
            name[strcspn(name, "\n")] = 0;
            if (!name[0]) { menu(); return; }
            if (ch == 1) send_srv("%s create %s", login, name);
            else if (ch == 3) send_srv("%s join %s", login, name);
            else send_srv("%s invite %s", login, name);
        }
        else if (ch == 2) send_srv("%s list", login);
        else if (ch == 0) { send_srv("%s quit", login); puts("До встречи!"); exit(0); }
        else menu();
    } else if (state == ST_PLACE) {
        puts("Идёт размещение — ввод принимается в его диалоге.");
    } else if (state == ST_BATTLE) {
        puts("Сейчас не ваш ход — ждите.");
    }
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);
    printf("Логин: "); fflush(stdout);
    if (!fgets(login, sizeof login, stdin)) return 0;
    login[strcspn(login, "\n")] = 0;
    if (!login[0]) { puts("Пустой логин"); return 1; }

    snprintf(myfifo, sizeof myfifo, "/tmp/bs_client_%d.fifo", (int)getpid());
    unlink(myfifo);
    if (mkfifo(myfifo, 0600) < 0) { perror("mkfifo"); return 1; }
    fifofd = open(myfifo, O_RDONLY | O_NONBLOCK);
    if (fifofd < 0) { perror("open fifo"); return 1; }
    srvfd = open(SRV_FIFO, O_WRONLY | O_NONBLOCK);
    if (srvfd < 0) {
        perror("Не удалось подключиться (запустите ./server)");
        unlink(myfifo);
        return 1;
    }
    send_srv("hello %s %s", login, myfifo);

    char rbuf[2048]; size_t rlen = 0;
    for (;;) {
        struct pollfd pf[2] = { {0, POLLIN, 0}, {fifofd, POLLIN, 0} };
        int r = poll(pf, 2, -1);
        if (r < 0) { if (errno == EINTR) continue; perror("poll"); break; }
        if (pf[1].revents & POLLIN) {
            ssize_t n = read(fifofd, rbuf + rlen, sizeof rbuf - 1 - rlen);
            if (n > 0) {
                rlen += (size_t)n; rbuf[rlen] = 0;
                char *nl;
                while ((nl = strchr(rbuf, '\n')) != NULL) {
                    *nl = 0;
                    on_line(rbuf);
                    size_t used = (size_t)(nl - rbuf) + 1;
                    size_t rem = rlen - used;
                    memmove(rbuf, rbuf + used, rem);
                    rlen = rem; rbuf[rlen] = 0;
                }
            }
        }
        if (pf[0].revents & POLLIN) handle_stdin();
    }
    send_srv("%s quit", login);
    close(srvfd); close(fifofd);
    unlink(myfifo);
    return 0;
}
