#ifndef PARSER_COBOL_H
#define PARSER_COBOL_H

#include "ast.h"

enum Token {
  IDENTIFICATION = 258,
  ENVIRONMENT,
  DATA,
  PROCEDURE,
  DIVISION,
  SECTION,
  DISPLAY,
  ACCEPT,
  PERFORM,
  STOP,
  RUN,
  IF,
  ELSE,
  MOVE,
  NUMERICO,
  STRING,
  IDENTIFICADOR,
  PONTO,
  VIRGULA,
  PONTO_VIRGULA,
  ABRE_PARENTESES,
  FECHA_PARENTESES,
  IGUAL,
  MULTIPLICACAO,
  MAIS,
  MENOS,
  DIVISAO,
  MENOR_QUE,
  MAIOR_QUE,
  POTENCIA,
  RESERVADA,
  FIGURA,       /* cadeia da clausula PIC, como -ZZZ9.99 */
  DOIS_PONTOS   /* referencia parcial: NOME(1:3) */
};

typedef struct {
  int tipo;
  const char *texto;
  int linha, coluna;
} TokenCobol;

int palavra_sintatica(const char *texto);
/* Analise sintatica. Em caso de sucesso devolve 0 e a AST em *programa
   (entrada da analise semantica); em caso de erro devolve 1. */
int analisar_sintaxe(const TokenCobol *tokens, const char *arquivo, Programa **programa);

#endif
