#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netdb.h>
#include <unistd.h>
#include <pthread.h>

#define BUFFER_SIZE 4096

typedef struct {
    int kind; /* 0 = line, 1 = log saved, 2 = disconnected */
    char *text;
    char *extra;
} UiEvent;

typedef struct {
    char user[64];
    int score;
    int rank;
    int can_challenge;
} IdlePlayer;

static int g_sock = -1;
static volatile bool g_running = false;
static pthread_mutex_t g_sock_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_my_user[64] = "";
static int g_my_score = 100;
static int g_my_rank = 1;
static char g_my_color[16] = "white";
static char g_opp_name[64] = "";
static int g_opp_score = 100;
static int g_opp_rank = 1;

static char g_board[65] = "";
static char g_turn[16] = "white";
static int g_in_check = 0;
static char g_last_move[16] = "-";
static int g_selected_sq = -1;
static bool g_valid_moves[64] = {false};
static bool g_in_game = false;

static IdlePlayer g_idle_buf[64];
static int g_idle_count = 0;
static bool g_collecting_idle = false;

static char g_last_game_summary[512] = "";
static GtkWidget *g_game_over_dialog = NULL;
static GtkWidget *g_game_over_text = NULL;

/* GTK Widgets */
static GtkWidget *g_window = NULL;
static GtkWidget *g_stack = NULL;
static GtkWidget *g_entry_host = NULL;
static GtkWidget *g_entry_user = NULL;
static GtkWidget *g_entry_pass = NULL;
static GtkWidget *g_lbl_auth_status = NULL;

static GtkWidget *g_lbl_profile = NULL;
static GtkWidget *g_lbl_lobby_status = NULL;
static GtkWidget *g_listbox_players = NULL;

static GtkWidget *g_lbl_game_info = NULL;
static GtkWidget *g_lbl_game_status = NULL;
static GtkWidget *g_board_btns[64];

static const char* piece_glyph(char p) {
    switch (p) {
        case 'K': case 'k': return "♚";
        case 'Q': case 'q': return "♛";
        case 'R': case 'r': return "♜";
        case 'B': case 'b': return "♝";
        case 'N': case 'n': return "♞";
        case 'P': case 'p': return "♟";
        default:            return "";
    }
}

static void sq_to_str(int sq, char out[3]) {
    out[0] = (char)('a' + (sq % 8));
    out[1] = (char)('1' + (sq / 8));
    out[2] = '\0';
}

static int str_to_sq(const char *s) {
    if (!s || strlen(s) < 2) return -1;
    int f = s[0] - 'a';
    int r = s[1] - '1';
    if (f < 0 || f > 7 || r < 0 || r > 7) return -1;
    return r * 8 + f;
}

static bool send_line(const char *line) {
    pthread_mutex_lock(&g_sock_lock);
    int fd = g_sock;
    bool ok = false;
    if (fd >= 0) {
        size_t len = strlen(line), sent = 0;
        ok = true;
        while (sent < len) {
            ssize_t n = send(fd, line + sent, len - sent, 0);
            if (n <= 0) { ok = false; break; }
            sent += (size_t)n;
        }
    }
    pthread_mutex_unlock(&g_sock_lock);
    return ok;
}

static void disconnect_socket(void) {
    g_running = false;
    pthread_mutex_lock(&g_sock_lock);
    if (g_sock >= 0) {
        shutdown(g_sock, SHUT_RDWR);
        close(g_sock);
        g_sock = -1;
    }
    pthread_mutex_unlock(&g_sock_lock);
}

static void post_ui_event(int kind, const char *text, const char *extra);

