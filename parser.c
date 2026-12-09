#include "parser.h"
#include "origem.h"

#include <ctype.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* Resumo das divisoes, acumulado durante a analise e impresso so no sucesso. */
typedef struct {
  char *texto;
  size_t tamanho, capacidade;
  int paragrafos, sentencas, instrucoes, itens, arquivos;
  int niveis[50], profundidade;
} Resumo;

typedef struct {
  const TokenCobol *token;
  const char *arquivo;
  jmp_buf erro;
  Resumo resumo;
  int virgula_decimal; /* SPECIAL-NAMES. DECIMAL-POINT IS COMMA. */
  int em_working;      /* declaracoes de WORKING-STORAGE ou LOCAL-STORAGE */
  int avisos;
  int sentenca;        /* numero da sentenca corrente (NEXT SENTENCE) */
  int secao_dados;     /* 0 WORKING/LOCAL, 1 FILE, 2 LINKAGE */
  ItemDados *indices;  /* INDEXED BY, anexados ao fim dos itens */

  /* AST entregue a analise semantica (ast.h). */
  Programa *programa;
  Comando **comandos;  /* lista que recebe os comandos lidos agora */
  char fd_atual[TAM_NOME];
  struct { char registro[TAM_NOME], arquivo[TAM_NOME]; } *registros;
  int n_registros, cap_registros;
} Parser;

static void anexar(Parser *p, const char *texto, size_t n) {
  Resumo *r = &p->resumo;
  if (r->tamanho + n + 1 > r->capacidade) {
    size_t capacidade = r->capacidade ? r->capacidade : 4096;
    while (r->tamanho + n + 1 > capacidade) capacidade *= 2;
    char *novo = realloc(r->texto, capacidade);
    if (!novo) {
      fprintf(stderr, "%s: memoria insuficiente\n", p->arquivo);
      longjmp(p->erro, 1);
    }
    r->texto = novo;
    r->capacidade = capacidade;
  }
  memcpy(r->texto + r->tamanho, texto, n);
  r->tamanho += n;
  r->texto[r->tamanho] = '\0';
}

static void emitir(Parser *p, int recuo, const char *formato, ...) {
  char linha[1024];
  va_list args;
  va_start(args, formato);
  int n = vsnprintf(linha, sizeof linha, formato, args);
  va_end(args);
  if (n < 0) return;
  if ((size_t)n >= sizeof linha) n = sizeof linha - 1;
  for (int i = 0; i < recuo; i++) anexar(p, "  ", 2);
  anexar(p, linha, (size_t)n);
}

/* Reproduz os tokens [inicio, fim): tokens colados no fonte (como X(15))
   continuam colados; os demais sao separados por um espaco. */
static void emitir_tokens(Parser *p, const TokenCobol *inicio, const TokenCobol *fim) {
  for (const TokenCobol *t = inicio; t < fim; t++) {
    if (t > inicio) {
      const TokenCobol *a = t - 1;
      int colado = a->linha == t->linha &&
                   t->coluna == a->coluna + (int)strlen(a->texto);
      if (!colado) anexar(p, " ", 1);
    }
    anexar(p, t->texto, strlen(t->texto));
  }
}

static void emitir_linha(Parser *p, int recuo, const char *prefixo,
                         const TokenCobol *inicio, const TokenCobol *fim) {
  emitir(p, recuo, "%s", prefixo);
  emitir_tokens(p, inicio, fim);
  anexar(p, "\n", 1);
}

static const char *const reservadas[] = {
  "PROGRAM-ID", "AUTHOR", "INSTALLATION", "DATE-WRITTEN", "DATE-COMPILED",
  "SECURITY", "REMARKS", "CONFIGURATION", "SOURCE-COMPUTER", "OBJECT-COMPUTER",
  "SPECIAL-NAMES", "DECIMAL-POINT", "COMMA", "INPUT-OUTPUT", "FILE-CONTROL",
  "SELECT", "OPTIONAL", "ASSIGN", "TO", "ORGANIZATION", "ACCESS", "MODE",
  "RECORD", "KEY", "STATUS", "LINE", "SEQUENTIAL", "INDEXED", "RELATIVE",
  "RANDOM", "DYNAMIC", "FILE", "WORKING-STORAGE", "LOCAL-STORAGE", "LINKAGE",
  "FD", "PIC", "PICTURE", "VALUE", "VALUES", "IS", "OF", "IN", "OCCURS",
  "TIMES", "BY", "REDEFINES", "FILLER", "USAGE", "COMP", "COMP-3", "BINARY",
  "SIGN", "LEADING", "TRAILING", "SEPARATE", "CHARACTER", "THRU", "THROUGH",
  "END", "PROGRAM", "USING", "FROM", "INTO", "GIVING", "ROUNDED", "REMAINDER",
  "CORRESPONDING", "END-IF", "THEN", "AND", "OR", "NOT", "EQUAL", "GREATER",
  "LESS", "THAN", "ZERO", "ZEROS", "ZEROES", "SPACE", "SPACES", "TRUE", "FALSE",
  "HIGH-VALUES", "LOW-VALUES", "FUNCTION", "UNTIL", "VARYING", "END-PERFORM",
  "INPUT", "OUTPUT", "I-O", "EXTEND", "END-READ", "END-WRITE", "END-REWRITE",
  "AT", "INVALID", "NEXT", "END-START", "WHEN", "OTHER", "END-EVALUATE",
  "ALSO", "DELIMITED", "SIZE", "WITH", "POINTER", "END-STRING", "ON",
  "OVERFLOW", "TALLYING", "REPLACING", "CONVERTING", "FOR", "ALL", "FIRST",
  "BEFORE", "AFTER", "INITIAL", "UPON", "NO", "ADVANCING", "RETURNING",
  "ADD", "SUBTRACT", "MULTIPLY", "DIVIDE", "COMPUTE", "GO", "CONTINUE", "EXIT",
  "GOBACK", "OPEN", "CLOSE", "READ", "WRITE", "REWRITE", "START", "SET",
  "EVALUATE", "STRING", "INSPECT", "INITIALIZE", "UP", "DOWN", "ARE",
  "CHARACTERS", "NUMERIC", "ALPHABETIC", "POSITIVE", "NEGATIVE",
  "ERROR", "END-ADD", "END-SUBTRACT", "END-MULTIPLY", "END-DIVIDE",
  "END-COMPUTE", "TEST", "PAGE", "LINES", "CALL", "END-CALL", "ALTER",
  "PROCEED", "SEARCH", "END-SEARCH", "EXCEPTION", "REFERENCE", "CONTENT",
  "SENTENCE", "ALPHANUMERIC", "ALTERNATE", "DUPLICATES", "DEPENDING",
  "ASCENDING", "DESCENDING", "QUOTE", "QUOTES", "HIGH-VALUE", "LOW-VALUE",
  "NULL", "NULLS", "JUSTIFIED", "JUST", "BLANK", "SYNC", "SYNCHRONIZED",
  "EXTERNAL", "GLOBAL", "RENAMES", "SD", "REPOSITORY", "I-O-CONTROL",
  "COMP-1", "COMP-2", "COMP-4", "COMP-5", "COMPUTATIONAL", "COMPUTATIONAL-1",
  "COMPUTATIONAL-2", "COMPUTATIONAL-3", "COMPUTATIONAL-4", "COMPUTATIONAL-5",
  "PACKED-DECIMAL", "INDEX", "LOCK", "COMMON", "SCREEN", "REPORT", "UNSTRING", "END-UNSTRING",
  "DELIMITER", "COUNT", "COLUMN", "COL"
};

int palavra_sintatica(const char *texto) {
  for (size_t i = 0; i < sizeof reservadas / sizeof *reservadas; i++) {
    if (!strcasecmp(texto, reservadas[i])) return RESERVADA;
  }
  return IDENTIFICADOR;
}

static int igual(const TokenCobol *t, const char *texto) {
  return t->tipo && !strcasecmp(t->texto, texto);
}

static int atual(const Parser *p, const char *texto) {
  return igual(p->token, texto);
}

static int aceitar(Parser *p, const char *texto) {
  if (!atual(p, texto)) return 0;
  p->token++;
  return 1;
}

static void erro(Parser *p, const char *esperado) {
  const TokenCobol *t = p->token;
  fprintf(stderr, "%s:%d:%d: erro sintatico: esperado %s, encontrado %s%s%s\n",
          origem_arquivo(t->linha), origem_linha(t->linha), t->coluna, esperado, t->tipo ? "'" : "",
          t->tipo ? t->texto : "fim do arquivo", t->tipo ? "'" : "");
  longjmp(p->erro, 1);
}

static void exigir(Parser *p, const char *texto) {
  if (!aceitar(p, texto)) erro(p, texto);
}

static void nome(Parser *p) {
  if (p->token->tipo != IDENTIFICADOR) erro(p, "identificador");
  p->token++;
}

static int inteiro(const TokenCobol *t) {
  return t->tipo == NUMERICO && t->texto[strspn(t->texto, "0123456789")] == '\0';
}

static int nome_paragrafo(const TokenCobol *t) {
  return t->tipo == IDENTIFICADOR || inteiro(t);
}

static void destino(Parser *p) {
  if (!nome_paragrafo(p->token)) erro(p, "nome de paragrafo ou secao");
  p->token++;
  if (aceitar(p, "OF") || aceitar(p, "IN")) nome(p);
}

/* Severidade W (secao 6): alerta que nao impede a compilacao. */
static void aviso(Parser *p, const TokenCobol *t, const char *formato, ...) {
  va_list args;
  va_start(args, formato);
  fprintf(stderr, "%s:%d:%d: aviso: ", origem_arquivo(t->linha), origem_linha(t->linha), t->coluna);
  vfprintf(stderr, formato, args);
  fputc('\n', stderr);
  va_end(args);
  p->avisos++;
}

/* A secao 2.1 descreve a Area A (colunas 8 a 11) como o lugar de divisoes,
   secoes, paragrafos e niveis 01/77. Fontes reais, inclusive os da
   disciplina, recuam os niveis 01/77 para a Area B, e compiladores como o
   GnuCOBOL os aceitam; por isso o desvio gera aviso, nao erro. */
static void area_a(Parser *p, const TokenCobol *t, const char *oque) {
  if (t->tipo && t->coluna > 11)
    aviso(p, t, "%s '%s' fora da Area A (colunas 8 a 11)", oque, t->texto);
}

static int constante(const Parser *p) {
  return p->token->tipo == NUMERICO || p->token->tipo == STRING ||
    atual(p, "ZERO") || atual(p, "ZEROS") || atual(p, "ZEROES") ||
    atual(p, "SPACE") || atual(p, "SPACES") || atual(p, "TRUE") ||
    atual(p, "FALSE") || atual(p, "HIGH-VALUES") || atual(p, "LOW-VALUES") ||
    atual(p, "HIGH-VALUE") || atual(p, "LOW-VALUE") || atual(p, "QUOTE") ||
    atual(p, "QUOTES") || atual(p, "NULL") || atual(p, "NULLS");
}

static int colados(const TokenCobol *a, const TokenCobol *b) {
  return a->linha == b->linha && b->coluna == a->coluna + (int)strlen(a->texto);
}

static Posicao posicao(const TokenCobol *t) {
  Posicao pos = {t->linha, t->coluna};
  return pos;
}

/* ------------------------------------------------------------------ */
/* Expressoes                                                          */
/* ------------------------------------------------------------------ */

