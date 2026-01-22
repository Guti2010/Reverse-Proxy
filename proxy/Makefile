CC=gcc
CFLAGS=-std=gnu11 -D_GNU_SOURCE -O2 -Wall -Wextra -Iinclude
LDFLAGS=-lpthread

SRC=$(wildcard src/*.c)
OBJ=$(SRC:.c=.o)

all: proxy

proxy: $(OBJ)
	$(CC) $(CFLAGS) -o $@ $(OBJ) $(LDFLAGS)

clean:
	rm -f src/*.o proxy
