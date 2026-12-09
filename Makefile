CC = gcc
FLEX = flex
CFLAGS = -O2 -Wall -Wextra

.PHONY: all
all: build/cobol_parser

build/cobol_parser: build/lex.yy.c parser.c parser.h
	$(CC) $(CPPFLAGS) $(CFLAGS) -I. $(LDFLAGS) build/lex.yy.c parser.c -o $@

build/lex.yy.c: cobol.l
	mkdir -p build
	$(FLEX) -o $@ $<

.PHONY: test
test: all
	python3 tests/test_parser.py