static Figurativa figurativa(const TokenCobol *t) {
  if (igual(t, "SPACE") || igual(t, "SPACES")) return FIG_ESPACO;
  if (igual(t, "HIGH-VALUE") || igual(t, "HIGH-VALUES")) return FIG_ALTO;
  if (igual(t, "LOW-VALUE") || igual(t, "LOW-VALUES")) return FIG_BAIXO;
  if (igual(t, "QUOTE") || igual(t, "QUOTES")) return FIG_ASPAS;
  if (igual(t, "NULL") || igual(t, "NULLS")) return FIG_NULO;
  return FIG_ZERO;
}

/* Literal numerico, alfanumerico ou constante figurativa, com ALL opcional.
   TRUE e FALSE (SET ... TO TRUE) viram EX_PALAVRA. */
static Expr *literal(Parser *p) {
  int todos = aceitar(p, "ALL");
  if (!constante(p)) erro(p, "literal");
  const TokenCobol *t = p->token++;
  Expr *e;
  if (t->tipo == NUMERICO) {
    char texto[160];
    snprintf(texto, sizeof texto, "%s", t->texto);
    /* Com DECIMAL-POINT IS COMMA, 5,37 chega do lexer como 5 , 37. */
    if (p->virgula_decimal && atual(p, ",") && p->token[1].tipo == NUMERICO &&
        colados(t, p->token) && colados(p->token, p->token + 1)) {
      snprintf(texto, sizeof texto, "%s.%s", t->texto, p->token[1].texto);
      p->token += 2;
    }
    e = ast_nova_expr(EX_NUM, texto, posicao(t));
  } else if (t->tipo == STRING) {
    /* Sem as aspas externas; aspas duplicadas ("") valem uma. */
    size_t n = strlen(t->texto), k = 0;
    char aspa = t->texto[0];
    char *conteudo = ast_alocar(n);
    for (size_t i = 1; i + 1 < n; i++) {
      conteudo[k++] = t->texto[i];
      if (t->texto[i] == aspa && t->texto[i + 1] == aspa && i + 2 < n) i++;
    }
    e = ast_nova_expr(EX_STR, conteudo, posicao(t));
    e->tamanho = (int)k;
    free(conteudo);
  } else if (igual(t, "TRUE") || igual(t, "FALSE")) {
    e = ast_nova_expr(EX_PALAVRA, t->texto, posicao(t));
  } else {
    e = ast_nova_expr(EX_FIG, t->texto, posicao(t));
    e->figurativa = figurativa(t);
  }
  e->todos = todos;
  return e;
}

/* Nomes de funcoes intrinsecas podem coincidir com palavras reservadas
   (RANDOM, LENGTH...). */
static const TokenCobol *nome_funcao(Parser *p) {
  const TokenCobol *t = p->token;
  if (t->tipo == IDENTIFICADOR || t->tipo == RESERVADA) p->token++;
  else erro(p, "nome de funcao");
  return t;
}

static Expr *expressao(Parser *p);

/* (inicio:tamanho) de uma referencia parcial, ja depois do '(' e de inicio. */
static void referencia_parcial(Parser *p, Expr *e, Expr *inicio) {
  e->ref_inicio = inicio;
  if (!atual(p, ")")) e->ref_tamanho = expressao(p);
}

static Expr *referencia(Parser *p) {
  const TokenCobol *t = p->token;
  /* LENGTH OF X: registrador especial com o tamanho de X. */
  if (t->tipo == IDENTIFICADOR && igual(t, "LENGTH") && igual(t + 1, "OF")) {
    p->token += 2;
    Expr *e = referencia(p);
    e->tamanho_de = 1;
    return e;
  }
  nome(p);
  Expr *e = ast_nova_expr(EX_REF, t->texto, posicao(t));
  for (;;) {
    if (aceitar(p, "OF") || aceitar(p, "IN")) {
      const TokenCobol *q = p->token;
      nome(p);
      AST_ANEXAR(e->qualificadores, ast_novo_qualificador(q->texto));
    } else if (aceitar(p, "(")) {
      Expr *primeiro = expressao(p);
      if (aceitar(p, ":")) {
        referencia_parcial(p, e, primeiro);
      } else {
        AST_ANEXAR(e->indices, primeiro);
        while (!atual(p, ")")) {
          aceitar(p, ",");
          AST_ANEXAR(e->indices, expressao(p));
        }
      }
      exigir(p, ")");
    } else {
      return e;
    }
  }
}

static Expr *operando(Parser *p) {
  if (constante(p) || (atual(p, "ALL") && p->token[1].tipo != IDENTIFICADOR))
    return literal(p);
  if (aceitar(p, "ALL")) { /* ALL identificador (UNSTRING, INSPECT) */
    Expr *e = referencia(p);
    e->todos = 1;
    return e;
  }
  if (atual(p, "FUNCTION")) {
    const TokenCobol *t = p->token++;
    const TokenCobol *n = nome_funcao(p);
    Expr *e = ast_nova_expr(EX_FUNC, n->texto, posicao(t));
    /* Argumentos e/ou referencia parcial: F(A), F(A)(1:8), CURRENT-DATE(1:8) */
    int primeiro_grupo = 1;
    while (aceitar(p, "(")) {
      if (atual(p, ")")) {
        p->token++;
        primeiro_grupo = 0;
        continue;
      }
      Expr *arg;
      if (atual(p, "LEADING") || atual(p, "TRAILING")) {
        arg = ast_nova_expr(EX_PALAVRA, p->token->texto, posicao(p->token));
        p->token++;
      } else {
        arg = expressao(p);
      }
      if (aceitar(p, ":")) {
        referencia_parcial(p, e, arg);
      } else if (primeiro_grupo) {
        AST_ANEXAR(e->args, arg);
        while (!atual(p, ")")) {
          aceitar(p, ",");
          if (atual(p, "LEADING") || atual(p, "TRAILING")) {
            AST_ANEXAR(e->args, ast_nova_expr(EX_PALAVRA, p->token->texto, posicao(p->token)));
            p->token++;
          } else {
            AST_ANEXAR(e->args, expressao(p));
          }
        }
      } else {
        erro(p, ":");
      }
      exigir(p, ")");
      primeiro_grupo = 0;
    }
    return e;
  }
  return referencia(p);
}

static int operador(const Parser *p) {
  switch (p->token->tipo) {
    case MAIS: case MENOS: return 1;
    case MULTIPLICACAO: case DIVISAO: return 2;
    case POTENCIA: return 3;
    default: return 0;
  }
}

static Expr *expressao_com_precedencia(Parser *p, int minima) {
  const TokenCobol *inicio = p->token;
  int negativo = 0;
  if (!aceitar(p, "+")) negativo = aceitar(p, "-");
  Expr *e;
  if (aceitar(p, "(")) {
    e = expressao(p);
    exigir(p, ")");
  } else {
    e = operando(p);
  }
  if (negativo) {
    Expr *n = ast_nova_expr(EX_NEG, NULL, posicao(inicio));
    n->esq = e;
    e = n;
  }
  int precedencia;
  while ((precedencia = operador(p)) >= minima) {
    const TokenCobol *t = p->token++;
    Expr *b = ast_nova_expr(EX_BIN, NULL, posicao(t));
    b->op = t->tipo == MAIS ? '+' : t->tipo == MENOS ? '-' : t->tipo == MULTIPLICACAO ? '*'
          : t->tipo == DIVISAO ? '/' : '^';
    b->esq = e;
    b->dir = expressao_com_precedencia(p, precedencia + (precedencia != 3));
    e = b;
  }
  return e;
}

static Expr *expressao(Parser *p) {
  return expressao_com_precedencia(p, 1);
}

/* ------------------------------------------------------------------ */
/* Condicoes                                                           */
/* ------------------------------------------------------------------ */

static int eh_comparador(const TokenCobol *t) {
  return igual(t, "=") || igual(t, "<") || igual(t, ">") || igual(t, "EQUAL") ||
         igual(t, "GREATER") || igual(t, "LESS");
}

/* Consome um operador relacional e o escreve em rel ("=", "<", ">", "<=",
   ">=", "<>"). Devolve 0 se nao ha operador. */
static int comparador(Parser *p, char rel[3]) {
  if (aceitar(p, "=")) {
    strcpy(rel, "=");
  } else if (aceitar(p, ">")) {
    strcpy(rel, aceitar(p, "=") ? ">=" : ">");
  } else if (aceitar(p, "<")) {
    strcpy(rel, aceitar(p, "=") ? "<=" : aceitar(p, ">") ? "<>" : "<");
  } else if (aceitar(p, "EQUAL")) {
    aceitar(p, "TO");
    strcpy(rel, "=");
  } else if (atual(p, "GREATER") || atual(p, "LESS")) {
    int maior = atual(p, "GREATER");
    p->token++;
    aceitar(p, "THAN");
    int ou_igual = 0;
    if (atual(p, "OR") && igual(p->token + 1, "EQUAL")) {
      p->token += 2;
      aceitar(p, "TO");
      ou_igual = 1;
    }
    strcpy(rel, maior ? (ou_igual ? ">=" : ">") : (ou_igual ? "<=" : "<"));
  } else {
    return 0;
  }
  return 1;
}

static int eh_nome_condicao(const Parser *p, const char *nome_item) {
  for (const ItemDados *it = p->programa->itens; it; it = it->proximo) {
    if (it->nivel == 88 && !strcasecmp(it->nome, nome_item)) return 1;
  }
  return 0;
}

/* Sujeito e operador da ultima relacao, para condicoes abreviadas:
   A = 1 OR 2  ->  A = 1 OR A = 2;   A > 1 AND < 5  ->  A > 1 AND A < 5. */
typedef struct {
  Expr *sujeito;
  char rel[3];
  int negado;
} Abreviacao;

static Cond *nova_relacao(Expr *esq, const char *rel, Expr *dir, int negado, Posicao pos) {
  Cond *c = ast_nova_cond(CD_REL, pos);
  c->esq = esq;
  c->dir = dir;
  snprintf(c->rel, sizeof c->rel, "%s", rel);
  if (!negado) return c;
  Cond *n = ast_nova_cond(CD_NAO, pos);
  n->a = c;
  return n;
}

static Cond *cond_ou(Parser *p, Abreviacao *ab);

static const char *const classes[] = {
  "NUMERIC", "ALPHABETIC", "ALPHABETIC-UPPER", "ALPHABETIC-LOWER", "POSITIVE",
  "NEGATIVE"
};

static int classe_atual(const Parser *p, int is_ou_not) {
  for (size_t i = 0; i < sizeof classes / sizeof *classes; i++) {
    if (atual(p, classes[i])) return 1;
  }
  return is_ou_not && atual(p, "ZERO");
}

/* Completa a condicao que comeca com a expressao esq. */
static Cond *relacao(Parser *p, Expr *esq, Abreviacao *ab, const TokenCobol *inicio) {
  int is = aceitar(p, "IS");
  int nao = aceitar(p, "NOT");
  char rel[3];
  if (comparador(p, rel)) {
    Expr *dir = expressao(p);
    ab->sujeito = esq;
    strcpy(ab->rel, rel);
    ab->negado = nao;
    return nova_relacao(esq, rel, dir, nao, posicao(inicio));
  }
  if (classe_atual(p, is || nao)) {
    Cond *c = ast_nova_cond(CD_CLASSE, posicao(inicio));
    c->esq = esq;
    snprintf(c->classe, sizeof c->classe, "%s", p->token->texto);
    for (char *s = c->classe; *s; s++) *s = (char)toupper((unsigned char)*s);
    p->token++;
    if (!nao) return c;
    Cond *n = ast_nova_cond(CD_NAO, c->pos);
    n->a = c;
    return n;
  }
  if (is || nao) erro(p, "comparacao ou teste de classe");
  /* Operando isolado: nome de condicao (88) ou objeto de relacao abreviada. */
  if (ab->sujeito && !(esq->tipo == EX_REF && eh_nome_condicao(p, esq->texto)))
    return nova_relacao(ab->sujeito, ab->rel, esq, ab->negado, posicao(inicio));
  Cond *c = ast_nova_cond(CD_NOME, posicao(inicio));
  c->esq = esq;
  return c;
}

