#ifndef GAME_ROOM_H
#define GAME_ROOM_H

#include <time.h>
#include "chess_engine.h"
#include "protocol.h"

#define MAX_ROOMS 32
#define MAX_MOVES_LOG 256

typedef struct {
    int room_id;
    bool active;
    int white_fd;
    int black_fd;
    char white_user[MAX_USERNAME_LEN];
    char black_user[MAX_USERNAME_LEN];
    char white_ip[64];
    char black_ip[64];
    time_t start_time;
    time_t end_time;
    ChessBoard board;
    char moves_san[MAX_MOVES_LOG][16];
    int move_count;
    GameResult result;
    char result_reason[64];
} GameRoom;

void room_init_all(void);
GameRoom* room_create(int white_fd, const char *white_user, const char *white_ip,
                      int black_fd, const char *black_user, const char *black_ip);
GameRoom* room_find_by_id(int room_id);
GameRoom* room_find_by_fd(int fd);
void room_close(GameRoom *room);

#endif
