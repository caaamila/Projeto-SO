CC = gcc

CFLAGS = -ggdb -std=c2x -D_POSIX_C_SOURCE=200809L -pthread -Icommon \
		 -Wall -Werror -Wextra \
		 -Wcast-align -Wconversion -Wfloat-equal -Wformat=2 -Wnull-dereference -Wshadow -Wsign-conversion -Wundef -Wunreachable-code -Wunused \
 		 -fsanitize=undefined

ifneq ($(shell uname -s),Darwin) # if not MacOS
	CFLAGS += -fmax-errors=5
endif

.PHONY: all clean format run

TARGETS = client

vpath %.c ../common
vpath %.h ../common

all: $(TARGETS)

client: client.c ../common/common.h ../common/constants.h filesystem.o parser.o api.o
	$(CC) $(CFLAGS) -I../common -o client client.c filesystem.o parser.o api.o

%.o: %.c %.h
	$(CC) $(CFLAGS) -I../common -c $< -o $@

clean:
	rm -f *.o $(TARGETS)

format:
	@which clang-format >/dev/null 2>&1 || echo "Please install clang-format to run this command"
	clang-format -i *.c *.h