static Cond *cond_primaria(Parser *p, Abreviacao *ab) {
  const TokenCobol *inicio = p->token;
  /* Relacao abreviada sem sujeito: A > 1 AND < 5 */
  if (ab->sujeito && eh_comparador(p->token)) {
    char rel[3];
    comparador(p, rel);
    Expr *dir = expressao(p);
    return nova_relacao(ab->sujeito, rel, dir, 0, posicao(inicio));
  }
  if (atual(p, "(")) {
    /* "(" abre uma subcondicao ou uma expressao aritmetica: (A + B) > C.
       Tenta a subcondicao e recua se o que segue o ")" continuar uma
       expressao ou relacao. */
    p->token++;
    Abreviacao interna = {0};
    Cond *c = cond_ou(p, &interna);
    if (atual(p, ")")) {
      const TokenCobol *depois = p->token + 1;
      int continua = eh_comparador(depois) || igual(depois, "IS") ||
                     (igual(depois, "NOT") && eh_comparador(depois + 1)) ||
                     depois->tipo == MAIS || depois->tipo == MENOS ||
                     depois->tipo == MULTIPLICACAO || depois->tipo == DIVISAO ||
                     depois->tipo == POTENCIA;
      if (!continua) {
        p->token++;
        return c;
      }
    }
    p->token = inicio;
  }
  Expr *esq = expressao(p);
  return relacao(p, esq, ab, inicio);
}

static Cond *cond_nao(Parser *p, Abreviacao *ab) {
  const TokenCobol *inicio = p->token;
  if (atual(p, "NOT") && !eh_comparador(p->token + 1)) {
    p->token++;
    Cond *c = ast_nova_cond(CD_NAO, posicao(inicio));
    c->a = cond_nao(p, ab);
    return c;
  }
  return cond_primaria(p, ab);
}

static Cond *cond_e(Parser *p, Abreviacao *ab) {
  Cond *a = cond_nao(p, ab);
  while (atual(p, "AND")) {
    const TokenCobol *t = p->token++;
    Cond *c = ast_nova_cond(CD_E, posicao(t));
    c->a = a;
    c->b = cond_nao(p, ab);
    a = c;
  }
  return a;
}

static Cond *cond_ou(Parser *p, Abreviacao *ab) {
  Cond *a = cond_e(p, ab);
  while (atual(p, "OR")) {
    const TokenCobol *t = p->token++;
    Cond *c = ast_nova_cond(CD_OU, posicao(t));
    c->a = a;
    c->b = cond_e(p, ab);
    a = c;
  }
  return a;
}

static Cond *condicao(Parser *p) {
  Abreviacao ab = {0};
  return cond_ou(p, &ab);
}

/* ------------------------------------------------------------------ */
/* Ponte com a analise semantica                                       */
/* ------------------------------------------------------------------ */

static void verificar_expr(Comando *c, Expr *e) {
  if (!c || !e) return;
  Verificar *v = ast_alocar(sizeof *v);
  v->expr = e;
  AST_ANEXAR(c->verificar, v);
}

static void verificar_cond(Comando *c, Cond *cond) {
  if (!c || !cond) return;
  Verificar *v = ast_alocar(sizeof *v);
  v->cond = cond;
  AST_ANEXAR(c->verificar, v);
}

/* Operando simples para a semantica (literal, figurativa ou identificador);
   NULL para expressoes, funcoes e LENGTH OF. */
static Operando *operando_de_expr(const Expr *e) {
  switch (e->tipo) {
    case EX_NUM:
      return ast_novo_operando(OP_NUM_LIT, e->texto, e->pos);
    case EX_STR: {
      size_t n = strlen(e->texto);
      char *texto = ast_alocar(n + 3);
      texto[0] = '"';
      memcpy(texto + 1, e->texto, n);
      texto[n + 1] = '"';
      Operando *op = ast_novo_operando(OP_STR_LIT, texto, e->pos);
      free(texto);
      return op;
    }
    case EX_FIG:
      switch (e->figurativa) {
        case FIG_ZERO: return ast_novo_operando(OP_NUM_LIT, "0", e->pos);
        case FIG_ESPACO: return ast_novo_operando(OP_STR_LIT, "\" \"", e->pos);
        case FIG_ASPAS: return ast_novo_operando(OP_STR_LIT, "'\"'", e->pos);
        default: return ast_novo_operando(OP_STR_LIT, "\"\"", e->pos); /* sem tamanho */
      }
    case EX_REF: {
      if (e->tamanho_de) return NULL;
      Operando *op = ast_novo_operando(OP_IDENT, e->texto, e->pos);
      op->qualificadores = e->qualificadores;
      return op;
    }
    default:
      return NULL;
  }
}

/* Entrega e a semantica: como Operando na lista (se simples) ou, se nao,
   em "verificar". Subscritos e referencia parcial vao para "verificar". */
static void para_semantica(Comando *c, Expr *e, Operando **lista) {
  Operando *op = lista ? operando_de_expr(e) : NULL;
  if (!op) {
    verificar_expr(c, e);
    return;
  }
  AST_ANEXAR(*lista, op);
  for (Expr *i = e->indices; i; i = i->proximo) verificar_expr(c, i);
  verificar_expr(c, e->ref_inicio);
  verificar_expr(c, e->ref_tamanho);
}

/* Folhas de uma expressao aritmetica para a semantica (COMPUTE). */
static void operandos_da_expressao(Comando *c, Expr *e) {
  if (!e) return;
  if (e->tipo == EX_BIN) {
    operandos_da_expressao(c, e->esq);
    operandos_da_expressao(c, e->dir);
  } else if (e->tipo == EX_NEG) {
    operandos_da_expressao(c, e->esq);
  } else {
    para_semantica(c, e, &c->operandos);
  }
}

/* ------------------------------------------------------------------ */
/* Comandos                                                            */
/* ------------------------------------------------------------------ */

static int rotulo(const TokenCobol *t) {
  return nome_paragrafo(t) &&
         (igual(t + 1, ".") || igual(t + 1, "SECTION"));
}

static int inicia_operando(const Parser *p) {
  if (p->token->coluna <= 11 && rotulo(p->token)) return 0;
  return p->token->tipo == IDENTIFICADOR || constante(p) ||
         atual(p, "FUNCTION") || atual(p, "ALL");
}

static int continua_referencias(const Parser *p) {
  return (p->token->tipo == IDENTIFICADOR &&
          !(p->token->coluna <= 11 && rotulo(p->token))) ||
         atual(p, ",") || atual(p, ";");
}

/* Lista de operandos (DISPLAY, STRING...): devolvida encadeada. */
static Expr *operandos(Parser *p) {
  if (!inicia_operando(p)) erro(p, "identificador ou literal");
  Expr *lista = NULL;
  AST_ANEXAR(lista, operando(p));
  while (inicia_operando(p) || atual(p, ",") || atual(p, ";")) {
    if (!aceitar(p, ",")) aceitar(p, ";");
    AST_ANEXAR(lista, operando(p));
  }
  return lista;
}

/* Lista de referencias com ROUNDED opcional depois de cada uma. */
static Expr *referencias(Parser *p, int com_rounded) {
  Expr *lista = NULL;
  do {
    if (!aceitar(p, ",")) aceitar(p, ";");
    Expr *e = referencia(p);
    if (com_rounded && aceitar(p, "ROUNDED")) e->arredondar = 1;
    AST_ANEXAR(lista, e);
  } while (continua_referencias(p));
  return lista;
}

/* Cria o comando e o anexa a lista corrente (paragrafo, THEN, ELSE, corpo). */
static Comando *novo_comando(Parser *p, TipoComando tipo, const TokenCobol *verbo) {
  Comando *c = ast_novo_comando(tipo, posicao(verbo));
  c->sentenca = p->sentenca;
  if (p->comandos) AST_ANEXAR(*p->comandos, c);
  return c;
}

/* WRITE/REWRITE recebem o registro; a AST (e a regra 4) usa o arquivo. */
static const char *arquivo_do_registro(const Parser *p, const char *registro) {
  for (int i = 0; i < p->n_registros; i++) {
    if (!strcasecmp(p->registros[i].registro, registro)) return p->registros[i].arquivo;
  }
  return registro;
}

static void instrucao(Parser *p);

static int inicio_instrucao(const Parser *p) {
  static const char *const verbos[] = {
    "DISPLAY", "ACCEPT", "MOVE", "IF", "STOP", "PERFORM", "GO", "ADD",
    "SUBTRACT", "MULTIPLY", "DIVIDE", "COMPUTE", "OPEN", "CLOSE", "READ",
    "WRITE", "REWRITE", "START", "SET", "EVALUATE", "STRING", "INSPECT",
    "INITIALIZE", "CONTINUE", "EXIT", "GOBACK", "CALL", "ALTER", "SEARCH", "UNSTRING"
  };
  for (size_t i = 0; i < sizeof verbos / sizeof *verbos; i++) {
    if (atual(p, verbos[i])) return 1;
  }
  return atual(p, "NEXT") && igual(p->token + 1, "SENTENCE");
}

static void bloco(Parser *p) {
  if (!inicio_instrucao(p)) erro(p, "instrucao");
  do instrucao(p); while (inicio_instrucao(p));
}

/* Le um bloco de instrucoes para a lista indicada. */
static void bloco_em(Parser *p, Comando **lista) {
  Comando **anterior = p->comandos;
  p->comandos = lista;
  bloco(p);
  p->comandos = anterior;
}

static void perform(Parser *p, Comando *c) {
  int externo = nome_paragrafo(p->token) && !igual(p->token + 1, "TIMES");
  if (externo) {
    ast_copiar_nome(c->alvo, p->token->texto);
    destino(p);
    if (aceitar(p, "THRU") || aceitar(p, "THROUGH")) {
      ast_copiar_nome(c->alvo_ate, p->token->texto);
      destino(p);
    }
  }
  c->em_linha = !externo;
  if (aceitar(p, "WITH")) {
    exigir(p, "TEST");
    if (aceitar(p, "AFTER")) c->teste_depois = 1;
    else exigir(p, "BEFORE");
  }
  if (aceitar(p, "VARYING")) {
    do {
      Variacao *v = ast_alocar(sizeof *v);
      v->var = referencia(p);
      exigir(p, "FROM");
      v->de = operando(p);
      exigir(p, "BY");
      v->passo = operando(p);
      exigir(p, "UNTIL");
      v->ate = condicao(p);
      verificar_expr(c, v->var);
      verificar_expr(c, v->de);
      verificar_expr(c, v->passo);
      verificar_cond(c, v->ate);
      AST_ANEXAR(c->variacoes, v);
    } while (aceitar(p, "AFTER"));
  } else if (aceitar(p, "UNTIL")) {
    c->condicao = condicao(p);
    verificar_cond(c, c->condicao);
  } else if ((p->token->tipo == NUMERICO || p->token->tipo == IDENTIFICADOR) &&
             igual(p->token + 1, "TIMES")) {
    c->expr = operando(p);
    exigir(p, "TIMES");
    verificar_expr(c, c->expr);
  }
  if (!externo) {
    bloco_em(p, &c->corpo);
    exigir(p, "END-PERFORM");
  }
}