static void* recv_thread_fn(void *arg) {
    (void)arg;
    char buf[BUFFER_SIZE * 2];
    size_t len = 0;
    FILE *log_fp = NULL;
    size_t log_rem = 0;
    char log_path[256] = "";
    char *log_accum = NULL;
    size_t log_accum_len = 0;

    while (g_running) {
        int fd;
        pthread_mutex_lock(&g_sock_lock);
        fd = g_sock;
        pthread_mutex_unlock(&g_sock_lock);
        if (fd < 0) break;

        int space = (int)(sizeof(buf) - len - 1);
        if (space <= 0) { len = 0; continue; }

        ssize_t n = recv(fd, buf + len, (size_t)space, 0);
        if (n <= 0) {
            if (g_running) post_ui_event(2, "Mất kết nối với server.", NULL);
            break;
        }
        len += (size_t)n;
        buf[len] = '\0';

        while (len > 0) {
            if (log_rem > 0) {
                size_t take = (len < log_rem) ? len : log_rem;
                if (log_fp) fwrite(buf, 1, take, log_fp);
                if (log_accum) {
                    memcpy(log_accum + log_accum_len, buf, take);
                    log_accum_len += take;
                    log_accum[log_accum_len] = '\0';
                }
                memmove(buf, buf + take, len - take);
                len -= take;
                buf[len] = '\0';
                log_rem -= take;
                if (log_rem == 0) {
                    if (log_fp) { fclose(log_fp); log_fp = NULL; }
                    post_ui_event(1, log_path, log_accum ? log_accum : "");
                    free(log_accum);
                    log_accum = NULL;
                    log_accum_len = 0;
                }
                continue;
            }

            char *nl = strchr(buf, '\n');
            if (!nl) break;
            *nl = '\0';
            size_t line_len = (size_t)(nl - buf);
            if (line_len > 0 && buf[line_len - 1] == '\r') buf[line_len - 1] = '\0';

            if (strncmp(buf, "LOG_BEGIN ", 10) == 0) {
                char fname[128] = "";
                size_t sz = 0;
                if (sscanf(buf + 10, "%127s %zu", fname, &sz) == 2 && sz > 0) {
                    mkdir("logs", 0755);
                    snprintf(log_path, sizeof(log_path), "logs/%s", fname);
                    log_fp = fopen(log_path, "wb");
                    log_accum = (char *)malloc(sz + 1);
                    log_accum_len = 0;
                    if (log_accum) log_accum[0] = '\0';
                    log_rem = sz;
                }
            } else if (buf[0] != '\0') {
                post_ui_event(0, buf, NULL);
            }

            size_t consumed = line_len + 1;
            memmove(buf, buf + consumed, len - consumed);
            len -= consumed;
            buf[len] = '\0';
        }
    }

    if (log_fp) fclose(log_fp);
    free(log_accum);
    return NULL;
}

static bool ensure_connected(char *err, size_t err_sz) {
    pthread_mutex_lock(&g_sock_lock);
    bool already = (g_sock >= 0 && g_running);
    pthread_mutex_unlock(&g_sock_lock);
    if (already) return true;

    const char *host_port = gtk_entry_get_text(GTK_ENTRY(g_entry_host));
    char host[128] = "127.0.0.1";
    char port[16] = "8888";
    if (host_port && host_port[0] != '\0') {
        const char *colon = strchr(host_port, ':');
        if (colon) {
            size_t hlen = (size_t)(colon - host_port);
            if (hlen > 0 && hlen < sizeof(host)) {
                memcpy(host, host_port, hlen);
                host[hlen] = '\0';
            }
            snprintf(port, sizeof(port), "%s", colon + 1);
        } else {
            snprintf(host, sizeof(host), "%s", host_port);
        }
    }

    struct addrinfo hints, *res = NULL;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
        snprintf(err, err_sz, "Không phân giải được địa chỉ %s:%s", host, port);
        return false;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0 || connect(fd, res->ai_addr, res->ai_addrlen) != 0) {
        if (fd >= 0) close(fd);
        freeaddrinfo(res);
        snprintf(err, err_sz, "Không kết nối được tới %s:%s", host, port);
        return false;
    }
    freeaddrinfo(res);

    pthread_mutex_lock(&g_sock_lock);
    g_sock = fd;
    g_running = true;
    pthread_mutex_unlock(&g_sock_lock);

    pthread_t tid;
    if (pthread_create(&tid, NULL, recv_thread_fn, NULL) == 0) {
        pthread_detach(tid);
    }
    return true;
}

