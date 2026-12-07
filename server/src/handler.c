#include "handler.h"
#include "account.h"
#include "chess_engine.h"
#include "game_room.h"
#include "file_transfer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

static char piece_to_char(int8_t p) {
    switch (p) {
        case W_PAWN:   return 'P';
        case W_KNIGHT: return 'N';
        case W_BISHOP: return 'B';
        case W_ROOK:   return 'R';
        case W_QUEEN:  return 'Q';
        case W_KING:   return 'K';
        case B_PAWN:   return 'p';
        case B_KNIGHT: return 'n';
        case B_BISHOP: return 'b';
        case B_ROOK:   return 'r';
        case B_QUEEN:  return 'q';
        case B_KING:   return 'k';
        default:       return '.';
    }
}

static int8_t char_to_promo(char c) {
    switch (tolower((unsigned char)c)) {
        case 'q': return W_QUEEN;
        case 'r': return W_ROOK;
        case 'b': return W_BISHOP;
        case 'n': return W_KNIGHT;
        default:  return 0;
    }
}

static void send_idle_list(ClientSession *sess) {
    if (!sess || !sess->active || !sess->logged_in) return;

    Account *my_acc = account_find(sess->username);
    int my_rank = my_acc ? my_acc->rank : 1;

    ClientSession *idle_peers[MAX_CLIENTS];
    int count = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        ClientSession *other = net_get_session(i);
        if (!other || !other->active || !other->logged_in) continue;
        if (other == sess || other->state != USER_STATE_IDLE) continue;
        idle_peers[count++] = other;
    }

    net_send_line(sess, "IDLE_BEGIN %d", count);
    for (int i = 0; i < count; i++) {
        Account *acc = account_find(idle_peers[i]->username);
        int score = acc ? acc->score : 100;
        int rank = acc ? acc->rank : 1;
        int can_challenge = (abs(my_rank - rank) <= RANK_DIFF_LIMIT) ? 1 : 0;
        net_send_line(sess, "IDLE_ITEM %s %d %d %d",
                      idle_peers[i]->username, score, rank, can_challenge);
    }
    net_send_line(sess, "IDLE_END");
}

static void broadcast_idle_list(void) {
    for (int i = 0; i < MAX_CLIENTS; i++) {
        ClientSession *s = net_get_session(i);
        if (s && s->active && s->logged_in && s->state == USER_STATE_IDLE) {
            send_idle_list(s);
        }
    }
}

static void send_board_state(const GameRoom *room, const char *last_move) {
    char board_str[65];
    for (int i = 0; i < 64; i++) {
        board_str[i] = piece_to_char(room->board.squares[i]);
    }
    board_str[64] = '\0';

    bool is_check = false;
    char reason[64] = "";
    chess_evaluate_status(&room->board, &is_check, reason, sizeof(reason));

    const char *turn_str = (room->board.turn == COLOR_WHITE) ? "white" : "black";
    const char *mv = (last_move && last_move[0]) ? last_move : "-";

    ClientSession *w_sess = net_find_session_by_fd((socket_t)room->white_fd);
    ClientSession *b_sess = net_find_session_by_fd((socket_t)room->black_fd);
    if (w_sess) net_send_line(w_sess, "BOARD %s %s %d %s", board_str, turn_str, is_check ? 1 : 0, mv);
    if (b_sess) net_send_line(b_sess, "BOARD %s %s %d %s", board_str, turn_str, is_check ? 1 : 0, mv);
}

static void send_log_to_player(ClientSession *sess, const char *filename, const char *log_buf, size_t log_len) {
    if (!sess || !sess->active) return;
    if (net_send_line(sess, "LOG_BEGIN %s %zu", filename, log_len)) {
        net_send_raw_bytes(sess, log_buf, log_len);
    }
}