/* [NOT] ON SIZE ERROR das instrucoes aritmeticas. */
static void tratamento_tamanho(Parser *p, Comando *c) {
  while (atual(p, "SIZE") || (atual(p, "ON") && igual(p->token + 1, "SIZE")) ||
         (atual(p, "NOT") && (igual(p->token + 1, "ON") ||
                              igual(p->token + 1, "SIZE")))) {
    int nao = aceitar(p, "NOT");
    aceitar(p, "ON");
    exigir(p, "SIZE");
    exigir(p, "ERROR");
    bloco_em(p, nao ? &c->corpo_nao : &c->corpo);
  }
}

static TipoComando comando_aritmetico(const char *verbo) {
  if (!strcasecmp(verbo, "ADD")) return CMD_ADD;
  if (!strcasecmp(verbo, "SUBTRACT")) return CMD_SUBTRACT;
  if (!strcasecmp(verbo, "MULTIPLY")) return CMD_MULTIPLY;
  return CMD_DIVIDE;
}

/* ADD/SUBTRACT/MULTIPLY/DIVIDE.
     lidos: valores da primeira lista (somados em ADD e SUBTRACT)
     expr:  com GIVING, a segunda lista (TO/FROM/BY/INTO ...), so lida
     alvos: itens que recebem o resultado; resto: REMAINDER
     opcao: DIVIDE INTO (1) ou BY (2); CORRESPONDING (3)
   Para a semantica: operandos = valores lidos; destino = alvos e resto. */
static void aritmetica(Parser *p, Comando *c, const char *verbo) {
  const char *preposicao = "BY";
  if (!strcasecmp(verbo, "ADD")) preposicao = "TO";
  if (!strcasecmp(verbo, "SUBTRACT")) preposicao = "FROM";
  if (!strcasecmp(verbo, "DIVIDE")) {
    c->lidos = operando(p);
    c->opcao = aceitar(p, "INTO") ? 1 : (exigir(p, "BY"), 2);
  } else {
    if (aceitar(p, "CORRESPONDING")) c->opcao = 3;
    c->lidos = operandos(p);
    /* ADD A B GIVING C: no COBOL-85 o TO e opcional na forma GIVING. */
    if (strcasecmp(verbo, "ADD") || !atual(p, "GIVING")) exigir(p, preposicao);
  }
  Expr *segunda = NULL;
  if (!atual(p, "GIVING")) {
    Expr *e = operando(p);
    if (aceitar(p, "ROUNDED")) e->arredondar = 1;
    AST_ANEXAR(segunda, e);
    while (p->token->tipo == IDENTIFICADOR &&
           !(p->token->coluna <= 11 && rotulo(p->token))) {
      e = referencia(p);
      if (aceitar(p, "ROUNDED")) e->arredondar = 1;
      AST_ANEXAR(segunda, e);
    }
  }
  c->com_giving = aceitar(p, "GIVING");
  if (c->com_giving) {
    c->expr = segunda;
    do {
      Expr *e = referencia(p);
      if (aceitar(p, "ROUNDED")) e->arredondar = 1;
      AST_ANEXAR(c->alvos, e);
    } while (p->token->tipo == IDENTIFICADOR &&
             !(p->token->coluna <= 11 && rotulo(p->token)));
  } else {
    c->alvos = segunda;
  }
  if (aceitar(p, "REMAINDER")) c->resto = referencia(p);

  for (Expr *e = c->lidos; e; e = e->proximo) para_semantica(c, e, &c->operandos);
  for (Expr *e = c->expr; e; e = e->proximo) para_semantica(c, e, &c->operandos);
  for (Expr *e = c->alvos; e; e = e->proximo) para_semantica(c, e, &c->destino);
  if (c->resto) para_semantica(c, c->resto, &c->destino);
  if (c->opcao == 3) {
    /* CORRESPONDING opera sobre grupos, campo a campo: sem verificacao de
       tipos (os operandos sao grupos). */
    c->operandos = NULL;
    c->destino = NULL;
    for (Expr *e = c->lidos; e; e = e->proximo) verificar_expr(c, e);
    for (Expr *e = c->alvos; e; e = e->proximo) verificar_expr(c, e);
    c->tipo = CMD_NAO_SUPORTADO;
    snprintf(c->texto, sizeof c->texto, "%s CORRESPONDING", verbo);
  }
  tratamento_tamanho(p, c);
  char fim[32];
  snprintf(fim, sizeof fim, "END-%s", verbo);
  aceitar(p, fim);
}

/* AT END / NOT AT END / INVALID KEY / NOT INVALID KEY */
static void tratamento_arquivo(Parser *p, Comando *c) {
  while (atual(p, "AT") || atual(p, "INVALID") || atual(p, "END") ||
         (atual(p, "NOT") && (igual(p->token + 1, "AT") || igual(p->token + 1, "END") ||
                              igual(p->token + 1, "INVALID")))) {
    int nao = aceitar(p, "NOT");
    if (aceitar(p, "AT") || atual(p, "END")) {
      exigir(p, "END");
    } else {
      exigir(p, "INVALID");
      aceitar(p, "KEY");
    }
    bloco_em(p, nao ? &c->corpo_nao : &c->corpo);
  }
}

/* [NOT] ON OVERFLOW de STRING e UNSTRING. */
static void tratamento_estouro(Parser *p, Comando *c) {
  while (atual(p, "ON") || atual(p, "OVERFLOW") ||
         (atual(p, "NOT") && (igual(p->token + 1, "ON") ||
                              igual(p->token + 1, "OVERFLOW")))) {
    int nao = aceitar(p, "NOT");
    aceitar(p, "ON");
    exigir(p, "OVERFLOW");
    bloco_em(p, nao ? &c->corpo_nao : &c->corpo);
  }
}

/* BEFORE|AFTER INITIAL valor (INSPECT) */
static void limite_inspect(Parser *p, int *limite, Expr **valor, Comando *c) {
  if (atual(p, "BEFORE") || atual(p, "AFTER")) {
    *limite = atual(p, "BEFORE") ? 1 : 2;
    p->token++;
    aceitar(p, "INITIAL");
    *valor = operando(p);
    verificar_expr(c, *valor);
  }
}

static void inspect(Parser *p, Comando *c) {
  c->expr = operando(p);
  verificar_expr(c, c->expr);
  if (aceitar(p, "CONVERTING")) {
    c->conversao_de = operando(p);
    exigir(p, "TO");
    c->conversao_para = operando(p);
    verificar_expr(c, c->conversao_de);
    verificar_expr(c, c->conversao_para);
    limite_inspect(p, &c->conversao_limite, &c->conversao_limite_valor, c);
    return;
  }
  if (aceitar(p, "TALLYING")) {
    do {
      Expr *contador = referencia(p);
      verificar_expr(c, contador);
      exigir(p, "FOR");
      do {
        ItemInspect *it = ast_alocar(sizeof *it);
        it->contador = contador;
        if (aceitar(p, "CHARACTERS")) {
          it->tipo = INS_CARACTERES;
        } else {
          if (aceitar(p, "ALL")) it->tipo = INS_TODOS;
          else exigir(p, "LEADING"), it->tipo = INS_INICIAIS;
          it->valor = operando(p);
          verificar_expr(c, it->valor);
        }
        limite_inspect(p, &it->limite, &it->limite_valor, c);
        AST_ANEXAR(c->inspecoes, it);
      } while (atual(p, "ALL") || atual(p, "LEADING") || atual(p, "CHARACTERS"));
    } while (p->token->tipo == IDENTIFICADOR && igual(p->token + 1, "FOR"));
    if (!atual(p, "REPLACING")) return;
  }
  exigir(p, "REPLACING");
  do {
    ItemInspect *it = ast_alocar(sizeof *it);
    if (aceitar(p, "CHARACTERS")) {
      it->tipo = INS_CARACTERES;
    } else {
      if (aceitar(p, "ALL")) it->tipo = INS_TODOS;
      else if (aceitar(p, "LEADING")) it->tipo = INS_INICIAIS;
      else exigir(p, "FIRST"), it->tipo = INS_PRIMEIRO;
      it->valor = operando(p);
      verificar_expr(c, it->valor);
    }
    exigir(p, "BY");
    it->por = operando(p);
    verificar_expr(c, it->por);
    limite_inspect(p, &it->limite, &it->limite_valor, c);
    AST_ANEXAR(c->inspecoes, it);
  } while (atual(p, "ALL") || atual(p, "LEADING") ||
           atual(p, "FIRST") || atual(p, "CHARACTERS"));
}

/* Extensao do GnuCOBOL para tela: AT LINE n COLUMN m, ou AT nnnn (ignorada). */
static void posicao_tela(Parser *p) {
  if (!aceitar(p, "AT")) return;
  if (!atual(p, "LINE") && !atual(p, "COLUMN") && !atual(p, "COL")) {
    operando(p);
    return;
  }
  while (aceitar(p, "LINE") || aceitar(p, "COLUMN") || aceitar(p, "COL")) {
    aceitar(p, "NUMBER");
    operando(p);
  }
}

/* EVALUATE: sujeito (ou objeto de WHEN quando "quando" != 0). */
/* WHEN que comeca por operador ou teste de classe (WHEN LESS 18, WHEN > 5,
   WHEN IS NOT NUMERIC): condicao parcial, completada com o sujeito. Aceito
   como no GnuCOBOL, porque fontes reais usam (ex.: CAD0002A). */
static int condicao_parcial(Parser *p) {
  if (eh_comparador(p->token) || atual(p, "IS")) return 1;
  if (!atual(p, "NOT")) return classe_atual(p, 0);
  p->token++;
  int sim = eh_comparador(p->token) || atual(p, "IS") || classe_atual(p, 1);
  p->token--;
  return sim;
}

static Objeto *objeto_evaluate(Parser *p, int quando, const Objeto *sujeito) {
  Objeto *o = ast_alocar(sizeof *o);
  if (quando && aceitar(p, "ANY")) {
    o->tipo = OBJ_QUALQUER;
    return o;
  }
  if (aceitar(p, "TRUE")) {
    o->tipo = OBJ_VERDADE;
    return o;
  }
  if (aceitar(p, "FALSE")) {
    o->tipo = OBJ_FALSO;
    return o;
  }
  if (quando && sujeito && sujeito->tipo == OBJ_VALOR && condicao_parcial(p)) {
    Abreviacao ab = {0};
    o->tipo = OBJ_COND;
    o->cond = relacao(p, sujeito->de, &ab, p->token);
    return o;
  }
  Cond *c = condicao(p);
  if (c->tipo == CD_NAO && c->a->tipo == CD_NOME && quando) {
    o->negado = 1;
    c = c->a;
  }
  if (c->tipo == CD_NOME) {
    o->tipo = OBJ_VALOR;
    o->de = c->esq;
    if (quando && (aceitar(p, "THRU") || aceitar(p, "THROUGH"))) o->ate = expressao(p);
  } else {
    o->tipo = OBJ_COND;
    o->cond = c;
  }
  return o;
}

static void verificar_objeto(Comando *c, const Objeto *o) {
  verificar_expr(c, o->de);
  verificar_expr(c, o->ate);
  verificar_cond(c, o->cond);
}