static void render_board(void) {
    if (strlen(g_board) != 64) return;
    bool flip = (strcmp(g_my_color, "black") == 0);

    int last_from = -1, last_to = -1;
    if (strlen(g_last_move) == 5 && g_last_move[2] == '-') {
        last_from = str_to_sq(g_last_move);
        last_to = str_to_sq(g_last_move + 3);
    }

    char target_king = (strcmp(g_turn, "black") == 0) ? 'k' : 'K';

    for (int row = 0; row < 8; row++) {
        int r = flip ? row : (7 - row);
        for (int col = 0; col < 8; col++) {
            int f = flip ? (7 - col) : col;
            int sq = r * 8 + f;
            GtkWidget *btn = g_board_btns[row * 8 + col];

            char p = g_board[sq];
            bool is_hint = g_valid_moves[sq];
            gtk_button_set_label(GTK_BUTTON(btn), (p == '.' && is_hint) ? "•" : piece_glyph(p));
            g_object_set_data(G_OBJECT(btn), "sq", GINT_TO_POINTER(sq));

            GtkStyleContext *ctx = gtk_widget_get_style_context(btn);
            gtk_style_context_remove_class(ctx, "sq-light");
            gtk_style_context_remove_class(ctx, "sq-dark");
            gtk_style_context_remove_class(ctx, "sq-selected");
            gtk_style_context_remove_class(ctx, "sq-last");
            gtk_style_context_remove_class(ctx, "sq-check");
            gtk_style_context_remove_class(ctx, "sq-hint");
            gtk_style_context_remove_class(ctx, "sq-capture");
            gtk_style_context_remove_class(ctx, "piece-white");
            gtk_style_context_remove_class(ctx, "piece-black");
            gtk_style_context_remove_class(ctx, "hint-dot");

            gtk_style_context_add_class(ctx, ((r + f) % 2 == 1) ? "sq-light" : "sq-dark");
            if (sq == last_from || sq == last_to) gtk_style_context_add_class(ctx, "sq-last");
            if (sq == g_selected_sq) gtk_style_context_add_class(ctx, "sq-selected");
            if (is_hint) {
                if (p == '.') {
                    gtk_style_context_add_class(ctx, "sq-hint");
                    gtk_style_context_add_class(ctx, "hint-dot");
                } else {
                    gtk_style_context_add_class(ctx, "sq-capture");
                }
            }
            if (g_in_check && p == target_king) gtk_style_context_add_class(ctx, "sq-check");
            if (p >= 'A' && p <= 'Z') gtk_style_context_add_class(ctx, "piece-white");
            else if (p >= 'a' && p <= 'z') gtk_style_context_add_class(ctx, "piece-black");
        }
    }

    char info[256];
    snprintf(info, sizeof(info),
             "Bạn: %s  |  Đối thủ: %s (%d điểm, #%d)  |  Lượt: %s%s",
             (strcmp(g_my_color, "black") == 0) ? "Đen" : "Trắng",
             g_opp_name, g_opp_score, g_opp_rank,
             (strcmp(g_turn, "black") == 0) ? "Đen" : "Trắng",
             g_in_check ? "  [CHIẾU!]" : "");
    gtk_label_set_text(GTK_LABEL(g_lbl_game_info), info);
}

static void free_closure_str(gpointer data, GClosure *closure) {
    (void)closure;
    g_free(data);
}

static void on_challenge_btn_clicked(GtkButton *btn, gpointer data) {
    (void)btn;
    const char *target = (const char *)data;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "CHALLENGE %s\n", target);
    if (send_line(cmd)) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Đang gửi lời thách đấu tới %s...", target);
        gtk_label_set_text(GTK_LABEL(g_lbl_lobby_status), msg);
    }
}

