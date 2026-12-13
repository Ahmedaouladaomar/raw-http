# Every src/*.c becomes build/*.o, linked into build/server.
CC      = clang
CFLAGS  = -Wall -Wextra -g -pthread -fsanitize=address,undefined -MMD -MP
LDFLAGS = -pthread -fsanitize=address,undefined

SRC = $(wildcard src/*.c)
OBJ = $(patsubst src/%.c,build/%.o,$(SRC))
BIN = build/server

all: $(BIN)

$(BIN): $(OBJ)
	$(CC) $(LDFLAGS) -o $@ $^

build/%.o: src/%.c | build
	$(CC) $(CFLAGS) -c $< -o $@

build:
	mkdir -p build

run: $(BIN)
	./$(BIN)

clean:
	rm -rf build

.PHONY: all run clean

-include $(OBJ:.o=.d)