static void finish_game(GameRoom *room, GameResult result, const char *reason) {
    if (!room || !room->active) return;

    room->result = result;
    room->end_time = time(NULL);
    snprintf(room->result_reason, sizeof(room->result_reason), "%s", reason ? reason : "Kết thúc trận đấu");

    int w_delta = SCORE_DRAW, b_delta = SCORE_DRAW;
    const char *winner = "HÒA";
    if (result == GAME_RESULT_WHITE_WIN) {
        w_delta = SCORE_WIN; b_delta = SCORE_LOSS;
        winner = room->white_user;
        account_update_score(room->white_user, SCORE_WIN, 1);
        account_update_score(room->black_user, SCORE_LOSS, 2);
    } else if (result == GAME_RESULT_BLACK_WIN) {
        w_delta = SCORE_LOSS; b_delta = SCORE_WIN;
        winner = room->black_user;
        account_update_score(room->white_user, SCORE_LOSS, 2);
        account_update_score(room->black_user, SCORE_WIN, 1);
    } else {
        account_update_score(room->white_user, SCORE_DRAW, 0);
        account_update_score(room->black_user, SCORE_DRAW, 0);
    }

    char log_buf[BUFFER_SIZE * 2];
    log_generate_match_report(room, log_buf, sizeof(log_buf));
    char log_file[64];
    snprintf(log_file, sizeof(log_file), "match_%d.log", room->room_id);
    log_save_to_disk(log_file, log_buf);
    size_t log_len = strlen(log_buf);

    ClientSession *w_sess = net_find_session_by_fd((socket_t)room->white_fd);
    ClientSession *b_sess = net_find_session_by_fd((socket_t)room->black_fd);
    Account *w_acc = account_find(room->white_user);
    Account *b_acc = account_find(room->black_user);

    if (w_sess && w_sess->active) {
        net_send_line(w_sess, "GAME_OVER %s %d %d %d %s",
                      winner, w_delta, w_acc ? w_acc->score : 0, w_acc ? w_acc->rank : 0, room->result_reason);
        send_log_to_player(w_sess, log_file, log_buf, log_len);
        w_sess->state = USER_STATE_IDLE;
        w_sess->room_id = 0;
    }
    if (b_sess && b_sess->active) {
        net_send_line(b_sess, "GAME_OVER %s %d %d %d %s",
                      winner, b_delta, b_acc ? b_acc->score : 0, b_acc ? b_acc->rank : 0, room->result_reason);
        send_log_to_player(b_sess, log_file, log_buf, log_len);
        b_sess->state = USER_STATE_IDLE;
        b_sess->room_id = 0;
    }

    room_close(room);
    broadcast_idle_list();
}

static void release_pending_challenge(ClientSession *sess, const char *notice) {
    if (!sess || sess->state != USER_STATE_CHALLENGING) return;

    const char *peer_name = sess->challenge_from[0] ? sess->challenge_from : sess->challenge_target;
    if (peer_name[0] != '\0') {
        ClientSession *peer = net_find_session_by_username(peer_name);
        if (peer && peer->active && peer->state == USER_STATE_CHALLENGING) {
            peer->state = USER_STATE_IDLE;
            peer->challenge_from[0] = '\0';
            peer->challenge_target[0] = '\0';
            net_send_line(peer, "ERR %s", notice ? notice : "Lời thách đấu đã bị hủy");
        }
    }
    sess->challenge_from[0] = '\0';
    sess->challenge_target[0] = '\0';
}

static void handle_register(ClientSession *sess, const char *line) {
    char user[MAX_USERNAME_LEN] = {0}, pass[MAX_PASSWORD_LEN] = {0}, err[128] = {0};
    if (sscanf(line, "REGISTER %31s %63s", user, pass) != 2) {
        net_send_line(sess, "ERR Cú pháp: REGISTER <tên> <mật_khẩu>");
        return;
    }
    if (account_register(user, pass, err, sizeof(err))) {
        net_send_line(sess, "OK Đăng ký thành công");
    } else {
        net_send_line(sess, "ERR %s", err);
    }
}

static void handle_login(ClientSession *sess, const char *line) {
    if (sess->logged_in) {
        net_send_line(sess, "ERR Bạn đã đăng nhập rồi");
        return;
    }
    char user[MAX_USERNAME_LEN] = {0}, pass[MAX_PASSWORD_LEN] = {0}, err[128] = {0};
    if (sscanf(line, "LOGIN %31s %63s", user, pass) != 2) {
        net_send_line(sess, "ERR Cú pháp: LOGIN <tên> <mật_khẩu>");
        return;
    }

    Account *acc = NULL;
    if (!account_login(user, pass, &acc, err, sizeof(err))) {
        net_send_line(sess, "ERR %s", err);
        return;
    }
    if (net_find_session_by_username(user) != NULL) {
        net_send_line(sess, "ERR Tài khoản đang được đăng nhập ở nơi khác");
        return;
    }

    sess->logged_in = true;
    snprintf(sess->username, sizeof(sess->username), "%s", acc->username);
    sess->state = USER_STATE_IDLE;

    net_send_line(sess, "LOGIN_OK %s %d %d", acc->username, acc->score, acc->rank);
    send_idle_list(sess);
    broadcast_idle_list();
}