static void render_idle_list(void) {
    GList *children = gtk_container_get_children(GTK_CONTAINER(g_listbox_players));
    for (GList *l = children; l != NULL; l = l->next) {
        gtk_widget_destroy(GTK_WIDGET(l->data));
    }
    g_list_free(children);

    if (g_idle_count == 0) {
        GtkWidget *lbl = gtk_label_new("Hiện chưa có người chơi rỗi nào khác online.");
        gtk_widget_set_margin_top(lbl, 12);
        gtk_widget_set_margin_bottom(lbl, 12);
        gtk_container_add(GTK_CONTAINER(g_listbox_players), lbl);
    } else {
        for (int i = 0; i < g_idle_count; i++) {
            IdlePlayer *p = &g_idle_buf[i];
            GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
            gtk_widget_set_margin_top(row, 6);
            gtk_widget_set_margin_bottom(row, 6);
            gtk_widget_set_margin_start(row, 8);
            gtk_widget_set_margin_end(row, 8);

            char txt[256];
            snprintf(txt, sizeof(txt), "%-16.32s  |  Điểm: %d  |  Hạng: #%d", p->user, p->score, p->rank);
            GtkWidget *lbl = gtk_label_new(txt);
            gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
            gtk_box_pack_start(GTK_BOX(row), lbl, TRUE, TRUE, 0);

            GtkWidget *btn = gtk_button_new_with_label(p->can_challenge ? "Thách đấu" : "Chênh > 10 bậc");
            gtk_widget_set_sensitive(btn, p->can_challenge != 0);
            if (p->can_challenge) {
                g_signal_connect_data(btn, "clicked", G_CALLBACK(on_challenge_btn_clicked),
                                      g_strdup(p->user), free_closure_str, 0);
            }
            gtk_box_pack_end(GTK_BOX(row), btn, FALSE, FALSE, 0);
            gtk_container_add(GTK_CONTAINER(g_listbox_players), row);
        }
    }
    gtk_widget_show_all(g_listbox_players);
}

static void update_profile_label(void) {
    char buf[160];
    snprintf(buf, sizeof(buf), "Tài khoản: %s   |   Điểm: %d   |   Hạng: #%d",
             g_my_user, g_my_score, g_my_rank);
    gtk_label_set_text(GTK_LABEL(g_lbl_profile), buf);
}

static void show_game_over_popup(const char *log_path, const char *log_content) {
    if (g_game_over_dialog) gtk_widget_destroy(g_game_over_dialog);

    g_game_over_dialog = gtk_dialog_new_with_buttons(
        "Kết thúc ván đấu", GTK_WINDOW(g_window), GTK_DIALOG_MODAL,
        "Về sảnh chờ", GTK_RESPONSE_OK, NULL);
    gtk_window_set_default_size(GTK_WINDOW(g_game_over_dialog), 520, 400);

    GtkWidget *area = gtk_dialog_get_content_area(GTK_DIALOG(g_game_over_dialog));
    gtk_container_set_border_width(GTK_CONTAINER(area), 12);
    gtk_box_set_spacing(GTK_BOX(area), 8);

    GtkWidget *lbl = gtk_label_new(g_last_game_summary);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0.0f);
    gtk_box_pack_start(GTK_BOX(area), lbl, FALSE, FALSE, 0);

    char saved_msg[300];
    snprintf(saved_msg, sizeof(saved_msg), "Báo cáo trận đấu (đã lưu tại %s):", log_path);
    GtkWidget *lbl2 = gtk_label_new(saved_msg);
    gtk_label_set_xalign(GTK_LABEL(lbl2), 0.0f);
    gtk_box_pack_start(GTK_BOX(area), lbl2, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    g_game_over_text = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(g_game_over_text), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(g_game_over_text), TRUE);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_game_over_text)), log_content, -1);
    gtk_container_add(GTK_CONTAINER(scroll), g_game_over_text);
    gtk_box_pack_start(GTK_BOX(area), scroll, TRUE, TRUE, 0);

    gtk_widget_show_all(g_game_over_dialog);
    gtk_dialog_run(GTK_DIALOG(g_game_over_dialog));
    gtk_widget_destroy(g_game_over_dialog);
    g_game_over_dialog = NULL;
    g_game_over_text = NULL;

    update_profile_label();
    gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "lobby");
    send_line("LIST\n");
}

