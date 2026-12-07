#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <ctype.h>
#include <stdint.h>

#ifdef _WIN32
    #include <winsock2.h>
    #include <ws2tcpip.h>
    #include <windows.h>
    #include <direct.h>
    typedef SOCKET socket_t;
    #define INVALID_SOCK INVALID_SOCKET
    #define CLOSE_SOCK closesocket
    #define MKDIR(d) _mkdir(d)
#else
    #include <sys/socket.h>
    #include <sys/stat.h>
    #include <netinet/in.h>
    #include <arpa/inet.h>
    #include <unistd.h>
    #include <pthread.h>
    typedef int socket_t;
    #define INVALID_SOCK -1
    #define CLOSE_SOCK close
    #define MKDIR(d) mkdir(d, 0755)
#endif

#define BUFFER_SIZE 4096

static socket_t g_sock = INVALID_SOCK;
static volatile bool g_running = true;
static char g_my_color[16] = "white";
static char g_board[65] = "";
static char g_turn[16] = "white";
static int g_in_check = 0;
static char g_last_move[16] = "-";
static bool g_in_game = false;

static const char* color_vi(const char *c) {
    return (strcmp(c, "black") == 0) ? "Đen (chữ thường)" : "Trắng (CHỮ HOA)";
}

static void print_help(void) {
    printf("\n================ CÁC LỆNH NETCHESS CLI ================\n");
    printf("  register <tên> <mật_khẩu>   - Đăng ký tài khoản mới\n");
    printf("  login <tên> <mật_khẩu>      - Đăng nhập\n");
    printf("  list                        - Xem người chơi online & rỗi\n");
    printf("  challenge <tên>             - Thách đấu (+/- 10 bậc hạng)\n");
    printf("  accept <tên>                - Chấp nhận thách đấu\n");
    printf("  decline <tên>               - Từ chối thách đấu\n");
    printf("  move <từ> <đến> [q|r|b|n]   - Đi cờ (hoặc gõ thẳng: e2 e4)\n");
    printf("  board                       - Vẽ lại bàn cờ hiện tại\n");
    printf("  resign                      - Xin thua ván hiện tại (-3 điểm)\n");
    printf("  logout                      - Đăng xuất\n");
    printf("  help                        - Xem lại hướng dẫn\n");
    printf("  quit                        - Thoát chương trình\n");
    printf("=======================================================\n");
}

static void draw_board(void) {
    if (strlen(g_board) != 64) return;
    bool flip = (strcmp(g_my_color, "black") == 0);

    printf("\n");
    if (!flip) printf("    a b c d e f g h\n");
    else       printf("    h g f e d c b a\n");
    printf("  +-----------------+\n");

    for (int i = 0; i < 8; i++) {
        int r = flip ? i : (7 - i);
        printf("%d | ", r + 1);
        for (int j = 0; j < 8; j++) {
            int f = flip ? (7 - j) : j;
            printf("%c ", g_board[r * 8 + f]);
        }
        printf("| %d\n", r + 1);
    }

    printf("  +-----------------+\n");
    if (!flip) printf("    a b c d e f g h\n");
    else       printf("    h g f e d c b a\n");
    printf("Bạn: %s | Lượt: %s | Nước vừa đi: %s%s\n",
           color_vi(g_my_color),
           (strcmp(g_turn, "black") == 0) ? "Đen" : "Trắng",
           g_last_move,
           g_in_check ? " [ĐANG BỊ CHIẾU!]" : "");
}

static bool send_line(const char *line) {
    size_t len = strlen(line);
    size_t sent = 0;
    while (sent < len) {
        int n = send(g_sock, line + sent, (int)(len - sent), 0);
        if (n <= 0) return false;
        sent += (size_t)n;
    }
    return true;
}

