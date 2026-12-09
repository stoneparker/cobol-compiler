CC = gcc
FLEX = flex
CFLAGS = -O2 -Wall -Wextra -std=gnu11
FONTES = parser.c semantico.c ast.c gerador.c
CABECALHOS = parser.h semantico.h ast.h gerador.h runtime/cobol_rt.c

.PHONY: all
all: build/cobol

# Compilador: lexer (Flex) + parser + analise semantica
build/cobol: build/lex.yy.c $(FONTES) $(CABECALHOS)
	$(CC) $(CPPFLAGS) $(CFLAGS) -I. $(LDFLAGS) build/lex.yy.c $(FONTES) -o $@

build/lex.yy.c: cobol.l
	mkdir -p build
	$(FLEX) -o $@ $<

# Teste da analise semantica com ASTs montadas a mao (sem o parser)
build/teste_semantico: teste_semantico.c semantico.c ast.c semantico.h ast.h
	mkdir -p build
	$(CC) $(CFLAGS) teste_semantico.c semantico.c ast.c -o $@

.PHONY: test
test: build/cobol build/teste_semantico
	./build/teste_semantico > /dev/null
	python3 tests/test_parser.py

.PHONY: clean
clean:
	rm -rf build