static void handle_ui_line(const char *line) {
    const char *cur = gtk_stack_get_visible_child_name(GTK_STACK(g_stack));

    if (strncmp(line, "OK ", 3) == 0) {
        const char *msg = line + 3;
        if (strcmp(cur, "auth") == 0) gtk_label_set_text(GTK_LABEL(g_lbl_auth_status), msg);
        else if (strcmp(cur, "lobby") == 0) gtk_label_set_text(GTK_LABEL(g_lbl_lobby_status), msg);
        else gtk_label_set_text(GTK_LABEL(g_lbl_game_status), msg);
        if (strcmp(msg, "Đã đăng xuất") == 0) {
            gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "auth");
        }
    } else if (strncmp(line, "ERR ", 4) == 0) {
        const char *msg = line + 4;
        if (strcmp(cur, "auth") == 0) gtk_label_set_text(GTK_LABEL(g_lbl_auth_status), msg);
        else if (strcmp(cur, "lobby") == 0) gtk_label_set_text(GTK_LABEL(g_lbl_lobby_status), msg);
        else {
            gtk_label_set_text(GTK_LABEL(g_lbl_game_status), msg);
            g_selected_sq = -1;
            memset(g_valid_moves, 0, sizeof(g_valid_moves));
            render_board();
        }
    } else if (strncmp(line, "LOGIN_OK ", 9) == 0) {
        sscanf(line + 9, "%63s %d %d", g_my_user, &g_my_score, &g_my_rank);
        update_profile_label();
        gtk_label_set_text(GTK_LABEL(g_lbl_lobby_status), "Chọn một người chơi cùng hạng (±10 bậc) để thách đấu.");
        gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "lobby");
    } else if (strncmp(line, "IDLE_BEGIN ", 11) == 0) {
        g_idle_count = 0;
        g_collecting_idle = true;
    } else if (strncmp(line, "IDLE_ITEM ", 10) == 0 && g_collecting_idle) {
        if (g_idle_count < 64) {
            IdlePlayer *p = &g_idle_buf[g_idle_count];
            if (sscanf(line + 10, "%63s %d %d %d", p->user, &p->score, &p->rank, &p->can_challenge) == 4) {
                g_idle_count++;
            }
        }
    } else if (strcmp(line, "IDLE_END") == 0 && g_collecting_idle) {
        g_collecting_idle = false;
        render_idle_list();
    } else if (strncmp(line, "CHALLENGE_FROM ", 15) == 0) {
        char from[64] = "";
        int sc = 0, rk = 0;
        sscanf(line + 15, "%63s %d %d", from, &sc, &rk);
        GtkWidget *dlg = gtk_message_dialog_new(
            GTK_WINDOW(g_window), GTK_DIALOG_MODAL, GTK_MESSAGE_QUESTION, GTK_BUTTONS_YES_NO,
            "Người chơi '%s' (Điểm: %d, Hạng: #%d) muốn thách đấu bạn.\nBạn có chấp nhận không?",
            from, sc, rk);
        int resp = gtk_dialog_run(GTK_DIALOG(dlg));
        gtk_widget_destroy(dlg);
        char reply[128];
        snprintf(reply, sizeof(reply), "%s %s\n", (resp == GTK_RESPONSE_YES) ? "ACCEPT" : "DECLINE", from);
        send_line(reply);
    } else if (strncmp(line, "GAME_START ", 11) == 0) {
        int mid = 0;
        sscanf(line + 11, "%d %15s %63s %d %d", &mid, g_my_color, g_opp_name, &g_opp_score, &g_opp_rank);
        g_in_game = true;
        g_selected_sq = -1;
        memset(g_valid_moves, 0, sizeof(g_valid_moves));
        gtk_label_set_text(GTK_LABEL(g_lbl_game_status), "Click vào quân cờ rồi click vào ô muốn đi.");
        gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "game");
    } else if (strncmp(line, "VALID_MOVES ", 12) == 0) {
        memset(g_valid_moves, 0, sizeof(g_valid_moves));
        char copy[512];
        snprintf(copy, sizeof(copy), "%s", line + 12);
        char *saveptr = NULL;
        char *tok = strtok_r(copy, " ", &saveptr);
        if (tok && str_to_sq(tok) == g_selected_sq) {
            while ((tok = strtok_r(NULL, " ", &saveptr)) != NULL) {
                int d = str_to_sq(tok);
                if (d >= 0 && d < 64) g_valid_moves[d] = true;
            }
            render_board();
        }
    } else if (strncmp(line, "BOARD ", 6) == 0) {
        sscanf(line + 6, "%64s %15s %d %15s", g_board, g_turn, &g_in_check, g_last_move);
        g_selected_sq = -1;
        memset(g_valid_moves, 0, sizeof(g_valid_moves));
        render_board();
    } else if (strncmp(line, "GAME_OVER ", 10) == 0) {
        char winner[64] = "", reason[128] = "";
        int delta = 0, nscore = 0, nrank = 0, off = 0;
        const char *p = line + 10;
        if (sscanf(p, "%63s %d %d %d %n", winner, &delta, &nscore, &nrank, &off) >= 4) {
            snprintf(reason, sizeof(reason), "%s", p + off);
        }
        g_my_score = nscore;
        g_my_rank = nrank;
        g_in_game = false;
        snprintf(g_last_game_summary, sizeof(g_last_game_summary),
                 "Người thắng: %s\nLý do: %s\nBiến động điểm: %+d  |  Điểm mới: %d  |  Hạng mới: #%d",
                 winner, reason, delta, nscore, nrank);
        gtk_label_set_text(GTK_LABEL(g_lbl_game_status), "Trận đấu đã kết thúc, đang nhận báo cáo log...");
    }
}