static void handle_logout(ClientSession *sess) {
    if (!sess->logged_in) {
        net_send_line(sess, "ERR Bạn chưa đăng nhập");
        return;
    }
    if (sess->state == USER_STATE_IN_GAME && sess->room_id > 0) {
        GameRoom *room = room_find_by_id(sess->room_id);
        if (room && room->active) {
            bool is_white = (room->white_fd == (int)sess->fd);
            char reason[64];
            snprintf(reason, sizeof(reason), "%s đã đăng xuất", sess->username);
            finish_game(room, is_white ? GAME_RESULT_BLACK_WIN : GAME_RESULT_WHITE_WIN, reason);
        }
    }
    release_pending_challenge(sess, "Đối thủ đã đăng xuất");

    sess->logged_in = false;
    sess->username[0] = '\0';
    sess->state = USER_STATE_DISCONNECTED;
    sess->room_id = 0;
    net_send_line(sess, "OK Đã đăng xuất");
    broadcast_idle_list();
}

static void handle_challenge(ClientSession *sess, const char *line) {
    if (!sess->logged_in || sess->state != USER_STATE_IDLE) {
        net_send_line(sess, "ERR Bạn phải đăng nhập và ở trạng thái rỗi để thách đấu");
        return;
    }
    char target[MAX_USERNAME_LEN] = {0};
    if (sscanf(line, "CHALLENGE %31s", target) != 1) {
        net_send_line(sess, "ERR Cú pháp: CHALLENGE <tên_đối_thủ>");
        return;
    }
    if (strcmp(target, sess->username) == 0) {
        net_send_line(sess, "ERR Không thể tự thách đấu chính mình");
        return;
    }

    ClientSession *tgt = net_find_session_by_username(target);
    if (!tgt || tgt->state != USER_STATE_IDLE) {
        net_send_line(sess, "ERR Người chơi '%s' hiện không online hoặc đang bận", target);
        return;
    }

    int diff = 0;
    if (!account_can_challenge(sess->username, target, &diff)) {
        net_send_line(sess, "ERR Chênh lệch hạng là %d (chỉ cho phép tối đa %d bậc)", diff, RANK_DIFF_LIMIT);
        return;
    }

    sess->state = USER_STATE_CHALLENGING;
    snprintf(sess->challenge_target, sizeof(sess->challenge_target), "%s", target);
    sess->challenge_from[0] = '\0';

    tgt->state = USER_STATE_CHALLENGING;
    snprintf(tgt->challenge_from, sizeof(tgt->challenge_from), "%s", sess->username);
    tgt->challenge_target[0] = '\0';

    Account *my_acc = account_find(sess->username);
    net_send_line(sess, "OK Đã gửi lời thách đấu tới %s", target);
    net_send_line(tgt, "CHALLENGE_FROM %s %d %d",
                  sess->username, my_acc ? my_acc->score : 100, my_acc ? my_acc->rank : 1);
}

