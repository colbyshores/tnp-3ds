CC      ?= cc
CSTD    := -std=c11
WARN    := -Wall -Wextra -Wno-unused-parameter
ENGINE  := ../..
CPPFLAGS := $(CSTD) $(WARN) -I$(ENGINE)
LDLIBS   := -lm
BINS := huffman_test sizebuf_test transport_test
.PHONY: all test clean
all: $(BINS)
huffman_test: huffman_test.c ../huffman.c ../huffman.h
	$(CC) $(CPPFLAGS) huffman_test.c ../huffman.c $(LDLIBS) -o $@
sizebuf_test: sizebuf_test.c ../sizebuf.c ../sizebuf.h
	$(CC) $(CPPFLAGS) sizebuf_test.c ../sizebuf.c $(LDLIBS) -o $@
transport_test: transport_test.c ../transport.c ../transport.h
	$(CC) $(CPPFLAGS) transport_test.c ../transport.c $(LDLIBS) -o $@
test: $(BINS)
	@./huffman_test
	@echo
	@./sizebuf_test
	@echo
	@./transport_test
clean:
	rm -f $(BINS)