static gboolean on_ui_event_idle(gpointer data) {
    UiEvent *ev = (UiEvent *)data;
    if (ev->kind == 0 && ev->text) {
        handle_ui_line(ev->text);
    } else if (ev->kind == 1 && ev->text) {
        show_game_over_popup(ev->text, ev->extra ? ev->extra : "");
    } else if (ev->kind == 2 && ev->text) {
        g_in_game = false;
        disconnect_socket();
        gtk_label_set_text(GTK_LABEL(g_lbl_auth_status), ev->text);
        gtk_stack_set_visible_child_name(GTK_STACK(g_stack), "auth");
    }
    free(ev->text);
    free(ev->extra);
    free(ev);
    return G_SOURCE_REMOVE;
}

static void post_ui_event(int kind, const char *text, const char *extra) {
    UiEvent *ev = (UiEvent *)calloc(1, sizeof(UiEvent));
    if (!ev) return;
    ev->kind = kind;
    if (text) ev->text = strdup(text);
    if (extra) ev->extra = strdup(extra);
    g_idle_add(on_ui_event_idle, ev);
}

static void send_auth_cmd(const char *cmd_name) {
    const char *u = gtk_entry_get_text(GTK_ENTRY(g_entry_user));
    const char *p = gtk_entry_get_text(GTK_ENTRY(g_entry_pass));
    if (!u || !u[0] || !p || !p[0]) {
        gtk_label_set_text(GTK_LABEL(g_lbl_auth_status), "Vui lòng nhập đầy đủ tên đăng nhập và mật khẩu.");
        return;
    }
    char err[128] = "";
    if (!ensure_connected(err, sizeof(err))) {
        gtk_label_set_text(GTK_LABEL(g_lbl_auth_status), err);
        return;
    }
    char line[256];
    snprintf(line, sizeof(line), "%s %s %s\n", cmd_name, u, p);
    send_line(line);
}

static void on_login_clicked(GtkButton *b, gpointer d) { (void)b; (void)d; send_auth_cmd("LOGIN"); }
static void on_register_clicked(GtkButton *b, gpointer d) { (void)b; (void)d; send_auth_cmd("REGISTER"); }
static void on_refresh_clicked(GtkButton *b, gpointer d) { (void)b; (void)d; send_line("LIST\n"); }
static void on_logout_clicked(GtkButton *b, gpointer d) { (void)b; (void)d; send_line("LOGOUT\n"); }

static void on_resign_clicked(GtkButton *b, gpointer d) {
    (void)b; (void)d;
    GtkWidget *dlg = gtk_message_dialog_new(
        GTK_WINDOW(g_window), GTK_DIALOG_MODAL, GTK_MESSAGE_WARNING, GTK_BUTTONS_YES_NO,
        "Bạn chắc chắn muốn xin thua ván hiện tại (-3 điểm)?");
    int resp = gtk_dialog_run(GTK_DIALOG(dlg));
    gtk_widget_destroy(dlg);
    if (resp == GTK_RESPONSE_YES) send_line("RESIGN\n");
}