static void evaluate(Parser *p, Comando *c) {
  do {
    Objeto *o = objeto_evaluate(p, 0, NULL);
    verificar_objeto(c, o);
    AST_ANEXAR(c->sujeitos, o);
  } while (aceitar(p, "ALSO"));
  exigir(p, "WHEN");
  do {
    Quando *q = ast_alocar(sizeof *q);
    if (aceitar(p, "OTHER")) {
      q->outro = 1;
    } else {
      const Objeto *sujeito = c->sujeitos;
      do {
        Objeto *o = objeto_evaluate(p, 1, sujeito);
        if (sujeito) sujeito = sujeito->proximo;
        verificar_objeto(c, o);
        AST_ANEXAR(q->objetos, o);
      } while (aceitar(p, "ALSO"));
    }
    AST_ANEXAR(c->quandos, q);
    if (!atual(p, "WHEN")) bloco_em(p, &q->comandos);
  } while (aceitar(p, "WHEN"));
  aceitar(p, "END-EVALUATE");
}

static void instrucao(Parser *p) {
  const TokenCobol *inicio = p->token;
  const char *verbo = p->token->texto;
  if (aceitar(p, "DISPLAY")) {
    Comando *c = novo_comando(p, CMD_DISPLAY, inicio);
    c->lidos = operandos(p);
    for (Expr *e = c->lidos; e; e = e->proximo) para_semantica(c, e, &c->operandos);
    posicao_tela(p);
    if (aceitar(p, "UPON")) nome(p);
    if (aceitar(p, "WITH") || atual(p, "NO")) {
      exigir(p, "NO");
      exigir(p, "ADVANCING");
      c->opcao = 1;
    }
  } else if (aceitar(p, "ACCEPT")) {
    Comando *c = novo_comando(p, CMD_ACCEPT, inicio);
    c->expr = referencia(p);
    para_semantica(c, c->expr, &c->destino);
    posicao_tela(p);
    if (aceitar(p, "FROM")) {
      const TokenCobol *origem = p->token;
      nome(p);
      int longo = atual(p, "YYYYMMDD") || atual(p, "YYYYDDD");
      if (longo) p->token++;
      if (igual(origem, "DATE")) c->opcao = longo ? ACEITAR_DATA_LONGA : ACEITAR_DATA;
      else if (igual(origem, "DAY")) c->opcao = longo ? ACEITAR_DIA_LONGO : ACEITAR_DIA;
      else if (igual(origem, "TIME")) c->opcao = ACEITAR_HORA;
      else if (igual(origem, "DAY-OF-WEEK")) c->opcao = ACEITAR_DIA_DA_SEMANA;
    }
  } else if (aceitar(p, "MOVE")) {
    Comando *c = novo_comando(p, CMD_MOVE, inicio);
    if (aceitar(p, "CORRESPONDING")) c->opcao = 1;
    c->expr = operando(p);
    para_semantica(c, c->expr, &c->origem);
    exigir(p, "TO");
    c->alvos = referencias(p, 0);
    for (Expr *e = c->alvos; e; e = e->proximo) para_semantica(c, e, &c->destino);
    if (c->opcao == 1) {
      c->tipo = CMD_NAO_SUPORTADO;
      snprintf(c->texto, sizeof c->texto, "MOVE CORRESPONDING");
      c->origem = c->destino = NULL;
      verificar_expr(c, c->expr);
      for (Expr *e = c->alvos; e; e = e->proximo) verificar_expr(c, e);
    }
  } else if (aceitar(p, "IF")) {
    Comando *c = novo_comando(p, CMD_IF, inicio);
    c->condicao = condicao(p);
    verificar_cond(c, c->condicao);
    aceitar(p, "THEN");
    bloco_em(p, &c->entao);
    if (aceitar(p, "ELSE")) bloco_em(p, &c->senao);
    /* Sem END-IF, o IF termina no ponto ou no terminador da instrucao que
       o contem (por exemplo END-PERFORM); quem chamou valida o que segue. */
    aceitar(p, "END-IF");
  } else if (aceitar(p, "STOP")) {
    exigir(p, "RUN");
    novo_comando(p, CMD_STOP_RUN, inicio);
  } else if (aceitar(p, "PERFORM")) {
    perform(p, novo_comando(p, CMD_PERFORM, inicio));
  } else if (aceitar(p, "GO")) {
    aceitar(p, "TO");
    ast_copiar_nome(novo_comando(p, CMD_GOTO, inicio)->alvo, p->token->texto);
    destino(p);
  } else if (aceitar(p, "ADD") || aceitar(p, "SUBTRACT") ||
             aceitar(p, "MULTIPLY") || aceitar(p, "DIVIDE")) {
    aritmetica(p, novo_comando(p, comando_aritmetico(verbo), inicio), verbo);
  } else if (aceitar(p, "COMPUTE")) {
    Comando *c = novo_comando(p, CMD_COMPUTE, inicio);
    c->alvos = referencias(p, 1);
    for (Expr *e = c->alvos; e; e = e->proximo) para_semantica(c, e, &c->destino);
    if (!aceitar(p, "=")) exigir(p, "EQUAL");
    c->expr = expressao(p);
    operandos_da_expressao(c, c->expr);
    tratamento_tamanho(p, c);
    aceitar(p, "END-COMPUTE");
  } else if (aceitar(p, "OPEN")) {
    do {
      int modo;
      if (aceitar(p, "INPUT")) modo = ABRIR_ENTRADA;
      else if (aceitar(p, "OUTPUT")) modo = ABRIR_SAIDA;
      else if (aceitar(p, "I-O")) modo = ABRIR_ES;
      else if (aceitar(p, "EXTEND")) modo = ABRIR_EXTENSAO;
      else erro(p, "modo de abertura");
      /* Um comando por arquivo: OPEN INPUT A B gera OPEN A e OPEN B. */
      for (Expr *e = referencias(p, 0); e; e = e->proximo) {
        Comando *c = novo_comando(p, CMD_OPEN, inicio);
        c->pos = e->pos;
        c->opcao = modo;
        ast_copiar_nome(c->arquivo, e->texto);
      }
    } while (atual(p, "INPUT") || atual(p, "OUTPUT") ||
             atual(p, "I-O") || atual(p, "EXTEND"));
  } else if (aceitar(p, "CLOSE")) {
    for (Expr *e = referencias(p, 0); e; e = e->proximo) {
      Comando *c = novo_comando(p, CMD_CLOSE, inicio);
      c->pos = e->pos;
      ast_copiar_nome(c->arquivo, e->texto);
    }
    if (aceitar(p, "WITH")) exigir(p, "LOCK");
  } else if (aceitar(p, "INITIALIZE")) {
    Comando *c = novo_comando(p, CMD_INITIALIZE, inicio);
    c->alvos = referencias(p, 0);
    for (Expr *e = c->alvos; e; e = e->proximo) verificar_expr(c, e);
    if (aceitar(p, "REPLACING")) {
      do {
        Expr *s = ast_nova_expr(EX_PALAVRA, p->token->texto, posicao(p->token));
        p->token++; /* categoria: ALPHANUMERIC, NUMERIC, ALPHABETIC... */
        aceitar(p, "DATA");
        exigir(p, "BY");
        s->esq = operando(p);
        verificar_expr(c, s->esq);
        AST_ANEXAR(c->substituicoes, s);
      } while (atual(p, "ALPHANUMERIC") || atual(p, "NUMERIC") ||
               atual(p, "ALPHABETIC") || atual(p, "ALPHANUMERIC-EDITED") ||
               atual(p, "NUMERIC-EDITED") || atual(p, "NATIONAL"));
    }
  } else if (aceitar(p, "READ")) {
    Comando *c = novo_comando(p, CMD_READ, inicio);
    const TokenCobol *arquivo = p->token;
    nome(p);
    ast_copiar_nome(c->arquivo, arquivo->texto);
    c->pos = posicao(arquivo);
    if (aceitar(p, "NEXT")) aceitar(p, "RECORD");
    else aceitar(p, "RECORD");
    if (aceitar(p, "INTO")) {
      c->expr = referencia(p);
      verificar_expr(c, c->expr);
    }
    if (aceitar(p, "KEY")) {
      aceitar(p, "IS");
      verificar_expr(c, referencia(p));
    }
    tratamento_arquivo(p, c);
    aceitar(p, "END-READ");
  } else if (aceitar(p, "WRITE") || aceitar(p, "REWRITE")) {
    int escrever = !strcasecmp(verbo, "WRITE");
    Comando *c = novo_comando(p, escrever ? CMD_WRITE : CMD_REWRITE, inicio);
    c->alvos = referencia(p);
    verificar_expr(c, c->alvos);
    ast_copiar_nome(c->arquivo, arquivo_do_registro(p, c->alvos->texto));
    if (aceitar(p, "FROM")) {
      c->expr = operando(p);
      verificar_expr(c, c->expr);
    }
    if (atual(p, "BEFORE") || atual(p, "AFTER")) {
      c->opcao = atual(p, "BEFORE") ? 1 : 2;
      p->token++;
      aceitar(p, "ADVANCING");
      if (aceitar(p, "PAGE")) {
        c->pagina = 1;
      } else {
        c->avanco = operando(p);
        verificar_expr(c, c->avanco);
        if (!aceitar(p, "LINES")) aceitar(p, "LINE");
      }
    }
    tratamento_arquivo(p, c);
    aceitar(p, escrever ? "END-WRITE" : "END-REWRITE");
  } else if (aceitar(p, "START")) {
    Comando *c = novo_comando(p, CMD_NAO_SUPORTADO, inicio);
    snprintf(c->texto, sizeof c->texto, "START");
    verificar_expr(c, referencia(p));
    if (aceitar(p, "KEY")) {
      aceitar(p, "IS");
      char rel[3];
      if (!comparador(p, rel)) erro(p, "comparador");
      verificar_expr(c, referencia(p));
    }
    tratamento_arquivo(p, c);
    aceitar(p, "END-START");
  } else if (aceitar(p, "SET")) {
    Comando *c = novo_comando(p, CMD_SET, inicio);
    c->alvos = referencias(p, 0);
    for (Expr *e = c->alvos; e; e = e->proximo) verificar_expr(c, e);
    if (aceitar(p, "UP")) {
      exigir(p, "BY");
      c->opcao = SET_SOMAR;
    } else if (aceitar(p, "DOWN")) {
      exigir(p, "BY");
      c->opcao = SET_SUBTRAIR;
    } else {
      exigir(p, "TO");
      c->opcao = atual(p, "TRUE") ? SET_VERDADEIRO : SET_PARA;
    }
    c->expr = operando(p);
    if (c->opcao != SET_VERDADEIRO) verificar_expr(c, c->expr);
  } else if (aceitar(p, "EVALUATE")) {
    evaluate(p, novo_comando(p, CMD_EVALUATE, inicio));
  } else if (aceitar(p, "STRING")) {
    Comando *c = novo_comando(p, CMD_STRING, inicio);
    do {
      Expr *itens = operandos(p);
      Expr *delimitador = NULL;
      if (aceitar(p, "DELIMITED")) {
        aceitar(p, "BY");
        if (!aceitar(p, "SIZE")) delimitador = operando(p);
      }
      verificar_expr(c, delimitador);
      for (Expr *e = itens; e;) {
        Expr *seguinte = e->proximo;
        e->proximo = NULL;
        ParteString *parte = ast_alocar(sizeof *parte);
        parte->valor = e;
        parte->delimitador = delimitador;
        AST_ANEXAR(c->partes, parte);
        verificar_expr(c, e);
        e = seguinte;
      }
    } while (inicia_operando(p));
    exigir(p, "INTO");
    c->alvos = referencia(p);
    verificar_expr(c, c->alvos);
    if (aceitar(p, "WITH") || atual(p, "POINTER")) {
      exigir(p, "POINTER");
      c->ponteiro = referencia(p);
      verificar_expr(c, c->ponteiro);
    }
    tratamento_estouro(p, c);
    aceitar(p, "END-STRING");
  } else if (aceitar(p, "INSPECT")) {
    inspect(p, novo_comando(p, CMD_INSPECT, inicio));
  } else if (aceitar(p, "UNSTRING")) {
    Comando *c = novo_comando(p, CMD_UNSTRING, inicio);
    c->expr = referencia(p);
    verificar_expr(c, c->expr);
    if (aceitar(p, "DELIMITED")) {
      aceitar(p, "BY");
      do {
        Expr *d = operando(p);
        verificar_expr(c, d);
        AST_ANEXAR(c->delimitadores, d);
      } while (aceitar(p, "OR"));
    }
    exigir(p, "INTO");
    do {
      AlvoUnstring *a = ast_alocar(sizeof *a);
      a->alvo = referencia(p);
      verificar_expr(c, a->alvo);
      if (aceitar(p, "DELIMITER")) {
        aceitar(p, "IN");
        a->delimitador_em = referencia(p);
        verificar_expr(c, a->delimitador_em);
      }
      if (aceitar(p, "COUNT")) {
        aceitar(p, "IN");
        a->contador = referencia(p);
        verificar_expr(c, a->contador);
      }
      AST_ANEXAR(c->alvos_unstring, a);
      aceitar(p, ",");
    } while (p->token->tipo == IDENTIFICADOR &&
             !(p->token->coluna <= 11 && rotulo(p->token)));
    if (aceitar(p, "WITH") || atual(p, "POINTER")) {
      exigir(p, "POINTER");
      c->ponteiro = referencia(p);
      verificar_expr(c, c->ponteiro);
    }
    if (aceitar(p, "TALLYING")) {
      aceitar(p, "IN");
      c->contador = referencia(p);
      verificar_expr(c, c->contador);
    }
    tratamento_estouro(p, c);
    aceitar(p, "END-UNSTRING");
  } else if (aceitar(p, "CALL")) {
    Comando *c = novo_comando(p, CMD_CALL, inicio);
    Expr *programa = operando(p);
    snprintf(c->texto, sizeof c->texto, "CALL %s",
             programa->texto ? programa->texto : "");
    c->expr = programa;
    if (programa->tipo != EX_STR) verificar_expr(c, programa);
    if (aceitar(p, "USING")) {
      do {
        if (aceitar(p, "BY")) {
          if (!aceitar(p, "REFERENCE") && !aceitar(p, "CONTENT")) exigir(p, "VALUE");
        }
        Expr *arg = operando(p);
        verificar_expr(c, arg);
        AST_ANEXAR(c->lidos, arg);
        aceitar(p, ",");
      } while (inicia_operando(p) || atual(p, "BY"));
    }
    if (aceitar(p, "RETURNING") || aceitar(p, "GIVING")) verificar_expr(c, referencia(p));
    while (atual(p, "ON") || atual(p, "EXCEPTION") || atual(p, "OVERFLOW") ||
           (atual(p, "NOT") && (igual(p->token + 1, "ON") ||
                                igual(p->token + 1, "EXCEPTION")))) {
      int nao = aceitar(p, "NOT");
      aceitar(p, "ON");
      if (!aceitar(p, "EXCEPTION")) exigir(p, "OVERFLOW");
      bloco_em(p, nao ? &c->corpo_nao : &c->corpo);
    }
    aceitar(p, "END-CALL");
  } else if (aceitar(p, "ALTER")) {
    Comando *c = novo_comando(p, CMD_NAO_SUPORTADO, inicio);
    snprintf(c->texto, sizeof c->texto, "ALTER");
    do {
      destino(p);
      exigir(p, "TO");
      if (aceitar(p, "PROCEED")) exigir(p, "TO");
      destino(p);
    } while (nome_paragrafo(p->token) && igual(p->token + 1, "TO"));
  } else if (aceitar(p, "SEARCH")) {
    Comando *c = novo_comando(p, CMD_SEARCH, inicio);
    if (aceitar(p, "ALL")) c->opcao = 1;
    c->expr = referencia(p);
    verificar_expr(c, c->expr);
    if (aceitar(p, "VARYING")) {
      c->ponteiro = referencia(p);
      verificar_expr(c, c->ponteiro);
    }
    if (aceitar(p, "AT")) {
      exigir(p, "END");
      bloco_em(p, &c->corpo);
    }
    while (aceitar(p, "WHEN")) {
      Quando *q = ast_alocar(sizeof *q);
      Objeto *o = ast_alocar(sizeof *o);
      o->tipo = OBJ_COND;
      o->cond = condicao(p);
      verificar_cond(c, o->cond);
      q->objetos = o;
      bloco_em(p, &q->comandos);
      AST_ANEXAR(c->quandos, q);
    }
    aceitar(p, "END-SEARCH");
  } else if (aceitar(p, "EXIT")) {
    Comando *c = novo_comando(p, CMD_EXIT, inicio);
    if (aceitar(p, "PERFORM")) c->opcao = SAIR_PERFORM;
    else if (aceitar(p, "SECTION")) c->opcao = SAIR_SECAO;
    else if (aceitar(p, "PARAGRAPH")) c->opcao = SAIR_PARAGRAFO;
    else if (aceitar(p, "PROGRAM")) c->opcao = SAIR_PROGRAMA;
  } else if (aceitar(p, "NEXT")) {
    exigir(p, "SENTENCE");
    novo_comando(p, CMD_PROXIMA_SENTENCA, inicio);
  } else if (aceitar(p, "GOBACK")) {
    /* No programa principal encerra como STOP RUN; num subprograma (modulo
       chamado por CALL) volta para quem chamou. */
    novo_comando(p, CMD_STOP_RUN, inicio)->opcao = 1;
  } else if (aceitar(p, "CONTINUE")) {
    novo_comando(p, CMD_CONTINUE, inicio);
  } else {
    erro(p, "instrucao ou paragrafo");
  }
}

