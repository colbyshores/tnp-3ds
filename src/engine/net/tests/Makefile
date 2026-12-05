CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
ENGINE  := ../..
CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE)
BIN := huffman_test
.PHONY: all test clean
all: $(BIN)
$(BIN): huffman_test.c ../huffman.c ../huffman.h
	$(CC) $(CPPFLAGS) huffman_test.c ../huffman.c -o $@
test: $(BIN)
	@./$(BIN)
clean:
	rm -f $(BIN)
