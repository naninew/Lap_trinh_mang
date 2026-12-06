#ifndef FILE_TRANSFER_H
#define FILE_TRANSFER_H

#include "game_room.h"

bool log_generate_match_report(const GameRoom *room, char *log_content, size_t max_size);
bool log_save_to_disk(const char *filename, const char *content);

/* Escape a string for embedding in a JSON string literal.
   Returns the number of bytes the FULL escaped string needs (excluding the
   terminating NUL). Pass out == NULL and out_size == 0 to query the size
   only. If out is too small the output is truncated and the returned value
   is larger than the buffer, which lets the caller detect the truncation. */
size_t json_escape_string(const char *src, char *out, size_t out_size);

/* Build a LOG_FILE JSON frame in a dynamically allocated buffer.
   The buffer is sized from the escaped content, so the log is never
   truncated. Returns NULL on allocation failure; the caller frees it. */
char *log_build_file_message(const char *filename, const char *content);

#endif