static void handle_challenge_reply(ClientSession *sess, const char *line, bool accept) {
    if (!sess->logged_in || sess->state != USER_STATE_CHALLENGING) {
        net_send_line(sess, "ERR Không có lời thách đấu nào đang chờ");
        return;
    }

    char challenger[MAX_USERNAME_LEN] = {0};
    const char *fmt = accept ? "ACCEPT %31s" : "DECLINE %31s";
    if (sscanf(line, fmt, challenger) != 1 || strcmp(sess->challenge_from, challenger) != 0) {
        net_send_line(sess, "ERR Không có lời thách đấu từ '%s'", challenger);
        return;
    }

    ClientSession *from_sess = net_find_session_by_username(challenger);
    sess->state = USER_STATE_IDLE;
    sess->challenge_from[0] = '\0';
    sess->challenge_target[0] = '\0';

    if (!from_sess || !from_sess->active || from_sess->state != USER_STATE_CHALLENGING) {
        net_send_line(sess, "ERR Người thách đấu không còn online");
        return;
    }

    from_sess->state = USER_STATE_IDLE;
    from_sess->challenge_from[0] = '\0';
    from_sess->challenge_target[0] = '\0';

    if (!accept) {
        net_send_line(from_sess, "ERR %s đã từ chối lời thách đấu của bạn", sess->username);
        net_send_line(sess, "OK Đã từ chối lời thách đấu");
        return;
    }

    bool challenger_is_white = (rand() % 2 == 0);
    ClientSession *w_sess = challenger_is_white ? from_sess : sess;
    ClientSession *b_sess = challenger_is_white ? sess : from_sess;

    GameRoom *room = room_create((int)w_sess->fd, w_sess->username, w_sess->ip,
                                 (int)b_sess->fd, b_sess->username, b_sess->ip);
    if (!room) {
        net_send_line(w_sess, "ERR Server đã đầy phòng đấu");
        net_send_line(b_sess, "ERR Server đã đầy phòng đấu");
        return;
    }

    w_sess->state = USER_STATE_IN_GAME;
    w_sess->room_id = room->room_id;
    b_sess->state = USER_STATE_IN_GAME;
    b_sess->room_id = room->room_id;

    Account *w_acc = account_find(w_sess->username);
    Account *b_acc = account_find(b_sess->username);

    net_send_line(w_sess, "GAME_START %d white %s %d %d",
                  room->room_id, b_sess->username, b_acc ? b_acc->score : 100, b_acc ? b_acc->rank : 1);
    net_send_line(b_sess, "GAME_START %d black %s %d %d",
                  room->room_id, w_sess->username, w_acc ? w_acc->score : 100, w_acc ? w_acc->rank : 1);

    send_board_state(room, "-");
    broadcast_idle_list();
}

static void handle_move(ClientSession *sess, const char *line) {
    if (!sess->logged_in || sess->state != USER_STATE_IN_GAME || sess->room_id <= 0) {
        net_send_line(sess, "ERR Bạn chưa ở trong ván đấu nào");
        return;
    }
    GameRoom *room = room_find_by_id(sess->room_id);
    if (!room || !room->active) {
        net_send_line(sess, "ERR Không tìm thấy phòng đấu");
        return;
    }

    bool is_white = (room->white_fd == (int)sess->fd);
    if ((room->board.turn == COLOR_WHITE && !is_white) ||
        (room->board.turn == COLOR_BLACK && is_white)) {
        net_send_line(sess, "ERR Chưa đến lượt của bạn");
        return;
    }

    char from_s[8] = {0}, to_s[8] = {0}, promo_s[8] = {0};
    int parsed = sscanf(line, "MOVE %7s %7s %7s", from_s, to_s, promo_s);
    if (parsed < 2) {
        net_send_line(sess, "ERR Cú pháp: MOVE <từ> <đến> [q|r|b|n]");
        return;
    }

    int from_sq = chess_str_to_sq(from_s);
    int to_sq = chess_str_to_sq(to_s);
    if (from_sq < 0 || to_sq < 0) {
        net_send_line(sess, "ERR Tọa độ ô không hợp lệ (ví dụ: MOVE e2 e4)");
        return;
    }

    Move m = {(uint8_t)from_sq, (uint8_t)to_sq, (parsed == 3) ? char_to_promo(promo_s[0]) : 0};
    char err[128] = {0};
    if (!chess_validate_and_apply(&room->board, m, err, sizeof(err))) {
        net_send_line(sess, "ERR %s", err);
        return;
    }

    char mv_str[16];
    snprintf(mv_str, sizeof(mv_str), "%.2s-%.2s", from_s, to_s);
    if (room->move_count < MAX_MOVES_LOG) {
        snprintf(room->moves_san[room->move_count++], 16, "%s", mv_str);
    }

    send_board_state(room, mv_str);

    bool is_check = false;
    char reason[64] = "";
    GameResult status = chess_evaluate_status(&room->board, &is_check, reason, sizeof(reason));
    if (status != GAME_RESULT_ONGOING) {
        finish_game(room, status, reason);
    }
}