static int cabecalho_divisao(const TokenCobol *t) {
  return (igual(t, "IDENTIFICATION") || igual(t, "ID") || igual(t, "ENVIRONMENT") ||
          igual(t, "DATA") || igual(t, "PROCEDURE")) && igual(t + 1, "DIVISION");
}

static void cabecalho(Parser *p, const char *divisao) {
  const TokenCobol *t = p->token;
  exigir(p, divisao);
  exigir(p, "DIVISION");
  exigir(p, ".");
  area_a(p, t, "cabecalho de divisao");
  emitir(p, 0, "%s DIVISION (linha %d)\n", divisao, origem_linha(t->linha));
}

static int paragrafo_identificacao(const Parser *p) {
  return atual(p, "AUTHOR") || atual(p, "INSTALLATION") ||
         atual(p, "DATE-WRITTEN") || atual(p, "DATE-COMPILED") ||
         atual(p, "SECURITY") || atual(p, "REMARKS");
}

/* Nome de programa: palavra ou literal ("PROG-1" ou 'PROG-1'). */
static const TokenCobol *nome_programa(Parser *p) {
  const TokenCobol *t = p->token;
  if (t->tipo == STRING) p->token++;
  else nome(p);
  return t;
}

static void identificacao(Parser *p) {
  cabecalho(p, atual(p, "ID") ? "ID" : "IDENTIFICATION");
  const TokenCobol *rotulo_id = p->token;
  exigir(p, "PROGRAM-ID");
  exigir(p, ".");
  area_a(p, rotulo_id, "paragrafo");
  const TokenCobol *programa = nome_programa(p);
  char nome_id[TAM_NOME * 2];
  snprintf(nome_id, sizeof nome_id, "%s", programa->texto);
  if (programa->tipo == STRING) { /* "PROG" -> PROG */
    size_t n = strlen(nome_id);
    if (n >= 2) {
      memmove(nome_id, nome_id + 1, n - 2);
      nome_id[n - 2] = '\0';
    }
  }
  p->programa = ast_novo_programa(nome_id, posicao(programa));
  /* PROGRAM-ID. NOME [IS INITIAL|COMMON PROGRAM]. */
  if (aceitar(p, "IS") || atual(p, "INITIAL") || atual(p, "COMMON")) {
    if (!aceitar(p, "INITIAL")) exigir(p, "COMMON");
    aceitar(p, "PROGRAM");
  }
  exigir(p, ".");
  emitir(p, 1, "PROGRAM-ID: %s\n", programa->texto);
  while (paragrafo_identificacao(p)) {
    const TokenCobol *paragrafo = p->token++;
    area_a(p, paragrafo, "paragrafo");
    exigir(p, ".");
    /* Entrada de comentario: texto livre (pode conter pontos, como em
       2018.02.26) ate o proximo paragrafo ou cabecalho de divisao. */
    const TokenCobol *inicio = p->token;
    while (p->token->tipo && !paragrafo_identificacao(p) && !cabecalho_divisao(p->token))
      p->token++;
    const TokenCobol *fim = p->token;
    if (fim > inicio && igual(fim - 1, ".")) fim--;
    else if (fim > inicio) erro(p, ".");
    char prefixo[64];
    snprintf(prefixo, sizeof prefixo, "%s: ", paragrafo->texto);
    emitir_linha(p, 1, prefixo, inicio, fim);
  }
}

static void secao(Parser *p, int recuo) {
  const TokenCobol *nome_secao = p->token++;
  exigir(p, "SECTION");
  exigir(p, ".");
  area_a(p, nome_secao, "secao");
  emitir(p, recuo, "%s SECTION\n", nome_secao->texto);
}

/* Paragrafo cujo conteudo e uma unica entrada terminada por ponto, como
   SOURCE-COMPUTER. IBM-PC WITH DEBUGGING MODE. ou SPECIAL-NAMES.
   DECIMAL-POINT IS COMMA CRT STATUS IS TECLA. */
static int paragrafo_ambiente(const TokenCobol *t) {
  return igual(t, "SOURCE-COMPUTER") || igual(t, "OBJECT-COMPUTER") ||
         igual(t, "SPECIAL-NAMES") || igual(t, "REPOSITORY") ||
         igual(t, "FILE-CONTROL") || igual(t, "I-O-CONTROL");
}

static void paragrafo_livre(Parser *p, int recuo) {
  const TokenCobol *paragrafo = p->token++;
  area_a(p, paragrafo, "paragrafo");
  exigir(p, ".");
  const TokenCobol *inicio = p->token;
  if (!p->token->tipo || cabecalho_divisao(p->token) ||
      igual(p->token + 1, "SECTION") || paragrafo_ambiente(p->token)) {
    emitir(p, recuo, "%s\n", paragrafo->texto);
    return; /* paragrafo vazio */
  }
  while (p->token->tipo && !atual(p, ".")) {
    if (atual(p, "DECIMAL-POINT") && igual(p->token + 1, "IS") &&
        igual(p->token + 2, "COMMA")) p->virgula_decimal = 1;
    p->token++;
  }
  const TokenCobol *fim = p->token;
  exigir(p, ".");
  char prefixo[64];
  snprintf(prefixo, sizeof prefixo, "%s: ", paragrafo->texto);
  emitir_linha(p, recuo, prefixo, inicio, fim);
}