static void on_board_square_clicked(GtkButton *btn, gpointer d) {
    (void)d;
    if (!g_in_game || strcmp(g_turn, g_my_color) != 0) return;

    int sq = GPOINTER_TO_INT(g_object_get_data(G_OBJECT(btn), "sq"));
    if (sq < 0 || sq >= 64) return;

    char p = g_board[sq];
    bool is_mine = (strcmp(g_my_color, "white") == 0) ? (p >= 'A' && p <= 'Z') : (p >= 'a' && p <= 'z');

    if (g_selected_sq == -1 || is_mine) {
        if (sq == g_selected_sq) {
            g_selected_sq = -1;
            memset(g_valid_moves, 0, sizeof(g_valid_moves));
        } else if (is_mine) {
            g_selected_sq = sq;
            memset(g_valid_moves, 0, sizeof(g_valid_moves));
            char sq_s[3], qcmd[32];
            sq_to_str(sq, sq_s);
            snprintf(qcmd, sizeof(qcmd), "VALID %s\n", sq_s);
            send_line(qcmd);
        }
        render_board();
        return;
    }

    char from_s[3], to_s[3], cmd[64];
    sq_to_str(g_selected_sq, from_s);
    sq_to_str(sq, to_s);
    snprintf(cmd, sizeof(cmd), "MOVE %s %s\n", from_s, to_s);
    g_selected_sq = -1;
    memset(g_valid_moves, 0, sizeof(g_valid_moves));
    send_line(cmd);
}

static void on_window_destroy(GtkWidget *w, gpointer d) {
    (void)w; (void)d;
    disconnect_socket();
    gtk_main_quit();
}

static void load_board_css(void) {
    const char *css_str =
        ".board-btn { background-image: none; border-radius: 0; border: none; padding: 0; font-family: 'DejaVu Sans', 'Noto Sans Symbols', sans-serif; font-size: 34px; min-width: 60px; min-height: 60px; }"
        ".sq-light { background-color: #f0d9b5; }"
        ".sq-dark  { background-color: #b58863; }"
        ".sq-last  { background-color: #cdd26a; }"
        ".sq-selected { background-color: #829769; }"
        ".sq-hint { background-color: #a9c878; }"
        ".sq-capture { background-color: #d97c68; }"
        ".sq-check { background-color: #e05a47; }"
        ".hint-dot { color: rgba(38, 36, 33, 0.45); font-size: 24px; }"
        ".piece-white { color: #ffffff; text-shadow: -1px -1px 0 #262421, 1px -1px 0 #262421, -1px 1px 0 #262421, 1px 1px 0 #262421; }"
        ".piece-black { color: #1f1d1a; }";
    GtkCssProvider *prov = gtk_css_provider_new();
    gtk_css_provider_load_from_data(prov, css_str, -1, NULL);
    gtk_style_context_add_provider_for_screen(
        gdk_screen_get_default(), GTK_STYLE_PROVIDER(prov), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(prov);
}

static GtkWidget* build_auth_page(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(box), 32);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);

    GtkWidget *title = gtk_label_new(NULL);
    gtk_label_set_markup(GTK_LABEL(title), "<span size='xx-large' weight='bold'>♞ NetChess</span>");
    gtk_box_pack_start(GTK_BOX(box), title, FALSE, FALSE, 8);

    g_entry_host = gtk_entry_new();
    gtk_entry_set_text(GTK_ENTRY(g_entry_host), "127.0.0.1:8888");
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_entry_host), "IP:Port (ví dụ 127.0.0.1:8888)");

    g_entry_user = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_entry_user), "Tên đăng nhập");

    g_entry_pass = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(g_entry_pass), "Mật khẩu");
    gtk_entry_set_visibility(GTK_ENTRY(g_entry_pass), FALSE);
    g_signal_connect(g_entry_pass, "activate", G_CALLBACK(on_login_clicked), NULL);

    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Máy chủ (IP:Port):"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_entry_host, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Tên đăng nhập:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_entry_user, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), gtk_label_new("Mật khẩu:"), FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), g_entry_pass, FALSE, FALSE, 0);

    GtkWidget *btns = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    GtkWidget *btn_login = gtk_button_new_with_label("Đăng nhập");
    GtkWidget *btn_reg = gtk_button_new_with_label("Đăng ký");
    g_signal_connect(btn_login, "clicked", G_CALLBACK(on_login_clicked), NULL);
    g_signal_connect(btn_reg, "clicked", G_CALLBACK(on_register_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(btns), btn_login, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(btns), btn_reg, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(box), btns, FALSE, FALSE, 8);

    g_lbl_auth_status = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(box), g_lbl_auth_status, FALSE, FALSE, 4);
    return box;
}

