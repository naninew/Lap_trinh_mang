#ifndef HANDLER_H
#define HANDLER_H

#include "network.h"

void handler_process_line(ClientSession *sess, const char *line);
void handler_on_disconnect(ClientSession *sess);

#endif
