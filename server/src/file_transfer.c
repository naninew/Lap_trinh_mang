#include "file_transfer.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef _WIN32
    #include <direct.h>
    #define MKDIR(d) _mkdir(d)
#else
    #define MKDIR(d) mkdir(d, 0755)
#endif

/* Save a match log under the "logs/" directory.
   The server is normally started from the "server/" folder, so the logs
   end up in "server/logs/" as documented. Writing the file directly by
   name used to drop "match_<id>.log" into the current working directory
   and litter the source tree. */
bool log_save_to_disk(const char *filename, const char *content) {
    if (!filename || !content) return false;

    MKDIR("logs");
#ifdef _WIN32
    MKDIR("server\\logs");
#else
    MKDIR("server/logs");
#endif

    char path[512];
    snprintf(path, sizeof(path), "logs/%s", filename);

    FILE *fp = fopen(path, "w");
    if (!fp) {
        /* Fallback: write into the current directory if "logs/" is not
           usable (e.g. read-only filesystem). */
        fp = fopen(filename, "w");
        if (!fp) return false;
    }

    fputs(content, fp);
    fclose(fp);
    return true;
}

/* Escape a string for embedding in a JSON string literal.
   Returns the number of bytes the FULL escaped string needs, excluding the
   terminating NUL. Pass out == NULL and out_size == 0 to query the size
   only. If out is too small the output is truncated and the returned value
   exceeds out_size, which lets the caller detect the truncation.

   Every character that must not appear raw inside a JSON string is
   escaped: '"' and '\\' become two characters, the control characters
   become their short form ('\n', '\r', '\t') and the remaining control
   characters become the six-character form \u00XX. */
size_t json_escape_string(const char *src, char *out, size_t out_size) {
    if (!src) { if (out && out_size > 0) out[0] = '\0'; return 0; }

    size_t j = 0;
    size_t need = 0;

    for (size_t i = 0; src[i] != '\0'; i++) {
        unsigned char c = (unsigned char)src[i];
        char esc[8];
        size_t esc_len;

        if (c == '"')       { memcpy(esc, "\\\"", 2); esc_len = 2; }
        else if (c == '\\') { memcpy(esc, "\\\\", 2); esc_len = 2; }
        else if (c == '\n') { memcpy(esc, "\\n", 2);  esc_len = 2; }
        else if (c == '\r') { memcpy(esc, "\\r", 2);  esc_len = 2; }
        else if (c == '\t') { memcpy(esc, "\\t", 2);  esc_len = 2; }
        else if (c < 0x20) {
            snprintf(esc, sizeof(esc), "\\u%04x", c);
            esc_len = 6;
        }
        else { esc[0] = (char)c; esc_len = 1; }

        need += esc_len;
        if (out && (j + esc_len) < out_size) {
            memcpy(out + j, esc, esc_len);
            j += esc_len;
        }
        /* else: keep counting `need` but stop writing */
    }

    if (out && out_size > 0) out[j] = '\0';
    return need;
}

/* Build a LOG_FILE JSON frame in a dynamically sized buffer.
   The escaped content is longer than the raw log (a '\n' becomes two
   characters, a control character up to six), so a fixed-size buffer used
   to silently cut the log short. */
char *log_build_file_message(const char *filename, const char *content) {
    if (!filename || !content) return NULL;

    size_t content_need = json_escape_string(content, NULL, 0);
    size_t fname_need = json_escape_string(filename, NULL, 0);

    const char *prefix = "{\"action\":\"LOG_FILE\",\"filename\":\"";
    const char *middle = "\",\"content\":\"";
    const char *suffix = "\"}";

    size_t need = strlen(prefix) + fname_need +
                  strlen(middle) + content_need +
                  strlen(suffix) + 1;

    char *msg = (char *)malloc(need);
    if (!msg) return NULL;

    size_t off = 0;
    off += (size_t)snprintf(msg + off, need - off, "%s", prefix);
    off += json_escape_string(filename, msg + off, need - off);
    off += (size_t)snprintf(msg + off, need - off, "%s", middle);
    off += json_escape_string(content, msg + off, need - off);
    off += (size_t)snprintf(msg + off, need - off, "%s", suffix);

    return msg;
}

bool log_generate_match_report(const GameRoom *room, char *log_content, size_t max_size) {
    if (!room || !log_content || max_size == 0) return false;

    char start_str[32] = "N/A";
    char end_str[32] = "N/A";
    struct tm *tm_info;

    if (room->start_time > 0) {
        tm_info = localtime(&room->start_time);
        strftime(start_str, sizeof(start_str), "%Y-%m-%d %H:%M:%S", tm_info);
    }
    time_t end_t = (room->end_time > 0) ? room->end_time : time(NULL);
    tm_info = localtime(&end_t);
    strftime(end_str, sizeof(end_str), "%Y-%m-%d %H:%M:%S", tm_info);

    int duration_sec = (int)difftime(end_t, room->start_time);
    if (duration_sec < 0) duration_sec = 0;

    const char *res_str = "ONGOING";
    if (room->result == GAME_RESULT_WHITE_WIN) res_str = "WHITE_WIN";
    else if (room->result == GAME_RESULT_BLACK_WIN) res_str = "BLACK_WIN";
    else if (room->result == GAME_RESULT_DRAW) res_str = "DRAW";

    int offset = snprintf(log_content, max_size,
        "============================================================\n"
        "                 NETCHESS MATCH REPORT LOG                  \n"
        "============================================================\n"
        "Match ID:        MATCH_%04d\n"
        "Start Time:      %s\n"
        "End Time:        %s\n"
        "Duration:        %d min %d sec\n"
        "White Player:    %s (IP: %s)\n"
        "Black Player:    %s (IP: %s)\n"
        "Match Result:    %s\n"
        "Reason:          %s\n"
        "Total Moves:     %d\n"
        "------------------------------------------------------------\n"
        "MOVE HISTORY:\n",
        room->room_id, start_str, end_str,
        duration_sec / 60, duration_sec % 60,
        room->white_user, room->white_ip,
        room->black_user, room->black_ip,
        res_str, room->result_reason,
        room->move_count
    );

    for (int i = 0; i < room->move_count; i++) {
        if (offset >= (int)max_size - 64) break;
        if (i % 2 == 0) {
            offset += snprintf(log_content + offset, max_size - offset,
                               "%3d. %-8s", (i / 2) + 1, room->moves_san[i]);
        } else {
            offset += snprintf(log_content + offset, max_size - offset,
                               " %-8s\n", room->moves_san[i]);
        }
    }
    if (room->move_count % 2 != 0 && offset < (int)max_size - 2) {
        offset += snprintf(log_content + offset, max_size - offset, "\n");
    }

    if (offset < (int)max_size - 64) {
        snprintf(log_content + offset, max_size - offset,
            "============================================================\n"
            "End of report.\n");
    }

    return true;
}
