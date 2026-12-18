#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <errno.h>
#include <unistd.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/stat.h>

#define SRV_FIFO    "/tmp/bs_server.fifo"
#define BS          10                    
#define FLEET_N     10                    
                                        
#define MAX_CLIENTS 16
#define MAX_GAMES   8
#define LGR         31                    

static const int FLEET[FLEET_N] = {4,3,3,2,2,2,1,1,1,1};

enum { G_WAIT, G_PLACE, G_PLAY, G_OVER };

typedef struct {
    char login[LGR + 1];
    char fifo[96];                   
    int  fd;                          
    char pend_from[LGR + 1];          
} client_t;

typedef struct {
    char name[LGR + 1];               
    int  state;
    int  nplayers;
    char players[2][LGR + 1];
    int  placed[2];
    int  turn;                        
    int  grid[2][BS * BS];            
    int  shsize[2][FLEET_N];          
    int  shhits[2][FLEET_N];          
    int  alive_cnt[2];                
} game_t;

static client_t clients[MAX_CLIENTS]; static int nclients;
static game_t   games[MAX_GAMES];

static client_t *find_client(const char *login) {
    for (int i = 0; i < nclients; i++)
        if (!strcmp(clients[i].login, login)) return &clients[i];
    return NULL;
}
static game_t *find_game(const char *name) {
    for (int i = 0; i < MAX_GAMES; i++)
        if (games[i].name[0] && !strcmp(games[i].name, name)) return &games[i];
    return NULL;
}
static game_t *game_of(const char *login) {
    for (int i = 0; i < MAX_GAMES; i++) {
        if (!games[i].name[0]) continue;
        for (int k = 0; k < games[i].nplayers; k++)
            if (!strcmp(games[i].players[k], login)) return &games[i];
    }
    return NULL;
}
static game_t *game_by_owner(const char *login) {
    for (int i = 0; i < MAX_GAMES; i++)
        if (games[i].name[0] && games[i].state == G_WAIT &&
            !strcmp(games[i].players[0], login)) return &games[i];
    return NULL;
}

static void send_path(const char *path, const char *text) {
    int fd = open(path, O_WRONLY | O_NONBLOCK);
    if (fd < 0) return;
    write(fd, text, strlen(text));
    close(fd);
}

static int send_to(client_t *c, const char *fmt, ...) {
    if (!c || c->fd < 0) return -1;
    char buf[1024];
    va_list ap; va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf) - 2, fmt, ap);
    va_end(ap);
    if (n < 0) return -1;
    buf[n] = '\n'; buf[n + 1] = '\0';
    return write(c->fd, buf, (size_t)n + 1) > 0 ? 0 : -1;
}

static int place_valid(int vals[], int grid[]) {
    for (int i = 0; i < BS * BS; i++) grid[i] = -1;
    for (int i = 0; i < FLEET_N; i++) {
        int sz = vals[4*i], x = vals[4*i+1], y = vals[4*i+2], dir = vals[4*i+3];
        if (sz != FLEET[i] || (dir != 0 && dir != 1)) return 0;
        for (int k = 0; k < sz; k++) {
            int cx = dir ? x : x + k, cy = dir ? y + k : y;
            if (cx < 0 || cx >= BS || cy < 0 || cy >= BS) return 0;
            int idx = cy * BS + cx;
            if (grid[idx] != -1) return 0;      
            grid[idx] = i;
        }
    }

    for (int y = 0; y < BS; y++)
        for (int x = 0; x < BS; x++) {
            int s = grid[y * BS + x];
            if (s == -1) continue;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || nx >= BS || ny < 0 || ny >= BS) continue;
                    int t = grid[ny * BS + nx];
                    if (t != -1 && t != s) return 0;
                }
        }
    return 1;
}

