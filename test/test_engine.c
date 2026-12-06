#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <string.h>
#include "chess_engine.h"
#include "file_transfer.h"

static void test_initial_board(void) {
    ChessBoard b;
    chess_init(&b);
    assert(b.turn == COLOR_WHITE);
    assert(b.squares[4] == W_KING);
    assert(b.squares[60] == B_KING);
    assert(b.squares[12] == W_PAWN); /* e2 */
    assert(b.squares[52] == B_PAWN); /* e7 */
    printf("[PASS] test_initial_board\n");
}

static void test_pawn_and_knight_moves(void) {
    ChessBoard b;
    chess_init(&b);
    char err[64];

    /* e2 -> e4 */
    Move m1 = {12, 28, 0};
    assert(chess_validate_and_apply(&b, m1, err, sizeof(err)));
    assert(b.turn == COLOR_BLACK);
    assert(b.squares[12] == EMPTY);
    assert(b.squares[28] == W_PAWN);

    /* Illegal: Black knight g8 -> g6 */
    Move illegal_kn = {62, 46, 0};
    assert(!chess_validate_and_apply(&b, illegal_kn, err, sizeof(err)));

    /* Legal: Black knight g8 -> f6 (62 -> 45) */
    Move legal_kn = {62, 45, 0};
    assert(chess_validate_and_apply(&b, legal_kn, err, sizeof(err)));
    assert(b.turn == COLOR_WHITE);
    assert(b.squares[45] == B_KNIGHT);

    printf("[PASS] test_pawn_and_knight_moves\n");
}

static void test_scholars_mate(void) {
    ChessBoard b;
    chess_init(&b);
    char err[64];

    /* 1. e4 (12->28) e5 (52->36) */
    Move m1 = {12, 28, 0}; assert(chess_validate_and_apply(&b, m1, err, sizeof(err)));
    Move m2 = {52, 36, 0}; assert(chess_validate_and_apply(&b, m2, err, sizeof(err)));

    /* 2. Bc4 (5->26) Nc6 (57->42) */
    Move m3 = {5, 26, 0}; assert(chess_validate_and_apply(&b, m3, err, sizeof(err)));
    Move m4 = {57, 42, 0}; assert(chess_validate_and_apply(&b, m4, err, sizeof(err)));

    /* 3. Qh5 (3->39) Nf6 (62->45) */
    Move m5 = {3, 39, 0}; assert(chess_validate_and_apply(&b, m5, err, sizeof(err)));
    Move m6 = {62, 45, 0}; assert(chess_validate_and_apply(&b, m6, err, sizeof(err)));

    /* 4. Qxf7# (39->53) Checkmate! */
    Move m7 = {39, 53, 0}; assert(chess_validate_and_apply(&b, m7, err, sizeof(err)));

    bool is_check = false;
    char reason[64];
    GameResult res = chess_evaluate_status(&b, &is_check, reason, sizeof(reason));
    assert(res == GAME_RESULT_WHITE_WIN);
    assert(is_check == true);
    assert(strstr(reason, "Checkmate") != NULL);

    printf("[PASS] test_scholars_mate: Successfully verified Checkmate!\n");
}

static void test_legal_moves_generator(void) {
    ChessBoard b;
    chess_init(&b);

    uint8_t dests[64];
    /* e2 pawn (sq 12) -> should have e3 (20) and e4 (28) */
    int n_e2 = chess_get_legal_moves(&b, 12, dests, 64);
    assert(n_e2 == 2);
    assert((dests[0] == 20 && dests[1] == 28) || (dests[0] == 28 && dests[1] == 20));

    /* b1 knight (sq 1) -> should have a3 (16) and c3 (18) */
    int n_b1 = chess_get_legal_moves(&b, 1, dests, 64);
    assert(n_b1 == 2);
    assert((dests[0] == 16 && dests[1] == 18) || (dests[0] == 18 && dests[1] == 16));

    /* e1 king (sq 4) -> 0 moves initially */
    int n_e1 = chess_get_legal_moves(&b, 4, dests, 64);
    assert(n_e1 == 0);

    printf("[PASS] test_legal_moves_generator\n");
}

static void test_castling(void) {
    ChessBoard b;
    chess_init(&b);
    char err[64];

    /* White Kingside Castling: clear f1 (5) and g1 (6) */
    b.squares[5] = EMPTY;
    b.squares[6] = EMPTY;
    Move wk_castle = {4, 6, 0};
    assert(chess_validate_and_apply(&b, wk_castle, err, sizeof(err)));
    assert(b.squares[4] == EMPTY);
    assert(b.squares[6] == W_KING);
    assert(b.squares[7] == EMPTY);
    assert(b.squares[5] == W_ROOK);

    /* Black Kingside Castling: clear f8 (61) and g8 (62) */
    b.squares[61] = EMPTY;
    b.squares[62] = EMPTY;
    Move bk_castle = {60, 62, 0};
    assert(chess_validate_and_apply(&b, bk_castle, err, sizeof(err)));
    assert(b.squares[60] == EMPTY);
    assert(b.squares[62] == B_KING);
    assert(b.squares[63] == EMPTY);
    assert(b.squares[61] == B_ROOK);

    /* Queenside Castling */
    chess_init(&b);
    b.squares[1] = EMPTY; /* b1 */
    b.squares[2] = EMPTY; /* c1 */
    b.squares[3] = EMPTY; /* d1 */
    Move wq_castle = {4, 2, 0};
    assert(chess_validate_and_apply(&b, wq_castle, err, sizeof(err)));
    assert(b.squares[4] == EMPTY);
    assert(b.squares[2] == W_KING);
    assert(b.squares[0] == EMPTY);
    assert(b.squares[3] == W_ROOK);

    printf("[PASS] test_castling: Verified White & Black kingside and queenside castling with rook moves!\n");
}