static void selecao_arquivo(Parser *p) {
  const TokenCobol *inicio = p->token++;
  int opcional = aceitar(p, "OPTIONAL");
  const TokenCobol *arquivo = p->token;
  nome(p);
  exigir(p, "ASSIGN");
  aceitar(p, "TO");
  /* ASSIGN TO DISK "x.dat" / ASSIGN TO DISK: o dispositivo e opcional. */
  if (atual(p, "DISK") && p->token[1].tipo == STRING) p->token++;
  const TokenCobol *fisico = p->token;
  if (p->token->tipo == STRING) p->token++;
  else nome(p);
  Selecao *sel = ast_novo_select(arquivo->texto, fisico->texto, posicao(arquivo));
  sel->destino_literal = fisico->tipo == STRING;
  sel->opcional = opcional;
  sel->organizacao = ORG_SEQUENCIAL;
  AST_ANEXAR(p->programa->selects, sel);
  for (;;) {
    if (aceitar(p, "ORGANIZATION") || atual(p, "LINE") || atual(p, "SEQUENTIAL") ||
        atual(p, "INDEXED") || atual(p, "RELATIVE")) {
      aceitar(p, "IS");
      if (aceitar(p, "LINE")) exigir(p, "SEQUENTIAL"), sel->organizacao = ORG_LINHA_SEQUENCIAL;
      else if (aceitar(p, "INDEXED")) sel->organizacao = ORG_INDEXADA;
      else if (aceitar(p, "RELATIVE")) sel->organizacao = ORG_RELATIVA;
      else if (!aceitar(p, "SEQUENTIAL")) erro(p, "organizacao do arquivo");
    } else if (aceitar(p, "ACCESS")) {
      aceitar(p, "MODE");
      aceitar(p, "IS");
      if (!aceitar(p, "SEQUENTIAL") && !aceitar(p, "RANDOM") &&
          !aceitar(p, "DYNAMIC")) erro(p, "modo de acesso");
    } else if (aceitar(p, "RECORD") || aceitar(p, "ALTERNATE")) {
      aceitar(p, "RECORD");
      exigir(p, "KEY");
      aceitar(p, "IS");
      referencia(p);
      if (aceitar(p, "WITH") || atual(p, "DUPLICATES")) exigir(p, "DUPLICATES");
    } else if (aceitar(p, "RELATIVE")) {
      exigir(p, "KEY");
      aceitar(p, "IS");
      referencia(p);
    } else if (aceitar(p, "FILE") || atual(p, "STATUS")) {
      exigir(p, "STATUS");
      aceitar(p, "IS");
      sel->status = referencia(p);
    } else if (aceitar(p, "LOCK")) {
      aceitar(p, "MODE");
      aceitar(p, "IS");
      nome(p);
    } else {
      break;
    }
  }
  const TokenCobol *fim = p->token;
  exigir(p, ".");
  emitir_linha(p, 3, "", inicio, fim);
  p->resumo.arquivos++;
}

static void ambiente(Parser *p) {
  cabecalho(p, "ENVIRONMENT");
  if (atual(p, "CONFIGURATION")) {
    secao(p, 1);
    while (paragrafo_ambiente(p->token) && !atual(p, "FILE-CONTROL") &&
           !atual(p, "I-O-CONTROL")) paragrafo_livre(p, 2);
  }
  if (atual(p, "INPUT-OUTPUT")) {
    secao(p, 1);
    if (atual(p, "FILE-CONTROL")) {
      area_a(p, p->token, "paragrafo");
      p->token++;
      exigir(p, ".");
      emitir(p, 2, "FILE-CONTROL\n");
      while (atual(p, "SELECT")) selecao_arquivo(p);
    }
    if (atual(p, "I-O-CONTROL")) paragrafo_livre(p, 2);
  }
}

static int nivel(const TokenCobol *t) {
  if (!inteiro(t) || strlen(t->texto) > 2) return 0;
  return atoi(t->texto);
}

/* Valida a cadeia de PIC (secao 3.3): simbolos de figura e repeticoes
   positivas entre parenteses, como 9(5), S9(3)V99, X(10), -ZZZ9.99. */
static void figura(Parser *p) {
  aceitar(p, "IS");
  if (p->token->tipo != FIGURA) erro(p, "figura PIC (por exemplo, 9(5), A ou X)");
  const char *c = p->token->texto;
  int simbolos = 0;
  while (*c) {
    if (*c == '(') {
      if (!simbolos) erro(p, "figura PIC (por exemplo, 9(5), A ou X)");
      c++;
      size_t digitos = strspn(c, "0123456789");
      if (!digitos || c[digitos] != ')') erro(p, "figura PIC (por exemplo, 9(5), A ou X)");
      if (strspn(c, "0") == digitos) erro(p, "repeticao positiva na figura PIC");
      c += digitos + 1;
    } else if (strchr("9AXSVPZB0/,.+-*$CRDBEN", toupper((unsigned char)*c))) {
      simbolos++;
      c++;
    } else {
      erro(p, "figura PIC (por exemplo, 9(5), A ou X)");
    }
  }
  p->token++;
}

/* Profundidade do item na hierarquia do registro, para recuar o resumo. */
static int profundidade_do_nivel(Resumo *r, int n) {
  if (n == 1 || n == 77) {
    r->profundidade = 0;
  } else if (n != 88) {
    while (r->profundidade > 0 && r->niveis[r->profundidade - 1] >= n)
      r->profundidade--;
  }
  int profundidade = r->profundidade;
  if (n != 88 && r->profundidade < 50)
    r->niveis[r->profundidade++] = n;
  return profundidade;
}

/* Consome um formato de USAGE e devolve o token, ou NULL. */
static const TokenCobol *formato_armazenamento(Parser *p) {
  static const char *const formatos[] = {
    "COMP", "COMP-1", "COMP-2", "COMP-3", "COMP-4", "COMP-5", "COMPUTATIONAL",
    "COMPUTATIONAL-1", "COMPUTATIONAL-2", "COMPUTATIONAL-3", "COMPUTATIONAL-4",
    "COMPUTATIONAL-5", "BINARY", "PACKED-DECIMAL", "DISPLAY", "INDEX", "POINTER"
  };
  for (size_t i = 0; i < sizeof formatos / sizeof *formatos; i++) {
    if (atual(p, formatos[i])) return p->token++;
  }
  return NULL;
}

/* Itens que dispensam PIC: o formato ja define o armazenamento. */
static int dispensa_pic(const TokenCobol *usage) {
  return usage && (igual(usage, "INDEX") || igual(usage, "POINTER") ||
                   igual(usage, "COMP-1") || igual(usage, "COMP-2") ||
                   igual(usage, "COMPUTATIONAL-1") || igual(usage, "COMPUTATIONAL-2"));
}

static int figura_numerica(const char *figura) {
  return figura && strspn(figura, "9SsVvPp()0123456789") == strlen(figura);
}

/* Registra o item na AST. ZERO em item nao numerico vira o literal "0";
   o registro 01 de um FD passa a apontar para o arquivo (para o WRITE). */
static ItemDados *anexar_item(Parser *p, int n, const char *nome_item, const char *figura_pic,
                              ValorFaixa *valores, const TokenCobol *nivel_tok) {
  TipoValor tipo = VALOR_NENHUM;
  const char *texto = NULL;
  Operando *valor = valores ? operando_de_expr(valores->de) : NULL;
  if (valor && valor->tipo != OP_IDENT) {
    tipo = valor->tipo == OP_NUM_LIT ? VALOR_NUMERICO : VALOR_STRING;
    texto = valor->texto;
    if (tipo == VALOR_NUMERICO && !strcmp(texto, "0") && valores->de->tipo != EX_NUM &&
        figura_pic && !figura_numerica(figura_pic)) {
      tipo = VALOR_STRING;
      texto = "\"0\"";
    }
  }
  ItemDados *item = ast_novo_item(n, nome_item, figura_pic, tipo, texto, posicao(nivel_tok));
  item->valores = valores;
  item->secao = p->secao_dados;
  /* Nivel 66 (RENAMES) nao existe na AST. */
  if (n != 66) AST_ANEXAR(p->programa->itens, item);
  if (n == 1 && p->fd_atual[0]) {
    ast_copiar_nome(item->arquivo, p->fd_atual);
    if (!nome_item[0]) return item;
    if (p->n_registros == p->cap_registros) {
      p->cap_registros = p->cap_registros ? p->cap_registros * 2 : 8;
      void *novo = realloc(p->registros, p->cap_registros * sizeof *p->registros);
      if (!novo) {
        fprintf(stderr, "%s: memoria insuficiente\n", p->arquivo);
        longjmp(p->erro, 1);
      }
      p->registros = novo;
    }
    ast_copiar_nome(p->registros[p->n_registros].registro, nome_item);
    ast_copiar_nome(p->registros[p->n_registros].arquivo, p->fd_atual);
    p->n_registros++;
  }
  return item;
}

/* Indices de INDEXED BY: viram itens 77 no fim da DATA DIVISION. */
static void novo_indice(Parser *p, const TokenCobol *t) {
  ItemDados *item = ast_novo_item(77, t->texto, "9(9)", VALOR_NUMERICO, "1", posicao(t));
  item->eh_indice = 1;
  item->uso = USO_INDICE;
  Expr *um = ast_nova_expr(EX_NUM, "1", posicao(t));
  item->valores = ast_alocar(sizeof *item->valores);
  item->valores->de = um;
  AST_ANEXAR(p->indices, item);
}

/* Registro especial RETURN-CODE (como no GnuCOBOL): PIC S9(9) com valor 0,
   criado quando a PROCEDURE DIVISION o usa sem declara-lo. O STOP RUN
   devolve seu valor como codigo de saida. */
static void registro_especial_retorno(Parser *p) {
  for (const ItemDados *it = p->programa->itens; it; it = it->proximo) {
    if (!strcasecmp(it->nome, "RETURN-CODE")) return;
  }
  for (const TokenCobol *t = p->token; t->tipo; t++) {
    if (!igual(t, "RETURN-CODE")) continue;
    ItemDados *item = ast_novo_item(77, "RETURN-CODE", "S9(9)", VALOR_NUMERICO, "0", posicao(t));
    item->valores = ast_alocar(sizeof *item->valores);
    item->valores->de = ast_nova_expr(EX_NUM, "0", posicao(t));
    AST_ANEXAR(p->programa->itens, item);
    return;
  }
}

static Uso uso_do_token(const TokenCobol *t) {
  if (!t) return USO_DISPLAY;
  if (igual(t, "COMP-3") || igual(t, "COMPUTATIONAL-3") || igual(t, "PACKED-DECIMAL"))
    return USO_DECIMAL;
  if (igual(t, "COMP-1") || igual(t, "COMP-2") || igual(t, "COMPUTATIONAL-1") ||
      igual(t, "COMPUTATIONAL-2")) return USO_PONTO_FLUTUANTE;
  if (igual(t, "INDEX")) return USO_INDICE;
  if (igual(t, "POINTER")) return USO_PONTEIRO;
  if (igual(t, "DISPLAY")) return USO_DISPLAY;
  return USO_BINARIO;
}

