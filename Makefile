# сборка mysh: цели all (обычная), debug (санитайзеры), clean

CC ?= gcc
SRC_DIR := src
BIN := mysh

SRCS := $(wildcard $(SRC_DIR)/*.c)
OBJS := $(SRCS:.c=.o)

# проверяем один раз, какой флаг реально принимается этим компилятором
STD := $(shell $(CC) -std=c23 -E -x c /dev/null >/dev/null 2>&1 && echo c23 || echo c2x)

DEFS := -D_POSIX_C_SOURCE=200809L -D_GNU_SOURCE
WARN := -Wall -Wextra
CFLAGS := -std=$(STD) $(DEFS) $(WARN)

.PHONY: all debug clean

all: CFLAGS += -O2
all: $(BIN)

debug: CFLAGS += -g -fsanitize=address,undefined
debug: $(BIN)

$(BIN): $(OBJS)
	$(CC) $(CFLAGS) $(OBJS) -o $(BIN)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

clean:
	rm -f $(SRC_DIR)/*.o $(BIN)

# перед make all и make debug !!! написать make clean
