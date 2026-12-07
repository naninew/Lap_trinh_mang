# NetChess Makefile (IT4062 HUST)
CC = gcc
CFLAGS = -Wall -Wextra -O2

ifeq ($(OS),Windows_NT)
    SERVER_LIBS = -lws2_32
    CLIENT_LIBS = -lws2_32
    SERVER_BIN = server/server.exe
    CLIENT_BIN = client/client_cli/client_cli.exe
else
    SERVER_LIBS =
    CLIENT_LIBS = -lpthread
    SERVER_BIN = server/server
    CLIENT_BIN = client/client_cli/client_cli
endif

GUI_BIN = client/client_gui/client_gui

.PHONY: all gui clean

all: $(SERVER_BIN) $(CLIENT_BIN)
	@if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists gtk+-3.0; then \
		$(MAKE) gui; \
	else \
		echo "[!] Chưa cài libgtk-3-dev, bỏ qua client_gui (chạy 'sudo apt install -y libgtk-3-dev' rồi 'make gui')"; \
	fi

gui: $(GUI_BIN)

$(SERVER_BIN): server/src/*.c server/include/*.h
	$(CC) $(CFLAGS) -Iserver/include server/src/*.c -o $(SERVER_BIN) $(SERVER_LIBS)

$(CLIENT_BIN): client/client_cli/client_cli.c
	$(CC) $(CFLAGS) client/client_cli/client_cli.c -o $(CLIENT_BIN) $(CLIENT_LIBS)

$(GUI_BIN): client/client_gui/client_gui.c
	$(CC) $(CFLAGS) $$(pkg-config --cflags gtk+-3.0) client/client_gui/client_gui.c -o $(GUI_BIN) $$(pkg-config --libs gtk+-3.0) -lpthread

clean:
	rm -f server/server server/server.exe client/client_cli/client_cli client/client_cli/client_cli.exe $(GUI_BIN) *.o
