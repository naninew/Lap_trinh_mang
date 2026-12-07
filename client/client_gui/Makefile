CC = gcc
CFLAGS = -Wall -Wextra -O2 $(shell pkg-config --cflags gtk+-3.0)
LIBS = $(shell pkg-config --libs gtk+-3.0) -lpthread
TARGET = client_gui

all: $(TARGET)

$(TARGET): client_gui.c
	$(CC) $(CFLAGS) client_gui.c -o $(TARGET) $(LIBS)

clean:
	rm -f $(TARGET) *.o