static void handle_server_line(const char *line, FILE **log_fp, size_t *log_rem, char *log_path, size_t log_path_sz) {
    if (strncmp(line, "OK ", 3) == 0) {
        printf("\n[OK] %s\n", line + 3);
    } else if (strncmp(line, "ERR ", 4) == 0) {
        printf("\n[LỖI] %s\n", line + 4);
    } else if (strncmp(line, "LOGIN_OK ", 9) == 0) {
        char user[64] = {0};
        int score = 0, rank = 0;
        sscanf(line + 9, "%63s %d %d", user, &score, &rank);
        printf("\n[+] Đăng nhập thành công: %s (Điểm: %d, Hạng: #%d)\n", user, score, rank);
    } else if (strncmp(line, "IDLE_BEGIN ", 11) == 0) {
        int cnt = atoi(line + 11);
        printf("\n--- Người chơi online đang rỗi (%d) ---\n", cnt);
        if (cnt == 0) printf("  (Hiện chưa có người chơi rỗi nào khác)\n");
        return;
    } else if (strncmp(line, "IDLE_ITEM ", 10) == 0) {
        char u[64] = {0};
        int sc = 0, rk = 0, ok = 0;
        sscanf(line + 10, "%63s %d %d %d", u, &sc, &rk, &ok);
        printf("  %-16s | Điểm: %4d | Hạng: #%-3d | %s\n",
               u, sc, rk, ok ? "Có thể thách đấu (<=10)" : "Chênh lệch > 10 bậc");
        return;
    } else if (strcmp(line, "IDLE_END") == 0) {
        printf("----------------------------------------\n");
    } else if (strncmp(line, "CHALLENGE_FROM ", 15) == 0) {
        char from[64] = {0};
        int sc = 0, rk = 0;
        sscanf(line + 15, "%63s %d %d", from, &sc, &rk);
        printf("\n[!] Lời thách đấu từ '%s' (Điểm: %d, Hạng: #%d)\n", from, sc, rk);
        printf("    Gõ 'accept %s' để nhận hoặc 'decline %s' để từ chối\n", from, from);
    } else if (strncmp(line, "GAME_START ", 11) == 0) {
        int mid = 0, osc = 0, ork = 0;
        char opp[64] = {0};
        sscanf(line + 11, "%d %15s %63s %d %d", &mid, g_my_color, opp, &osc, &ork);
        g_in_game = true;
        printf("\n=== BẮT ĐẦU TRẬN #%d ===\n", mid);
        printf("Bạn cầm quân %s đấu với %s (Điểm: %d, Hạng: #%d)\n",
               color_vi(g_my_color), opp, osc, ork);
    } else if (strncmp(line, "BOARD ", 6) == 0) {
        sscanf(line + 6, "%64s %15s %d %15s", g_board, g_turn, &g_in_check, g_last_move);
        draw_board();
    } else if (strncmp(line, "GAME_OVER ", 10) == 0) {
        char winner[64] = {0}, reason[128] = {0};
        int delta = 0, nscore = 0, nrank = 0;
        const char *p = line + 10;
        int n = 0;
        if (sscanf(p, "%63s %d %d %d %n", winner, &delta, &nscore, &nrank, &n) >= 4) {
            snprintf(reason, sizeof(reason), "%s", p + n);
        }
        g_in_game = false;
        printf("\n=== KẾT THÚC VÁN ĐẤU ===\n");
        printf("Người thắng: %s | Lý do: %s\n", winner, reason);
        printf("Biến động điểm: %+d | Điểm mới: %d | Hạng mới: #%d\n", delta, nscore, nrank);
    } else if (strncmp(line, "LOG_BEGIN ", 10) == 0) {
        char fname[128] = {0};
        size_t sz = 0;
        if (sscanf(line + 10, "%127s %zu", fname, &sz) == 2 && sz > 0) {
            MKDIR("logs");
            snprintf(log_path, log_path_sz, "logs/%s", fname);
            *log_fp = fopen(log_path, "wb");
            *log_rem = sz;
        }
    } else {
        printf("\n[Server] %s\n", line);
    }
    printf("> ");
    fflush(stdout);
}

static void receiver_loop(void) {
    char buf[BUFFER_SIZE * 2];
    size_t len = 0;
    FILE *log_fp = NULL;
    size_t log_rem = 0;
    char log_path[256] = {0};

    while (g_running) {
        int space = (int)(sizeof(buf) - len - 1);
        if (space <= 0) { len = 0; continue; }

        int n = recv(g_sock, buf + len, space, 0);
        if (n <= 0) {
            if (g_running) {
                printf("\n[!] Đã mất kết nối với server.\n");
                g_running = false;
            }
            break;
        }
        len += (size_t)n;
        buf[len] = '\0';

        while (len > 0) {
            if (log_rem > 0) {
                size_t take = (len < log_rem) ? len : log_rem;
                if (log_fp) fwrite(buf, 1, take, log_fp);
                memmove(buf, buf + take, len - take);
                len -= take;
                buf[len] = '\0';
                log_rem -= take;
                if (log_rem == 0) {
                    if (log_fp) {
                        fclose(log_fp);
                        log_fp = NULL;
                        printf("\n[LOG] Đã lưu file log trận đấu tại %s\n> ", log_path);
                        fflush(stdout);
                    }
                }
                continue;
            }

            char *nl = strchr(buf, '\n');
            if (!nl) break;
            *nl = '\0';
            size_t line_len = (size_t)(nl - buf);
            if (line_len > 0 && buf[line_len - 1] == '\r') buf[line_len - 1] = '\0';

            if (buf[0] != '\0') {
                handle_server_line(buf, &log_fp, &log_rem, log_path, sizeof(log_path));
            }

            size_t consumed = line_len + 1;
            memmove(buf, buf + consumed, len - consumed);
            len -= consumed;
            buf[len] = '\0';
        }
    }
    if (log_fp) fclose(log_fp);
}