static void do_list(client_t *c) {
    int cnt = 0;
    for (int i = 0; i < MAX_GAMES; i++)
        if (games[i].name[0] && games[i].state == G_WAIT) cnt++;
    send_to(c, "GAMES %d", cnt);
    for (int i = 0; i < MAX_GAMES; i++) {
        game_t *g = &games[i];
        if (!g->name[0] || g->state != G_WAIT) continue;
        send_to(c, "GAME %s (создал: %s)", g->name, g->players[0]);
    }
}

static void join_game(client_t *c, game_t *g) {
    strcpy(g->players[1], c->login);
    g->nplayers = 2;
    g->state = G_PLACE;
    g->turn = 0;
    for (int k = 0; k < 2; k++) {
        client_t *p = find_client(g->players[k]);
        if (p) send_to(p, "START");
    }
    printf("[сервер] %s вошёл в игру '%s'\n", c->login, g->name);
}

static void do_create(client_t *c, const char *args) {
    char name[LGR + 1];
    if (sscanf(args, "%31s", name) != 1) { send_to(c, "ERROR укажите имя игры"); return; }
    if (game_of(c->login)) { send_to(c, "ERROR вы уже в игре"); return; }
    if (find_game(name)) { send_to(c, "ERROR имя игры занято"); return; }
    game_t *g = NULL;
    for (int i = 0; i < MAX_GAMES; i++)
        if (!games[i].name[0]) { g = &games[i]; break; }
    if (!g) { send_to(c, "ERROR нет свободных слотов для игр"); return; }
    memset(g, 0, sizeof *g);
    strcpy(g->name, name);
    strcpy(g->players[0], c->login);
    g->nplayers = 1;
    g->state = G_WAIT;
    g->alive_cnt[0] = g->alive_cnt[1] = FLEET_N;
    for (int i = 0; i < BS * BS; i++) { g->grid[0][i] = -1; g->grid[1][i] = -1; }
    send_to(c, "WAIT");
    printf("[сервер] %s создал игру '%s'\n", c->login, name);
}

static void do_join(client_t *c, const char *args) {
    char name[LGR + 1];
    if (sscanf(args, "%31s", name) != 1) { send_to(c, "ERROR укажите имя игры"); return; }
    game_t *g = find_game(name);
    if (!g) { send_to(c, "ERROR игра не найдена"); return; }
    if (g->state != G_WAIT) { send_to(c, "ERROR игра уже началась"); return; }
    if (!strcmp(g->players[0], c->login)) { send_to(c, "ERROR это ваша же игра"); return; }
    if (game_of(c->login)) { send_to(c, "ERROR вы уже в другой игре"); return; }
    join_game(c, g);
}

static void do_invite(client_t *c, const char *args) {
    char target[LGR + 1];
    if (sscanf(args, "%31s", target) != 1) { send_to(c, "ERROR укажите логин"); return; }
    game_t *g = game_of(c->login);
    if (!g || g->state != G_WAIT || strcmp(g->players[0], c->login)) {
        send_to(c, "ERROR сначала создайте игру (пункт 1)"); return;
    }
    client_t *t = find_client(target);
    if (!t) { send_to(c, "ERROR игрок не найден или не подключён"); return; }
    if (!strcmp(t->login, c->login)) { send_to(c, "ERROR нельзя пригласить себя"); return; }
    if (game_of(t->login)) { send_to(c, "ERROR игрок уже занят игрой"); return; }
    strcpy(t->pend_from, c->login);
    send_to(t, "INVITE %s %s", c->login, g->name);
    send_to(c, "INVITE_SENT %s", t->login);
}

static void do_accept(client_t *c) {
    if (!c->pend_from[0]) { send_to(c, "ERROR нет активных приглашений"); return; }
    game_t *g = game_by_owner(c->pend_from);
    c->pend_from[0] = '\0';
    if (!g) { send_to(c, "ERROR игра приглашающего уже недоступна"); return; }
    if (game_of(c->login)) { send_to(c, "ERROR вы уже в другой игре"); return; }
    join_game(c, g);
}