static GtkWidget* build_lobby_page(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 10);
    gtk_container_set_border_width(GTK_CONTAINER(box), 16);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_lbl_profile = gtk_label_new("Tài khoản");
    GtkWidget *btn_ref = gtk_button_new_with_label("Làm mới");
    GtkWidget *btn_out = gtk_button_new_with_label("Đăng xuất");
    g_signal_connect(btn_ref, "clicked", G_CALLBACK(on_refresh_clicked), NULL);
    g_signal_connect(btn_out, "clicked", G_CALLBACK(on_logout_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(top), g_lbl_profile, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), btn_ref, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(top), btn_out, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), top, FALSE, FALSE, 0);

    GtkWidget *hdr = gtk_label_new("Người chơi đang online & rỗi:");
    gtk_label_set_xalign(GTK_LABEL(hdr), 0.0f);
    gtk_box_pack_start(GTK_BOX(box), hdr, FALSE, FALSE, 4);

    GtkWidget *scroll = gtk_scrolled_window_new(NULL, NULL);
    g_listbox_players = gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(g_listbox_players), GTK_SELECTION_NONE);
    gtk_container_add(GTK_CONTAINER(scroll), g_listbox_players);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    g_lbl_lobby_status = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(box), g_lbl_lobby_status, FALSE, FALSE, 0);
    return box;
}

static GtkWidget* build_game_page(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_container_set_border_width(GTK_CONTAINER(box), 12);

    GtkWidget *top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    g_lbl_game_info = gtk_label_new("Đang vào trận...");
    GtkWidget *btn_resign = gtk_button_new_with_label("Xin thua");
    g_signal_connect(btn_resign, "clicked", G_CALLBACK(on_resign_clicked), NULL);
    gtk_box_pack_start(GTK_BOX(top), g_lbl_game_info, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(top), btn_resign, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(box), top, FALSE, FALSE, 0);

    GtkWidget *grid = gtk_grid_new();
    gtk_widget_set_halign(grid, GTK_ALIGN_CENTER);
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            GtkWidget *btn = gtk_button_new_with_label("");
            gtk_style_context_add_class(gtk_widget_get_style_context(btn), "board-btn");
            g_signal_connect(btn, "clicked", G_CALLBACK(on_board_square_clicked), NULL);
            gtk_grid_attach(GTK_GRID(grid), btn, c, r, 1, 1);
            g_board_btns[r * 8 + c] = btn;
        }
    }
    gtk_box_pack_start(GTK_BOX(box), grid, TRUE, FALSE, 4);

    g_lbl_game_status = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(box), g_lbl_game_status, FALSE, FALSE, 0);
    return box;
}

int main(int argc, char *argv[]) {
    gtk_init(&argc, &argv);
    load_board_css();

    g_window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(g_window), "NetChess");
    gtk_window_set_default_size(GTK_WINDOW(g_window), 540, 580);
    g_signal_connect(g_window, "destroy", G_CALLBACK(on_window_destroy), NULL);

    g_stack = gtk_stack_new();
    gtk_stack_add_named(GTK_STACK(g_stack), build_auth_page(), "auth");
    gtk_stack_add_named(GTK_STACK(g_stack), build_lobby_page(), "lobby");
    gtk_stack_add_named(GTK_STACK(g_stack), build_game_page(), "game");

    if (argc >= 3) {
        char hp[160];
        snprintf(hp, sizeof(hp), "%s:%s", argv[1], argv[2]);
        gtk_entry_set_text(GTK_ENTRY(g_entry_host), hp);
    }

    gtk_container_add(GTK_CONTAINER(g_window), g_stack);
    gtk_widget_show_all(g_window);
    gtk_main();
    return 0;
}