#ifdef _WIN32
static DWORD WINAPI win_recv_thread(LPVOID arg) {
    (void)arg;
    receiver_loop();
    return 0;
}
#else
static void* posix_recv_thread(void *arg) {
    (void)arg;
    receiver_loop();
    return NULL;
}
#endif

static void to_upper_word(char *s) {
    for (int i = 0; s[i]; i++) s[i] = (char)toupper((unsigned char)s[i]);
}

int main(int argc, char *argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    const char *host = (argc >= 2) ? argv[1] : "127.0.0.1";
    int port = (argc >= 3) ? atoi(argv[2]) : 8888;

#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        fprintf(stderr, "Khởi tạo Winsock thất bại\n");
        return 1;
    }
#endif

    g_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (g_sock == INVALID_SOCK) {
        perror("socket");
        return 1;
    }

    struct sockaddr_in saddr;
    memset(&saddr, 0, sizeof(saddr));
    saddr.sin_family = AF_INET;
    saddr.sin_port = htons((uint16_t)port);
    if (inet_pton(AF_INET, host, &saddr.sin_addr) <= 0) {
        fprintf(stderr, "Địa chỉ IP server không hợp lệ: %s\n", host);
        CLOSE_SOCK(g_sock);
        return 1;
    }

    printf("[*] Đang kết nối tới %s:%d...\n", host, port);
    if (connect(g_sock, (struct sockaddr *)&saddr, sizeof(saddr)) != 0) {
        perror("connect");
        CLOSE_SOCK(g_sock);
        return 1;
    }
    printf("[+] Kết nối thành công!\n");
    print_help();

#ifdef _WIN32
    HANDLE th = CreateThread(NULL, 0, win_recv_thread, NULL, 0, NULL);
    if (th) CloseHandle(th);
#else
    pthread_t tid;
    if (pthread_create(&tid, NULL, posix_recv_thread, NULL) == 0) {
        pthread_detach(tid);
    }
#endif

    char line[512];
    printf("> ");
    fflush(stdout);

    while (g_running && fgets(line, sizeof(line), stdin) != NULL) {
        size_t len = strlen(line);
        while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r')) {
            line[--len] = '\0';
        }
        if (len == 0) { printf("> "); fflush(stdout); continue; }

        char cmd[32] = {0}, a1[64] = {0}, a2[64] = {0}, a3[16] = {0};
        int n = sscanf(line, "%31s %63s %63s %15s", cmd, a1, a2, a3);
        if (n <= 0) { printf("> "); fflush(stdout); continue; }

        char cmd_up[32];
        snprintf(cmd_up, sizeof(cmd_up), "%s", cmd);
        to_upper_word(cmd_up);

        char out[512];
        if (strcmp(cmd_up, "QUIT") == 0 || strcmp(cmd_up, "EXIT") == 0) {
            break;
        } else if (strcmp(cmd_up, "HELP") == 0) {
            print_help();
            printf("> ");
            fflush(stdout);
            continue;
        } else if (strcmp(cmd_up, "BOARD") == 0) {
            draw_board();
            printf("> ");
            fflush(stdout);
            continue;
        } else if (g_in_game && n == 2 && strlen(cmd) == 2 && strlen(a1) == 2 &&
                   cmd[0] >= 'a' && cmd[0] <= 'h' && cmd[1] >= '1' && cmd[1] <= '8') {
            /* Gõ nhanh trong ván đấu: ví dụ "e2 e4" */
            snprintf(out, sizeof(out), "MOVE %s %s\n", cmd, a1);
        } else if (n == 1) {
            snprintf(out, sizeof(out), "%s\n", cmd_up);
        } else if (n == 2) {
            snprintf(out, sizeof(out), "%s %s\n", cmd_up, a1);
        } else if (n == 3) {
            snprintf(out, sizeof(out), "%s %s %s\n", cmd_up, a1, a2);
        } else {
            snprintf(out, sizeof(out), "%s %s %s %s\n", cmd_up, a1, a2, a3);
        }

        if (!send_line(out)) {
            printf("[!] Gửi lệnh thất bại.\n");
            break;
        }
    }

    g_running = false;
    CLOSE_SOCK(g_sock);
#ifdef _WIN32
    WSACleanup();
#endif
    return 0;
}