static void declaracao(Parser *p, int recuo) {
  const TokenCobol *inicio = p->token;
  int n = nivel(p->token);
  if (!((n >= 1 && n <= 49) || n == 66 || n == 77 || n == 88))
    erro(p, "nivel 01 a 49, 66, 77 ou 88");
  if (n == 1 || n == 77) area_a(p, inicio, "nivel");
  p->token++;
  /* O nome e opcional (equivale a FILLER) quando a primeira clausula vem
     em seguida, como em 05 PIC X(10) VALUE SPACES. */
  const char *nome_item = "";
  if (aceitar(p, "FILLER")) {
    nome_item = "FILLER";
  } else if (!atual(p, "PIC") && !atual(p, "PICTURE") &&
             !atual(p, "VALUE") && !atual(p, "VALUES")) {
    nome_item = p->token->texto;
    nome(p);
  }
  if (n == 66) {
    exigir(p, "RENAMES");
    referencia(p);
    if (aceitar(p, "THRU") || aceitar(p, "THROUGH")) referencia(p);
    const TokenCobol *fim = p->token;
    exigir(p, ".");
    emitir_linha(p, recuo, "", inicio, fim);
    p->resumo.itens++;
    return;
  }
  char redefine[TAM_NOME] = "";
  if (aceitar(p, "REDEFINES")) ast_copiar_nome(redefine, referencia(p)->texto);
  int pic = 0;
  int valor = 0;
  const TokenCobol *usage = NULL;
  const char *figura_pic = NULL;
  ValorFaixa *valores = NULL;
  int ocorrencias = 0, sinal_separado = 0, sinal_inicial = 0, justificado = 0;
  int branco_se_zero = 0;
  char indexado_por[TAM_NOME] = "";
  for (;;) {
    if (!pic && n != 88 && (aceitar(p, "PIC") || aceitar(p, "PICTURE"))) {
      figura(p);
      figura_pic = p->token[-1].texto;
      pic = 1;
    } else if (!valor && (aceitar(p, "VALUE") || aceitar(p, "VALUES"))) {
      if (!aceitar(p, "IS")) aceitar(p, "ARE");
      do {
        ValorFaixa *v = ast_alocar(sizeof *v);
        v->de = literal(p);
        if (aceitar(p, "THRU") || aceitar(p, "THROUGH")) v->ate = literal(p);
        AST_ANEXAR(valores, v);
      } while (n == 88 && (aceitar(p, ",") || constante(p) || atual(p, "ALL")));
      valor = 1;
    } else if (aceitar(p, "OCCURS")) {
      if (!inteiro(p->token)) erro(p, "quantidade inteira para OCCURS");
      ocorrencias = atoi(p->token->texto);
      p->token++;
      if (aceitar(p, "TO")) {
        if (!inteiro(p->token)) erro(p, "quantidade inteira para OCCURS");
        ocorrencias = atoi(p->token->texto);
        p->token++;
      }
      aceitar(p, "TIMES");
      if (aceitar(p, "DEPENDING")) {
        aceitar(p, "ON");
        referencia(p);
      }
      while (aceitar(p, "ASCENDING") || aceitar(p, "DESCENDING")) {
        aceitar(p, "KEY");
        aceitar(p, "IS");
        referencias(p, 0);
      }
      if (aceitar(p, "INDEXED")) {
        exigir(p, "BY");
        do {
          aceitar(p, ",");
          const TokenCobol *t = p->token;
          nome(p);
          if (!indexado_por[0]) ast_copiar_nome(indexado_por, t->texto);
          novo_indice(p, t);
        } while (p->token->tipo == IDENTIFICADOR || atual(p, ","));
      }
    } else if (aceitar(p, "USAGE")) {
      aceitar(p, "IS");
      if (!(usage = formato_armazenamento(p))) erro(p, "formato de armazenamento");
    } else if (!usage && (usage = formato_armazenamento(p))) {
      /* USAGE implicito: 05 X PIC 9(5) COMP-3. */
    } else if (aceitar(p, "SIGN") || atual(p, "LEADING") || atual(p, "TRAILING")) {
      aceitar(p, "IS");
      if (aceitar(p, "LEADING")) sinal_inicial = 1;
      else exigir(p, "TRAILING");
      if (aceitar(p, "SEPARATE")) {
        aceitar(p, "CHARACTER");
        sinal_separado = 1;
      }
    } else if (aceitar(p, "JUSTIFIED") || aceitar(p, "JUST")) {
      aceitar(p, "RIGHT");
      justificado = 1;
    } else if (aceitar(p, "BLANK")) {
      branco_se_zero = 1;
      aceitar(p, "WHEN");
      if (!aceitar(p, "ZERO") && !aceitar(p, "ZEROS")) exigir(p, "ZEROES");
    } else if (aceitar(p, "SYNC") || aceitar(p, "SYNCHRONIZED")) {
      if (!aceitar(p, "LEFT")) aceitar(p, "RIGHT");
    } else if (aceitar(p, "EXTERNAL") || aceitar(p, "GLOBAL")) {
      /* clausulas sem argumentos */
    } else {
      break;
    }
  }
  if (n == 88 && !valor) erro(p, "clausula VALUE");
  /* VALUE ausente em item elementar (secao 3.3) e verificado na analise
     semantica: informativo por padrao, erro com -DVALUE_OBRIGATORIO. */
  if (!pic && n != 88 && !dispensa_pic(usage)) {
    int proximo = atual(p, ".") ? nivel(p->token + 1) : 0;
    if (n == 77 || proximo <= n || proximo > 49) erro(p, "clausula PIC ou subcampo");
  }
  const TokenCobol *fim = p->token;
  exigir(p, ".");
  int profundidade = profundidade_do_nivel(&p->resumo, n);
  int elementar = pic || n == 88 || dispensa_pic(usage);
  emitir_linha(p, recuo + profundidade, elementar ? "" : "[grupo] ", inicio, fim);
  p->resumo.itens++;
  ItemDados *item = anexar_item(p, n, nome_item, figura_pic, valores, inicio);
  item->ocorrencias = ocorrencias;
  ast_copiar_nome(item->redefine, redefine);
  item->uso = uso_do_token(usage);
  item->sinal_separado = sinal_separado;
  item->sinal_inicial = sinal_inicial;
  item->justificado = justificado;
  item->branco_se_zero = branco_se_zero;
  ast_copiar_nome(item->indexado_por, indexado_por);
}

/* FD/SD nome [clausulas descritivas: BLOCK CONTAINS, RECORD CONTAINS,
   LABEL RECORDS, DATA RECORD, RECORDING MODE...]. */
static void descritor_arquivo(Parser *p) {
  const TokenCobol *inicio = p->token++;
  area_a(p, inicio, "descritor");
  const TokenCobol *arquivo = p->token;
  nome(p);
  AST_ANEXAR(p->programa->fds, ast_novo_fd(arquivo->texto, posicao(arquivo)));
  ast_copiar_nome(p->fd_atual, arquivo->texto);
  while (p->token->tipo && !atual(p, ".")) p->token++;
  const TokenCobol *fim = p->token;
  exigir(p, ".");
  emitir_linha(p, 2, "", inicio, fim);
}

static void dados(Parser *p) {
  cabecalho(p, "DATA");
  int em_arquivo = 0;
  int recuo = 2;
  while (p->token->tipo && !atual(p, "PROCEDURE")) {
    if ((atual(p, "FILE") || atual(p, "WORKING-STORAGE") ||
         atual(p, "LOCAL-STORAGE") || atual(p, "LINKAGE") ||
         atual(p, "SCREEN") || atual(p, "REPORT")) && igual(p->token + 1, "SECTION")) {
      em_arquivo = atual(p, "FILE");
      p->fd_atual[0] = '\0';
      p->em_working = atual(p, "WORKING-STORAGE") || atual(p, "LOCAL-STORAGE");
      p->secao_dados = em_arquivo ? 1 : atual(p, "LINKAGE") ? 2 : 0;
      secao(p, 1);
      recuo = 2;
    } else if (em_arquivo && (atual(p, "FD") || atual(p, "SD"))) {
      descritor_arquivo(p);
      recuo = 3;
    } else {
      declaracao(p, recuo);
    }
  }
}

static void procedimento(Parser *p) {
  Resumo *r = &p->resumo;
  const TokenCobol *cab = p->token;
  exigir(p, "PROCEDURE");
  exigir(p, "DIVISION");
  area_a(p, cab, "cabecalho de divisao");
  const TokenCobol *using = p->token;
  if (aceitar(p, "USING")) {
    do {
      if (aceitar(p, "BY")) {
        if (!aceitar(p, "REFERENCE")) exigir(p, "VALUE");
      }
      AST_ANEXAR(p->programa->usando, referencia(p));
      aceitar(p, ",");
    } while (p->token->tipo == IDENTIFICADOR || atual(p, "BY"));
  }
  const TokenCobol *fim_using = p->token;
  exigir(p, ".");
  emitir(p, 0, "PROCEDURE DIVISION (linha %d)\n", origem_linha(cab->linha));
  if (fim_using > using) emitir_linha(p, 1, "", using, fim_using);
  int recuo = 1;
  while (p->token->tipo && !(atual(p, "END") && igual(p->token + 1, "PROGRAM"))) {
    if (rotulo(p->token)) {
      const TokenCobol *rot = p->token++;
      Paragrafo *par = ast_novo_paragrafo(rot->texto, igual(p->token, "SECTION"),
                                          posicao(rot));
      AST_ANEXAR(p->programa->paragrafos, par);
      p->comandos = &par->comandos;
      if (aceitar(p, "SECTION")) {
        area_a(p, rot, "secao");
        emitir(p, 1, "SECTION %s (linha %d)\n", rot->texto, origem_linha(rot->linha));
        recuo = 2;
      } else {
        area_a(p, rot, "paragrafo");
        emitir(p, recuo, "PARAGRAFO %s (linha %d)\n", rot->texto, origem_linha(rot->linha));
        r->paragrafos++;
      }
      exigir(p, ".");
    } else if (atual(p, ".")) {
      p->token++; /* sentenca vazia: ponto isolado */
    } else {
      /* Cada instrucao de primeiro nivel da sentenca vira uma linha; as
         aninhadas (IF, PERFORM em linha...) aparecem no texto da externa. */
      if (!inicio_instrucao(p)) erro(p, "instrucao");
      if (!p->comandos) {
        /* Sentencas antes do primeiro paragrafo: paragrafo sem nome. */
        Paragrafo *par = ast_novo_paragrafo("", 0, posicao(p->token));
        AST_ANEXAR(p->programa->paragrafos, par);
        p->comandos = &par->comandos;
      }
      do {
        const TokenCobol *inicio = p->token;
        instrucao(p);
        char prefixo[32];
        snprintf(prefixo, sizeof prefixo, "[%d] ", origem_linha(inicio->linha));
        emitir_linha(p, recuo + 1, prefixo, inicio, p->token);
        r->instrucoes++;
      } while (inicio_instrucao(p));
      exigir(p, ".");
      r->sentencas++;
      p->sentenca++;
    }
  }
  if (aceitar(p, "END")) {
    exigir(p, "PROGRAM");
    const TokenCobol *programa = nome_programa(p);
    exigir(p, ".");
    emitir(p, 0, "END PROGRAM %s\n", programa->texto);
  }
  if (p->token->tipo) erro(p, "fim do arquivo");
}

int analisar_sintaxe(const TokenCobol *tokens, const char *arquivo, Programa **programa) {
  Parser p = {.token = tokens, .arquivo = arquivo};
  *programa = NULL;
  if (setjmp(p.erro)) {
    free(p.resumo.texto);
    free(p.registros);
    return 1;
  }
  identificacao(&p);
  if (atual(&p, "ENVIRONMENT")) ambiente(&p);
  if (atual(&p, "DATA")) dados(&p);
  AST_ANEXAR(p.programa->itens, p.indices);
  registro_especial_retorno(&p);
  p.programa->virgula_decimal = p.virgula_decimal;
  procedimento(&p);
  Resumo *r = &p.resumo;
  fputs(r->texto ? r->texto : "", stdout);
  printf("\nResumo: %d arquivo(s), %d item(ns) de dados, %d paragrafo(s), "
         "%d sentenca(s), %d instrucao(oes), %d aviso(s).\n",
         r->arquivos, r->itens, r->paragrafos, r->sentencas, r->instrucoes, p.avisos);
  puts("Analise sintatica concluida sem erros.");
  free(r->texto);
  free(p.registros);
  *programa = p.programa;
  return 0;
}
