/*
 * Teste da analise semantica com ASTs montadas a mao (sem depender do parser).
 * Caso 1: programa valido (nao deve ter erros nem avisos).
 * Caso 2: programa com ao menos uma violacao de cada regra da secao 4.
 */
#include <stdio.h>
#include <stdlib.h>

#include "semantico.h"

static Posicao P(int linha) {
  Posicao p = {linha, 8};
  return p;
}

static Operando *ident(const char *nome, int linha) {
  return ast_novo_operando(OP_IDENT, nome, P(linha));
}

/* NOME OF GRUPO */
static Operando *ident_of(const char *nome, const char *grupo, int linha) {
  Operando *op = ident(nome, linha);
  op->qualificadores = ast_novo_qualificador(grupo);
  return op;
}

static Operando *num(const char *texto, int linha) {
  return ast_novo_operando(OP_NUM_LIT, texto, P(linha));
}

static Operando *str(const char *texto, int linha) {
  return ast_novo_operando(OP_STR_LIT, texto, P(linha));
}

static Comando *cmd_move(Operando *origem, Operando *destino, int linha) {
  Comando *c = ast_novo_comando(CMD_MOVE, P(linha));
  c->origem = origem;
  c->destino = destino;
  return c;
}

static Comando *cmd_display(Operando *operandos, int linha) {
  Comando *c = ast_novo_comando(CMD_DISPLAY, P(linha));
  c->operandos = operandos;
  return c;
}

static Comando *cmd_salto(TipoComando tipo, const char *alvo, int linha) {
  Comando *c = ast_novo_comando(tipo, P(linha));
  ast_copiar_nome(c->alvo, alvo);
  return c;
}

static Comando *cmd_arquivo(TipoComando tipo, const char *arquivo, int linha) {
  Comando *c = ast_novo_comando(tipo, P(linha));
  ast_copiar_nome(c->arquivo, arquivo);
  return c;
}

/* ------------------------------------------------------------------ */
/* Caso 1: programa valido                                             */
/* ------------------------------------------------------------------ */
static Programa *programa_valido(void) {
  Programa *prog = ast_novo_programa("VALIDO", P(2));

  AST_ANEXAR(prog->selects, ast_novo_select("CLIENTES", "\"clientes.dat\"", P(5)));
  AST_ANEXAR(prog->fds, ast_novo_fd("CLIENTES", P(8)));

  AST_ANEXAR(prog->itens, ast_novo_item(1, "REG-CLIENTE", NULL, VALOR_NENHUM, NULL, P(9)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "NOME", "X(20)", VALOR_STRING, "\"ANA\"", P(10)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "IDADE", "99", VALOR_NUMERICO, "0", P(11)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "CONTADOR", "9(3)", VALOR_NUMERICO, "0", P(12)));
  AST_ANEXAR(prog->itens, ast_novo_item(88, "ZERADO", NULL, VALOR_NUMERICO, "0", P(13)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "TITULO", "A(10)", VALOR_STRING, "\"OLA\"", P(14)));
  /* NOME aparece em dois grupos: valido, desde que referenciado com OF */
  AST_ANEXAR(prog->itens, ast_novo_item(1, "OUTRO", NULL, VALOR_NENHUM, NULL, P(15)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "NOME", "X(5)", VALOR_STRING, "\"XYZ\"", P(16)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "PRECO", "S9(5)V99", VALOR_NUMERICO, "-1.5", P(17)));

  Paragrafo *inicio = ast_novo_paragrafo("INICIO", 0, P(20));
  AST_ANEXAR(inicio->comandos, cmd_arquivo(CMD_OPEN, "CLIENTES", 21));
  AST_ANEXAR(inicio->comandos,
             cmd_move(str("\"ANA\"", 22), ident_of("NOME", "REG-CLIENTE", 22), 22));
  AST_ANEXAR(inicio->comandos, cmd_move(num("5", 23), ident("CONTADOR", 23), 23));
  AST_ANEXAR(inicio->comandos, cmd_move(num("7", 24), ident("PRECO", 24), 24));
  Operando *args = ident("TITULO", 25);
  AST_ANEXAR(args, ident_of("NOME", "OUTRO", 25));
  AST_ANEXAR(inicio->comandos, cmd_display(args, 25));
  AST_ANEXAR(inicio->comandos, cmd_arquivo(CMD_READ, "CLIENTES", 26));

  Comando *se = ast_novo_comando(CMD_IF, P(27));
  se->cond.esq = ident("ZERADO", 27); /* condicao 88 sozinha */
  se->entao = cmd_salto(CMD_PERFORM, "FIM", 28);
  se->senao = cmd_move(num("1", 29), ident("CONTADOR", 29), 29);
  AST_ANEXAR(inicio->comandos, se);

  AST_ANEXAR(inicio->comandos, cmd_arquivo(CMD_CLOSE, "CLIENTES", 30));
  AST_ANEXAR(prog->paragrafos, inicio);

  Paragrafo *fim = ast_novo_paragrafo("FIM", 0, P(32));
  AST_ANEXAR(fim->comandos, ast_novo_comando(CMD_STOP_RUN, P(33)));
  AST_ANEXAR(prog->paragrafos, fim);

  return prog;
}

