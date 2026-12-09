#include "ast.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void *alocar_zerado(size_t tamanho) {
  void *p = calloc(1, tamanho);
  if (p == NULL) {
    fprintf(stderr, "Erro: memoria insuficiente\n");
    exit(2);
  }
  return p;
}

char *ast_dup(const char *texto) {
  if (texto == NULL) {
    return NULL;
  }
  size_t n = strlen(texto) + 1;
  char *copia = alocar_zerado(n);
  memcpy(copia, texto, n);
  return copia;
}

void ast_copiar_nome(char destino[TAM_NOME], const char *origem) {
  destino[0] = '\0';
  if (origem != NULL) {
    strncpy(destino, origem, TAM_NOME - 1);
    destino[TAM_NOME - 1] = '\0';
  }
}

Programa *ast_novo_programa(const char *nome, Posicao pos) {
  Programa *p = alocar_zerado(sizeof *p);
  ast_copiar_nome(p->nome, nome);
  p->pos_id = pos;
  return p;
}

Selecao *ast_novo_select(const char *nome, const char *destino, Posicao pos) {
  Selecao *s = alocar_zerado(sizeof *s);
  ast_copiar_nome(s->nome, nome);
  s->destino = ast_dup(destino);
  s->pos = pos;
  return s;
}

DescritorArquivo *ast_novo_fd(const char *nome, Posicao pos) {
  DescritorArquivo *fd = alocar_zerado(sizeof *fd);
  ast_copiar_nome(fd->nome, nome);
  fd->pos = pos;
  return fd;
}

ItemDados *ast_novo_item(int nivel, const char *nome, const char *pic,
                         TipoValor tipo_valor, const char *valor, Posicao pos) {
  ItemDados *it = alocar_zerado(sizeof *it);
  it->nivel = nivel;
  ast_copiar_nome(it->nome, nome);
  it->pic = ast_dup(pic);
  it->tipo_valor = tipo_valor;
  it->valor = ast_dup(valor);
  it->pos = pos;
  return it;
}

Operando *ast_novo_operando(TipoOperando tipo, const char *texto, Posicao pos) {
  Operando *op = alocar_zerado(sizeof *op);
  op->tipo = tipo;
  op->texto = ast_dup(texto);
  op->pos = pos;
  return op;
}

Qualificador *ast_novo_qualificador(const char *nome) {
  Qualificador *q = alocar_zerado(sizeof *q);
  ast_copiar_nome(q->nome, nome);
  return q;
}

Comando *ast_novo_comando(TipoComando tipo, Posicao pos) {
  Comando *c = alocar_zerado(sizeof *c);
  c->tipo = tipo;
  c->pos = pos;
  return c;
}

Paragrafo *ast_novo_paragrafo(const char *nome, int eh_secao, Posicao pos) {
  Paragrafo *p = alocar_zerado(sizeof *p);
  ast_copiar_nome(p->nome, nome);
  p->eh_secao = eh_secao;
  p->pos = pos;
  return p;
}

void *ast_alocar(size_t tamanho) {
  return alocar_zerado(tamanho);
}

Expr *ast_nova_expr(TipoExpr tipo, const char *texto, Posicao pos) {
  Expr *e = alocar_zerado(sizeof *e);
  e->tipo = tipo;
  e->texto = ast_dup(texto);
  e->tamanho = texto ? (int)strlen(texto) : 0;
  e->pos = pos;
  return e;
}

Cond *ast_nova_cond(TipoCond tipo, Posicao pos) {
  Cond *c = alocar_zerado(sizeof *c);
  c->tipo = tipo;
  c->pos = pos;
  return c;
}