static void do_decline(client_t *c) {
    if (!c->pend_from[0]) { send_to(c, "ERROR нет активных приглашений"); return; }
    client_t *inv = find_client(c->pend_from);
    if (inv) send_to(inv, "DECLINED %s", c->login);
    c->pend_from[0] = '\0';
}

static void do_place(client_t *c, const char *args) {
    game_t *g = game_of(c->login);
    if (!g || g->state != G_PLACE) { send_to(c, "ERROR сейчас размещение не идёт"); return; }
    int idx = !strcmp(g->players[0], c->login) ? 0 : 1;
    if (g->placed[idx]) { send_to(c, "ERROR флот уже размещён"); return; }
    int vals[4 * FLEET_N], cnt = 0;
    const char *p = args;
    for (int i = 0; i < 4 * FLEET_N; i++) {
        int v, n = 0;
        if (sscanf(p, "%d%n", &v, &n) != 1) break;
        vals[i] = v; p += n; cnt++;
    }
    if (cnt != 4 * FLEET_N) {
        send_to(c, "ERROR нужно 10 групп: размер x y ориентация");
        send_to(c, "START");                 
        return;
    }
    int grid[BS * BS];
    if (!place_valid(vals, grid)) {
        send_to(c, "ERROR размещение отклонено: границы/перекрытие/касание");
        send_to(c, "START");
        return;
    }
    memcpy(g->grid[idx], grid, sizeof(int) * BS * BS);
    for (int i = 0; i < FLEET_N; i++) {
        g->shsize[idx][i] = vals[4*i];
        g->shhits[idx][i] = 0;
    }
    g->placed[idx] = 1;
    send_to(c, "PLACE_OK");
    if (g->placed[0] && g->placed[1]) {
        g->state = G_PLAY;
        g->turn = 0;
        for (int k = 0; k < 2; k++) {
            client_t *p2 = find_client(g->players[k]);
            if (p2) send_to(p2, k == 0 ? "YOUR_TURN" : "WAIT_OPP");
        }
    } else send_to(c, "WAIT");
    printf("[сервер] %s разместил флот в игре '%s'\n", c->login, g->name);
}

static void do_fire(client_t *c, const char *args) {
    game_t *g = game_of(c->login);
    if (!g || g->state != G_PLAY) { send_to(c, "ERROR вы не в бою"); return; }
    int idx = !strcmp(g->players[0], c->login) ? 0 : 1;
    if (idx != g->turn) { send_to(c, "ERROR не ваш ход"); return; }
    int x, y;
    if (sscanf(args, "%d %d", &x, &y) != 2) { send_to(c, "ERROR формат: fire x y"); return; }
    if (x < 0 || x >= BS || y < 0 || y >= BS) { send_to(c, "ERROR координаты вне поля"); return; }

    int opp = 1 - idx;
    int cell = y * BS + x;
    const char *res;
    int s = g->grid[opp][cell];
    if (s == -1) res = "miss";
    else {
        g->shhits[opp][s]++;
        res = (g->shhits[opp][s] == g->shsize[opp][s]) ? "sunk" : "hit";
        if (!strcmp(res, "sunk")) g->alive_cnt[opp]--;
    }
    send_to(c, "RESULT %s %d %d", res, x, y);
    client_t *o = find_client(g->players[opp]);
    if (o) send_to(o, "OPP_RESULT %s %d %d", res, x, y);
    printf("[сервер] '%s': %s -> %c%d (%s)\n", g->name, c->login, 'a'+x, y+1, res);

    if (g->alive_cnt[opp] == 0) {
        g->state = G_OVER;
        send_to(c, "WIN");
        if (o) send_to(o, "LOSE");
        return;
    }
    if (!strcmp(res, "miss")) g->turn = opp;   
    for (int k = 0; k < 2; k++) {
        client_t *p2 = find_client(g->players[k]);
        if (p2) send_to(p2, k == g->turn ? "YOUR_TURN" : "WAIT_OPP");
    }
}

