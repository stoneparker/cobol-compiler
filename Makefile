CC     = gcc
CFLAGS = -Wall -Wextra -std=gnu11 -g

cobol: lex.yy.c parser.c semantico.c ast.c ast.h parser.h semantico.h tokens.h
	$(CC) $(CFLAGS) -Wno-unused-function -o $@ lex.yy.c parser.c semantico.c ast.c

lex.yy.c: cobol.l tokens.h
	flex cobol.l

teste_semantico: teste_semantico.c semantico.c ast.c ast.h semantico.h
	$(CC) $(CFLAGS) -o $@ teste_semantico.c semantico.c ast.c

clean:
	rm -f cobol teste_semantico lex.yy.c