/* ---------------------------------------------------------------- */
/* JSON escaping / LOG_FILE frame building (P2.7)                    */
/* ---------------------------------------------------------------- */
static void test_json_escape_string(void) {
    /* Plain text is unchanged */
    char out[64];
    size_t need = json_escape_string("hello", out, sizeof(out));
    assert(need == 5);
    assert(strcmp(out, "hello") == 0);

    /* A newline becomes two characters */
    need = json_escape_string("a\nb", out, sizeof(out));
    assert(need == 4);
    assert(strcmp(out, "a\\nb") == 0);

    /* Quotes and backslashes are escaped */
    need = json_escape_string("\"x\\y", out, sizeof(out));
    assert(need == 6);
    assert(strcmp(out, "\\\"x\\\\y") == 0);

    /* Other control characters use the six-character \u00XX form */
    need = json_escape_string("a\x01" "b", out, sizeof(out));
    assert(need == 8);
    assert(strcmp(out, "a\\u0001b") == 0);

    /* The size query must report the FULL escaped length even when the
       output buffer is too small (so the caller can detect truncation) */
    char small[8];
    need = json_escape_string("0123456789ABCDEF", small, sizeof(small));
    assert(need == 16);
    assert(strlen(small) < 16);   /* the output really was truncated */

    /* A buffer of exactly the right size must hold everything */
    char exact16[17];
    need = json_escape_string("0123456789ABCDEF", exact16, sizeof(exact16));
    assert(need == 16);
    assert(strcmp(exact16, "0123456789ABCDEF") == 0);

    /* A long log full of newlines must not be truncated.
       200 'x' + 200 '\n' -> 200 + 400 = 600 escaped bytes */
    char big[4096];
    size_t i = 0;
    for (int k = 0; k < 200; k++) {
        big[i++] = 'x';
        big[i++] = '\n';
    }
    big[i] = '\0';

    /* With a buffer that is too small the output IS truncated, but the
       returned value still reports the full escaped length so the caller
       can detect it and retry with a bigger buffer. */
    char escaped[256];
    need = json_escape_string(big, escaped, sizeof(escaped));
    assert(need == 600);              /* the full escaped length */
    assert(strlen(escaped) < 600);    /* the fixed buffer really was too small */
    assert(need > sizeof(escaped));   /* and the caller can detect it */

    /* With a buffer of exactly the right size nothing is lost */
    char exact[601];
    need = json_escape_string(big, exact, sizeof(exact));
    assert(need == 600);
    assert(strlen(exact) == 600);
    assert(exact[0] == 'x' && exact[1] == '\\' && exact[2] == 'n');

    printf("[PASS] test_json_escape_string\n");
}

static void test_log_file_message(void) {
    /* The frame must be valid JSON and carry the whole content */
    const char *content = "line1\nline2\n\"quoted\"";
    char *msg = log_build_file_message("match_7.log", content);
    assert(msg != NULL);

    assert(strstr(msg, "\"action\":\"LOG_FILE\"") != NULL);
    assert(strstr(msg, "\"filename\":\"match_7.log\"") != NULL);
    assert(strstr(msg, "line1\\nline2\\n\\\"quoted\\\"") != NULL);
    assert(strstr(msg, "End") == NULL);   /* no stray text */
    free(msg);

    /* A very long content (larger than any fixed buffer used before) */
    size_t n = 20000;
    char *big = (char *)malloc(n + 1);
    assert(big != NULL);
    memset(big, 'A', n);
    for (size_t k = 0; k < n; k += 10) big[k] = '\n';
    big[n] = '\0';

    msg = log_build_file_message("match_8.log", big);
    assert(msg != NULL);
    assert(strlen(msg) > n);              /* the frame is bigger than the raw log */
    assert(strstr(msg, "AAAAAAAAA") != NULL);
    /* The frame must stay on a single line: the protocol is newline
       delimited, so a raw newline inside the frame would split it. */
    assert(strchr(msg, '\n') == NULL);
    assert(strchr(msg, '\r') == NULL);
    free(msg);
    free(big);

    printf("[PASS] test_log_file_message\n");
}

int main(void) {
    printf("========================================\n");
    printf("    RUNNING C CHESS ENGINE UNIT TESTS   \n");
    printf("========================================\n");

    test_initial_board();
    test_pawn_and_knight_moves();
    test_scholars_mate();
    test_legal_moves_generator();
    test_castling();
    test_json_escape_string();
    test_log_file_message();

    printf("========================================\n");
    printf("     ALL CHESS ENGINE TESTS PASSED!     \n");
    printf("========================================\n");
    return 0;
}