static void remove_client(client_t *c) {
    game_t *g = game_of(c->login);
    if (g && g->state < G_OVER) {
        int idx = !strcmp(g->players[0], c->login) ? 0 : 1;
        g->state = G_OVER;
        client_t *o = find_client(g->players[1 - idx]);
        if (o) { send_to(o, "OPP_LEFT"); send_to(o, "WIN"); }
    }
    if (c->fd >= 0) close(c->fd);
    if (c->fifo[0]) unlink(c->fifo);
    printf("[сервер] отключился: %s\n", c->login);
    int i = (int)(c - clients);
    for (int j = i; j < nclients - 1; j++) clients[j] = clients[j + 1];
    nclients--;
}

static void gc_games(void) {
    for (int i = 0; i < MAX_GAMES; i++) {
        game_t *g = &games[i];
        if (!g->name[0] || g->state != G_OVER) continue;
        int busy = 0;
        for (int k = 0; k < g->nplayers; k++)
            if (find_client(g->players[k])) busy = 1;
        if (!busy) memset(g, 0, sizeof *g);
    }
}

static void handle_line(char *line) {
    if (!line[0]) return;
    char first[40]; int off = 0;
    if (sscanf(line, "%39s%n", first, &off) != 1) return;
    char *rest = line + off;

    if (!strcmp(first, "hello")) {          
        char l[LGR + 1], f[96];
        if (sscanf(rest, "%31s %95s", l, f) != 2) return;
        if (find_client(l)) { send_path(f, "ERROR логин занят"); return; }
        if (nclients >= MAX_CLIENTS) { send_path(f, "ERROR сервер переполнен"); return; }
        int fd = open(f, O_WRONLY | O_NONBLOCK);
        if (fd < 0) return;                
        client_t *c = &clients[nclients++];
        memset(c, 0, sizeof *c);
        strcpy(c->login, l); strcpy(c->fifo, f); c->fd = fd;
        send_to(c, "OK");
        printf("[сервер] подключился: %s\n", l);
        return;
    }
    client_t *c = find_client(first);
    if (!c) return;                         
    char cmd[32]; int off2 = 0;
    if (sscanf(rest, "%31s%n", cmd, &off2) != 1) return;
    char *args = rest + off2;

    if      (!strcmp(cmd, "list"))    do_list(c);
    else if (!strcmp(cmd, "create"))  do_create(c, args);
    else if (!strcmp(cmd, "join"))    do_join(c, args);
    else if (!strcmp(cmd, "invite"))  do_invite(c, args);
    else if (!strcmp(cmd, "accept"))  do_accept(c);
    else if (!strcmp(cmd, "decline")) do_decline(c);
    else if (!strcmp(cmd, "place"))   do_place(c, args);
    else if (!strcmp(cmd, "fire"))    do_fire(c, args);
    else if (!strcmp(cmd, "quit"))    remove_client(c);
    else send_to(c, "ERROR неизвестная команда");
}

int main(void) {
    signal(SIGPIPE, SIG_IGN);               
    unlink(SRV_FIFO);
    if (mkfifo(SRV_FIFO, 0600) < 0) { perror("mkfifo"); return 1; }
    int sfd = open(SRV_FIFO, O_RDWR);
    if (sfd < 0) { perror("open"); return 1; }
    FILE *sf = fdopen(sfd, "r");
    if (!sf) { perror("fdopen"); return 1; }
    printf("Сервер запущен. FIFO запросов: %s\n", SRV_FIFO);

    char line[2048];
    for (;;) {
        if (!fgets(line, sizeof line, sf)) break;
        line[strcspn(line, "\n")] = '\0';
        handle_line(line);
        gc_games();
    }
    unlink(SRV_FIFO);
    return 0;
}