static void handle_valid_moves(ClientSession *sess, const char *line) {
    if (!sess->logged_in || sess->state != USER_STATE_IN_GAME || sess->room_id <= 0) return;
    GameRoom *room = room_find_by_id(sess->room_id);
    if (!room || !room->active) return;

    bool is_white = (room->white_fd == (int)sess->fd);
    if ((room->board.turn == COLOR_WHITE && !is_white) ||
        (room->board.turn == COLOR_BLACK && is_white)) {
        return;
    }

    char sq_s[8] = {0};
    if (sscanf(line, "VALID %7s", sq_s) != 1) return;
    int sq = chess_str_to_sq(sq_s);
    if (sq < 0) return;

    uint8_t dests[64];
    int n = chess_get_legal_moves(&room->board, (uint8_t)sq, dests, 64);

    char resp[512];
    int off = snprintf(resp, sizeof(resp), "VALID_MOVES %.2s", sq_s);
    for (int i = 0; i < n && off < (int)sizeof(resp) - 4; i++) {
        char d_str[4];
        chess_sq_to_str(dests[i], d_str);
        off += snprintf(resp + off, sizeof(resp) - (size_t)off, " %s", d_str);
    }
    net_send_line(sess, "%s", resp);
}

static void handle_resign(ClientSession *sess) {
    if (!sess->logged_in || sess->state != USER_STATE_IN_GAME || sess->room_id <= 0) {
        net_send_line(sess, "ERR Bạn chưa ở trong ván đấu nào");
        return;
    }
    GameRoom *room = room_find_by_id(sess->room_id);
    if (!room || !room->active) return;

    bool is_white = (room->white_fd == (int)sess->fd);
    char reason[64];
    snprintf(reason, sizeof(reason), "%s xin thua", sess->username);
    finish_game(room, is_white ? GAME_RESULT_BLACK_WIN : GAME_RESULT_WHITE_WIN, reason);
}

void handler_on_disconnect(ClientSession *sess) {
    if (!sess || !sess->active) return;

    if (sess->state == USER_STATE_IN_GAME && sess->room_id > 0) {
        GameRoom *room = room_find_by_id(sess->room_id);
        if (room && room->active) {
            bool is_white = (room->white_fd == (int)sess->fd);
            char reason[64];
            snprintf(reason, sizeof(reason), "%s mất kết nối", sess->username);
            /* Đánh dấu session không còn hoạt động trước khi finish_game để tránh gửi vào socket đã đóng */
            sess->active = false;
            finish_game(room, is_white ? GAME_RESULT_BLACK_WIN : GAME_RESULT_WHITE_WIN, reason);
            return;
        }
    }

    release_pending_challenge(sess, "Đối thủ đã ngắt kết nối");
    if (sess->logged_in) {
        sess->logged_in = false;
        sess->state = USER_STATE_DISCONNECTED;
        broadcast_idle_list();
    }
}

void handler_process_line(ClientSession *sess, const char *line) {
    if (!sess || !line || line[0] == '\0') return;

    if (strncmp(line, "REGISTER ", 9) == 0 || strcmp(line, "REGISTER") == 0) {
        handle_register(sess, line);
    } else if (strncmp(line, "LOGIN ", 6) == 0 || strcmp(line, "LOGIN") == 0) {
        handle_login(sess, line);
    } else if (strcmp(line, "LOGOUT") == 0) {
        handle_logout(sess);
    } else if (strcmp(line, "LIST") == 0) {
        if (!sess->logged_in) {
            net_send_line(sess, "ERR Vui lòng đăng nhập trước");
        } else {
            send_idle_list(sess);
        }
    } else if (strncmp(line, "CHALLENGE ", 10) == 0 || strcmp(line, "CHALLENGE") == 0) {
        handle_challenge(sess, line);
    } else if (strncmp(line, "ACCEPT ", 7) == 0 || strcmp(line, "ACCEPT") == 0) {
        handle_challenge_reply(sess, line, true);
    } else if (strncmp(line, "DECLINE ", 8) == 0 || strcmp(line, "DECLINE") == 0) {
        handle_challenge_reply(sess, line, false);
    } else if (strncmp(line, "VALID ", 6) == 0) {
        handle_valid_moves(sess, line);
    } else if (strncmp(line, "MOVE ", 5) == 0 || strcmp(line, "MOVE") == 0) {
        handle_move(sess, line);
    } else if (strcmp(line, "RESIGN") == 0) {
        handle_resign(sess);
    } else {
        net_send_line(sess, "ERR Lệnh không hợp lệ: %s", line);
    }
}