/* ------------------------------------------------------------------ */
/* Caso 2: programa com erros (um por regra, no minimo)                */
/* ------------------------------------------------------------------ */
static Programa *programa_invalido(void) {
  Programa *prog = ast_novo_programa("INVALIDO", P(2));

  AST_ANEXAR(prog->selects, ast_novo_select("ARQ-A", "\"a.dat\"", P(5))); /* sem FD */
  AST_ANEXAR(prog->fds, ast_novo_fd("ARQ-B", P(8)));                      /* sem SELECT */

  AST_ANEXAR(prog->itens, ast_novo_item(77, "NUM", "9(2)", VALOR_NUMERICO, "0", P(10)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "LETRAS", "A(5)", VALOR_STRING, "\"ABC\"", P(11)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "NUM", "9", VALOR_NUMERICO, "1", P(12)));      /* duplicado */
  AST_ANEXAR(prog->itens, ast_novo_item(77, "NUMERO", "9(2)", VALOR_NUMERICO, "0", P(23)));
  AST_ANEXAR(prog->itens, ast_novo_item(77, "SEMPIC", NULL, VALOR_NENHUM, NULL, P(13)));   /* sem PIC */
  AST_ANEXAR(prog->itens, ast_novo_item(77, "RUIM", "9(2)", VALOR_STRING, "\"AB\"", P(14))); /* VALUE incompativel */
  AST_ANEXAR(prog->itens, ast_novo_item(77, "GRANDE", "9(2)", VALOR_NUMERICO, "123", P(15))); /* excede PIC */
  AST_ANEXAR(prog->itens, ast_novo_item(1, "G1", NULL, VALOR_NENHUM, NULL, P(16)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "X1", "X", VALOR_STRING, "\"A\"", P(17)));
  AST_ANEXAR(prog->itens, ast_novo_item(1, "G2", NULL, VALOR_NENHUM, NULL, P(18)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "X1", "X", VALOR_STRING, "\"B\"", P(19)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "PIC-INV", "9(0)", VALOR_NENHUM, NULL, P(20))); /* PIC invalida */
  AST_ANEXAR(prog->itens, ast_novo_item(1, "G3", "X(3)", VALOR_NENHUM, NULL, P(21)));
  AST_ANEXAR(prog->itens, ast_novo_item(5, "FILHO", "X", VALOR_STRING, "\"F\"", P(22))); /* grupo com PIC */

  Paragrafo *p1 = ast_novo_paragrafo("INICIO", 0, P(30));
  AST_ANEXAR(p1->comandos, cmd_move(ident("LETRAS", 31), ident("NUMERO", 31), 31));   /* regra 1 */
  AST_ANEXAR(p1->comandos, cmd_move(str("\"ABC\"", 32), ident("NUMERO", 32), 32));    /* regra 1 (literal) */
  AST_ANEXAR(p1->comandos, cmd_salto(CMD_PERFORM, "NAOEXISTE", 33));               /* regra 3 */
  AST_ANEXAR(p1->comandos, cmd_salto(CMD_GOTO, "TAMBEM-NAO", 34));                 /* regra 3 */
  AST_ANEXAR(p1->comandos, cmd_arquivo(CMD_OPEN, "ARQ-X", 35));                    /* regra 4: sem SELECT/FD */
  AST_ANEXAR(p1->comandos, cmd_arquivo(CMD_READ, "ARQ-A", 36));                    /* regra 4: sem FD */
  AST_ANEXAR(p1->comandos, cmd_display(ident("X1", 37), 37));                      /* ambiguo (regra 2) */
  AST_ANEXAR(p1->comandos, cmd_display(ident("INEXISTENTE", 38), 38));             /* nao declarada */
  AST_ANEXAR(p1->comandos, cmd_move(num("1", 39), num("2", 39), 39));              /* destino literal */
  AST_ANEXAR(prog->paragrafos, p1);

  AST_ANEXAR(prog->paragrafos, ast_novo_paragrafo("INICIO", 0, P(40))); /* paragrafo duplicado */
  /* sem STOP RUN -> aviso */

  return prog;
}

static int verificar(const char *nome, int ok) {
  printf("[%s] %s\n", ok ? "OK" : "FALHOU", nome);
  return ok ? 0 : 1;
}

int main(void) {
  int falhas = 0;

  printf("##### CASO 1: programa valido #####\n");
  ResultadoSemantico r1 = analisar_semantica(programa_valido(), 1);
  falhas += verificar("caso 1 sem erros", !semantico_houve_erros(r1));
  falhas += verificar("caso 1 sem avisos", r1.avisos == 0);

  printf("\n##### CASO 2: programa com erros #####\n");
  ResultadoSemantico r2 = analisar_semantica(programa_invalido(), 0);
  falhas += verificar("caso 2 detecta erros", semantico_houve_erros(r2));
  printf("caso 2: %d erros, %d avisos\n", r2.erros, r2.avisos);

  return falhas ? 1 : 0;
}
