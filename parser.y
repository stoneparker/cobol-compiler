/*
 * Analisador sintatico do compilador COBOL (GNU Bison).
 *
 * Gere o C com:   bison -o build/parser.tab.c parser.y   (comandos no README)
 *
 * Entrada: o vetor de TokenCobol produzido pelo lexer (cobol.l), terminado
 * por um token de tipo 0. Saida: a AST (ast.h) e o resumo das divisoes.
 *
 * O analisador e LALR(1) com LAC. Algumas decisoes do COBOL dependem de
 * mais de um token de antecipacao (por exemplo, NOT seguido de ON, "X
 * DIVISION", rotulos de paragrafo). Elas sao resolvidas pelo adaptador
 * entre o vetor de tokens e o Bison (yylex, no fim deste arquivo), que
 * olha os vizinhos de cada token e escolhe o tipo de token entregue a
 * gramatica (veja "Tipos de token contextuais" abaixo).
 */

%code requires {
#include "ast.h"
#include "parser.h"

/* Posicao de um simbolo: indices do primeiro e do ultimo token no vetor. */
typedef struct {
  int ini, fim;
} Faixa;

typedef struct Parser Parser;

/* Parte de uma condicao que vem depois do operando da esquerda. */
typedef struct {
  int tipo;    /* 0 nada (operando isolado), 1 comparacao, 2 teste de classe */
  char rel[3]; /* "=", "<", ">", "<=", ">=", "<>" */
  int nao;     /* NOT antes do comparador ou da classe */
  Expr *dir;   /* segundo operando da comparacao */
  int classe;  /* indice do token da classe (NUMERIC, ZERO...) */
} Cauda;

/* Chamada de funcao intrinseca em construcao: FUNCTION F(A)(1:2). */
typedef struct {
  Expr *e;
  int primeiro_grupo;
} Funcao;

/* Sufixo de uma referencia: OF/IN grupo, (subscritos) ou (inicio:tamanho). */
typedef struct {
  int tipo; /* 0 qualificador, 1 subscritos, 2 referencia parcial */
  const char *nome;
  Expr *indices, *inicio, *tamanho;
} Sufixo;

/* Segunda parte de ADD/SUBTRACT/MULTIPLY/DIVIDE. */
typedef struct {
  Expr *segunda; /* lista depois de TO/FROM/BY/INTO */
  Expr *giving;  /* lista depois de GIVING */
  int com_giving;
} Aritmetica;

#define YYLLOC_DEFAULT(Atual, Filhos, N)                                      \
  do {                                                                        \
    if (N) {                                                                  \
      (Atual).ini = YYRHSLOC(Filhos, 1).ini;                                  \
      (Atual).fim = YYRHSLOC(Filhos, N).fim;                                  \
    } else {                                                                  \
      (Atual).ini = YYRHSLOC(Filhos, 0).fim + 1;                              \
      (Atual).fim = YYRHSLOC(Filhos, 0).fim;                                  \
    }                                                                         \
  } while (0)
}

%code {
#include "origem.h"

#define NUM_PALAVRAS_DO_LEXER 14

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

/* Sujeito e operador da ultima relacao, para condicoes abreviadas:
   A = 1 OR 2  ->  A = 1 OR A = 2;   A > 1 AND < 5  ->  A > 1 AND A < 5. */
typedef struct {
  Expr *sujeito;
  char rel[3];
  int negado;
} Abreviacao;

/* Declaracao da DATA DIVISION em andamento. */
typedef struct {
  int ativa;      /* entre as clausulas: os erros seguem as regras do item */
  int inicio;     /* token do nivel */
  int n;          /* numero de nivel */
  const char *nome;
  char redefine[TAM_NOME];
  int pic, valor, uso;   /* clausulas ja vistas (uso: indice do token ou -1) */
  const char *figura;
  ValorFaixa *valores;
  int ocorrencias, sinal_separado, sinal_inicial, justificado, branco_se_zero;
  char indexado_por[TAM_NOME];
} Declaracao;

#define MAX_PILHA 256

struct Parser {
  const TokenCobol *tokens;
  int prox;            /* proximo token a entregar ao Bison */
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

  /* Contexto do adaptador de tokens (yylex). */
  int anterior, anterior2;   /* tipos dos dois ultimos tokens entregues */
  int ultimo_verbo;          /* ultimo verbo entregue */
  int ultimo_when;           /* o mais recente entre WHEN e EVALUATE */
  int regiao;                /* proximo token abre texto livre (REGIAO_...) */

  /* Pilhas usadas pelas acoes. */
  Comando **listas[MAX_PILHA];  /* listas de comandos anteriores (blocos) */
  int n_listas;
  Comando *abertos[MAX_PILHA];  /* comandos com blocos ainda abertos */
  int n_abertos;
  Abreviacao ab[MAX_PILHA];     /* condicoes abreviadas, por nivel de ( ) */
  int ab_inicio[MAX_PILHA];     /* indice do "(" de cada nivel */
  int n_ab;
  struct { Comando *c; const Objeto *sujeito; Quando *q; } ev[MAX_PILHA]; /* EVALUATE */
  int n_ev;
  int tok_verbo;                /* OPEN/CLOSE: verbo dos comandos criados */
  Comando *inspect;             /* INSPECT em andamento */
  Expr *contador_inspect;       /* TALLYING contador FOR ... */
  ItemInspect *item_inspect;    /* ultimo item de TALLYING/REPLACING */
  AlvoUnstring *alvo_unstring;  /* ultimo alvo de UNSTRING ... INTO */
  int recuo_dados, recuo_proc;
  Declaracao decl;
};

enum { REGIAO_NENHUMA, REGIAO_COMENTARIO, REGIAO_LIVRE, REGIAO_FD };

static int yylex(YYSTYPE *valor, YYLTYPE *local, Parser *p);
static void yyerror(YYLTYPE *local, Parser *p, const char *mensagem);
#define T(i) (&p->tokens[(i)])

/* ------------------------------------------------------------------ */
/* Resumo das divisoes                                                 */
/* ------------------------------------------------------------------ */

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
static void emitir_tokens(Parser *p, int inicio, int fim) {
  for (int i = inicio; i < fim; i++) {
    const TokenCobol *t = T(i);
    if (i > inicio) {
      const TokenCobol *a = T(i - 1);
      int colado = a->linha == t->linha &&
                   t->coluna == a->coluna + (int)strlen(a->texto);
      if (!colado) anexar(p, " ", 1);
    }
    anexar(p, t->texto, strlen(t->texto));
  }
}

static void emitir_linha(Parser *p, int recuo, const char *prefixo, int inicio, int fim) {
  emitir(p, recuo, "%s", prefixo);
  emitir_tokens(p, inicio, fim);
  anexar(p, "\n", 1);
}

/* ------------------------------------------------------------------ */
/* Diagnosticos                                                        */
/* ------------------------------------------------------------------ */

static void erro_em(Parser *p, int i, const char *esperado) {
  const TokenCobol *t = T(i);
  fprintf(stderr, "%s:%d:%d: erro sintatico: esperado %s, encontrado %s%s%s\n",
          origem_arquivo(t->linha), origem_linha(t->linha), t->coluna, esperado, t->tipo ? "'" : "",
          t->tipo ? t->texto : "fim do arquivo", t->tipo ? "'" : "");
  longjmp(p->erro, 1);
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
static void area_a(Parser *p, int i, const char *oque) {
  const TokenCobol *t = T(i);
  if (t->tipo && t->coluna > 11)
    aviso(p, t, "%s '%s' fora da Area A (colunas 8 a 11)", oque, t->texto);
}

/* ------------------------------------------------------------------ */
/* Utilitarios sobre tokens                                            */
/* ------------------------------------------------------------------ */

static int igual(const TokenCobol *t, const char *texto) {
  return t->tipo && !strcasecmp(t->texto, texto);
}

static int inteiro(const TokenCobol *t) {
  return t->tipo == NUMERICO && t->texto[strspn(t->texto, "0123456789")] == '\0';
}

static int nivel(const TokenCobol *t) {
  if (!inteiro(t) || strlen(t->texto) > 2) return 0;
  return atoi(t->texto);
}

static int colados(const TokenCobol *a, const TokenCobol *b) {
  return a->linha == b->linha && b->coluna == a->coluna + (int)strlen(a->texto);
}

static Posicao posicao(const TokenCobol *t) {
  Posicao pos = {t->linha, t->coluna};
  return pos;
}

#define POS(i) posicao(T(i))

static int eh_comparador(const TokenCobol *t) {
  return igual(t, "=") || igual(t, "<") || igual(t, ">") || igual(t, "EQUAL") ||
         igual(t, "GREATER") || igual(t, "LESS");
}

/* ------------------------------------------------------------------ */
/* Construcao da AST                                                   */
/* ------------------------------------------------------------------ */

static Figurativa figurativa(const TokenCobol *t) {
  if (igual(t, "SPACE") || igual(t, "SPACES")) return FIG_ESPACO;
  if (igual(t, "HIGH-VALUE") || igual(t, "HIGH-VALUES")) return FIG_ALTO;
  if (igual(t, "LOW-VALUE") || igual(t, "LOW-VALUES")) return FIG_BAIXO;
  if (igual(t, "QUOTE") || igual(t, "QUOTES")) return FIG_ASPAS;
  if (igual(t, "NULL") || igual(t, "NULLS")) return FIG_NULO;
  return FIG_ZERO;
}

/* Literal numerico, alfanumerico ou constante figurativa nos tokens
   [ini, fim]; com DECIMAL-POINT IS COMMA, 5,37 chega como 5 , 37 e o
   adaptador entrega os tres como um so literal. TRUE e FALSE (SET ... TO
   TRUE) viram EX_PALAVRA. */
static Expr *literal(Parser *p, Faixa f, int todos) {
  const TokenCobol *t = T(f.ini);
  Expr *e;
  if (t->tipo == NUMERICO) {
    char texto[160];
    if (f.fim > f.ini) snprintf(texto, sizeof texto, "%s.%s", t->texto, T(f.fim)->texto);
    else snprintf(texto, sizeof texto, "%s", t->texto);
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

static Expr *referencia_nova(Parser *p, int i) {
  return ast_nova_expr(EX_REF, T(i)->texto, POS(i));
}

static Sufixo *sufixo_novo(int tipo) {
  Sufixo *s = ast_alocar(sizeof *s);
  s->tipo = tipo;
  return s;
}

static Expr *aplicar_sufixo(Expr *e, Sufixo *s) {
  if (s->tipo == 0) {
    AST_ANEXAR(e->qualificadores, ast_novo_qualificador(s->nome));
  } else if (s->tipo == 1) {
    AST_ANEXAR(e->indices, s->indices);
  } else {
    e->ref_inicio = s->inicio;
    e->ref_tamanho = s->tamanho;
  }
  free(s);
  return e;
}

static Expr *binaria(Parser *p, Expr *a, int op, Expr *b) {
  Expr *e = ast_nova_expr(EX_BIN, NULL, POS(op));
  int tipo = T(op)->tipo;
  e->op = tipo == MAIS ? '+' : tipo == MENOS ? '-' : tipo == MULTIPLICACAO ? '*'
          : tipo == DIVISAO ? '/' : '^';
  e->esq = a;
  e->dir = b;
  return e;
}

static Expr *negativo(Parser *p, int sinal, Expr *e) {
  Expr *n = ast_nova_expr(EX_NEG, NULL, POS(sinal));
  n->esq = e;
  return n;
}

static int eh_nome_condicao(const Parser *p, const char *nome_item) {
  for (const ItemDados *it = p->programa->itens; it; it = it->proximo) {
    if (it->nivel == 88 && !strcasecmp(it->nome, nome_item)) return 1;
  }
  return 0;
}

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

static Cond *nova_cond(int tipo, int i, Cond *a, Cond *b) {
  (void)i;
  Cond *c = ast_nova_cond(tipo, (Posicao){0, 0});
  c->a = a;
  c->b = b;
  return c;
}

static Cauda cauda(int tipo, const char *rel, int nao, Expr *dir, int classe) {
  Cauda k = {tipo, "", nao, dir, classe};
  if (rel) snprintf(k.rel, sizeof k.rel, "%s", rel);
  return k;
}

/* Completa a condicao que comeca com a expressao esq (no token inicio). */
static Cond *relacao(Parser *p, Expr *esq, Cauda k, Abreviacao *ab, int inicio) {
  if (k.tipo == 1) {
    ab->sujeito = esq;
    strcpy(ab->rel, k.rel);
    ab->negado = k.nao;
    return nova_relacao(esq, k.rel, k.dir, k.nao, POS(inicio));
  }
  if (k.tipo == 2) {
    Cond *c = ast_nova_cond(CD_CLASSE, POS(inicio));
    c->esq = esq;
    snprintf(c->classe, sizeof c->classe, "%s", T(k.classe)->texto);
    for (char *s = c->classe; *s; s++) *s = (char)toupper((unsigned char)*s);
    if (!k.nao) return c;
    Cond *n = ast_nova_cond(CD_NAO, c->pos);
    n->a = c;
    return n;
  }
  /* Operando isolado: nome de condicao (88) ou objeto de relacao abreviada. */
  if (ab->sujeito && !(esq->tipo == EX_REF && eh_nome_condicao(p, esq->texto)))
    return nova_relacao(ab->sujeito, ab->rel, esq, ab->negado, POS(inicio));
  Cond *c = ast_nova_cond(CD_NOME, POS(inicio));
  c->esq = esq;
  return c;
}

/* Fim de uma condicao completa: a proxima comeca sem relacao anterior. */
static Cond *fim_condicao(Parser *p, Cond *c) {
  memset(&p->ab[p->n_ab], 0, sizeof p->ab[p->n_ab]);
  return c;
}

static void abrir_parenteses(Parser *p, int i) {
  if (p->n_ab + 1 >= MAX_PILHA) {
    fprintf(stderr, "%s: condicao aninhada demais\n", p->arquivo);
    longjmp(p->erro, 1);
  }
  p->n_ab++;
  p->ab_inicio[p->n_ab] = i;
  memset(&p->ab[p->n_ab], 0, sizeof p->ab[p->n_ab]);
}

/* ---- Ponte com a analise semantica ---- */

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

/* ---- Comandos e blocos ---- */

/* Cria o comando e o anexa a lista corrente (paragrafo, THEN, ELSE, corpo). */
static Comando *novo_comando(Parser *p, TipoComando tipo, int verbo) {
  Comando *c = ast_novo_comando(tipo, POS(verbo));
  c->sentenca = p->sentenca;
  if (p->comandos) AST_ANEXAR(*p->comandos, c);
  return c;
}

static void pilha_cheia(Parser *p) {
  fprintf(stderr, "%s: instrucoes aninhadas demais\n", p->arquivo);
  longjmp(p->erro, 1);
}

/* Comando com blocos (IF, PERFORM, READ...): fica no topo enquanto aberto. */
static Comando *abrir(Parser *p, Comando *c) {
  if (p->n_abertos >= MAX_PILHA) pilha_cheia(p);
  p->abertos[p->n_abertos++] = c;
  return c;
}

static Comando *aberto(Parser *p) {
  return p->abertos[p->n_abertos - 1];
}

static void fechar(Parser *p) {
  p->n_abertos--;
}

/* Os comandos lidos a seguir vao para a lista indicada (bloco). */
static void entrar(Parser *p, Comando **lista) {
  if (p->n_listas >= MAX_PILHA) pilha_cheia(p);
  p->listas[p->n_listas++] = p->comandos;
  p->comandos = lista;
}

static void sair(Parser *p) {
  p->comandos = p->listas[--p->n_listas];
}

/* WRITE/REWRITE recebem o registro; a AST (e a regra 4) usa o arquivo. */
static const char *arquivo_do_registro(const Parser *p, const char *registro) {
  for (int i = 0; i < p->n_registros; i++) {
    if (!strcasecmp(p->registros[i].registro, registro)) return p->registros[i].arquivo;
  }
  return registro;
}

/* Comandos de OPEN e CLOSE: um por arquivo (OPEN INPUT A B gera dois). */
static void comandos_de_arquivo(Parser *p, TipoComando tipo, int modo, Expr *arquivos) {
  for (Expr *e = arquivos; e; e = e->proximo) {
    Comando *c = novo_comando(p, tipo, p->tok_verbo);
    c->pos = e->pos;
    c->opcao = modo;
    ast_copiar_nome(c->arquivo, e->texto);
  }
}

/* ADD/SUBTRACT/MULTIPLY/DIVIDE.
     lidos: valores da primeira lista (somados em ADD e SUBTRACT)
     expr:  com GIVING, a segunda lista (TO/FROM/BY/INTO ...), so lida
     alvos: itens que recebem o resultado; resto: REMAINDER
     opcao: DIVIDE INTO (1) ou BY (2); CORRESPONDING (3)
   Para a semantica: operandos = valores lidos; destino = alvos e resto. */
static void fechar_aritmetica(Parser *p, Comando *c, int verbo, Expr *lidos, Aritmetica *a,
                              Expr *resto) {
  c->lidos = lidos;
  c->com_giving = a->com_giving;
  if (a->com_giving) {
    c->expr = a->segunda;
    c->alvos = a->giving;
  } else {
    c->alvos = a->segunda;
  }
  c->resto = resto;
  free(a);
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
    snprintf(c->texto, sizeof c->texto, "%s CORRESPONDING", T(verbo)->texto);
  }
}

static Aritmetica *aritmetica(Expr *segunda, Expr *giving, int com_giving) {
  Aritmetica *a = ast_alocar(sizeof *a);
  a->segunda = segunda;
  a->giving = giving;
  a->com_giving = com_giving;
  return a;
}

/* ---- EVALUATE ---- */

static Objeto *objeto_de_condicao(Cond *c, int quando) {
  Objeto *o = ast_alocar(sizeof *o);
  if (c->tipo == CD_NAO && c->a->tipo == CD_NOME && quando) {
    o->negado = 1;
    c = c->a;
  }
  if (c->tipo == CD_NOME) {
    o->tipo = OBJ_VALOR;
    o->de = c->esq;
  } else {
    o->tipo = OBJ_COND;
    o->cond = c;
  }
  return o;
}

static Objeto *objeto_simples(TipoObjeto tipo) {
  Objeto *o = ast_alocar(sizeof *o);
  o->tipo = tipo;
  return o;
}

static void verificar_objeto(Comando *c, const Objeto *o) {
  verificar_expr(c, o->de);
  verificar_expr(c, o->ate);
  verificar_cond(c, o->cond);
}

/* Objeto de WHEN lido: entra no WHEN e passa ao sujeito seguinte. */
static void objeto_quando(Parser *p, Objeto *o) {
  Comando *c = p->ev[p->n_ev - 1].c;
  verificar_objeto(c, o);
  AST_ANEXAR(p->ev[p->n_ev - 1].q->objetos, o);
  if (p->ev[p->n_ev - 1].sujeito) p->ev[p->n_ev - 1].sujeito = p->ev[p->n_ev - 1].sujeito->proximo;
}

/* WHEN que comeca por operador ou teste de classe (WHEN LESS 18, WHEN > 5,
   WHEN IS NOT NUMERIC): condicao parcial, completada com o sujeito. Aceito
   como no GnuCOBOL, porque fontes reais usam (ex.: CAD0002A). So vale se o
   sujeito correspondente for um valor. */
static int sujeito_valor(Parser *p) {
  const Objeto *s = p->ev[p->n_ev - 1].sujeito;
  return s && s->tipo == OBJ_VALOR;
}

static void conferir_parcial(Parser *p, int i) {
  if (sujeito_valor(p)) return;
  /* Sem sujeito-valor, o WHEN e uma condicao completa, que nao comeca por
     comparador, IS ou classe; NOT ZERO e a negacao do literal ZERO. */
  if (igual(T(i), "NOT") && !eh_comparador(T(i + 1))) {
    if (!igual(T(i + 1), "ZERO")) erro_em(p, i + 1, "identificador");
    return;
  }
  erro_em(p, i, "identificador");
}

static Objeto *objeto_parcial(Parser *p, Cauda k, int inicio) {
  Abreviacao ab = {0};
  if (!sujeito_valor(p)) {
    /* WHEN NOT ZERO sem sujeito-valor */
    Cond *nome = ast_nova_cond(CD_NOME, POS(inicio + 1));
    nome->esq = literal(p, (Faixa){inicio + 1, inicio + 1}, 0);
    Cond *nao = ast_nova_cond(CD_NAO, POS(inicio));
    nao->a = nome;
    return objeto_de_condicao(nao, 1);
  }
  Objeto *o = objeto_simples(OBJ_COND);
  o->cond = relacao(p, p->ev[p->n_ev - 1].sujeito->de, k, &ab, inicio);
  return o;
}

/* ---- DATA DIVISION ---- */

/* Itens que dispensam PIC: o formato ja define o armazenamento. */
static int dispensa_pic(const TokenCobol *usage) {
  return usage && (igual(usage, "INDEX") || igual(usage, "POINTER") ||
                   igual(usage, "COMP-1") || igual(usage, "COMP-2") ||
                   igual(usage, "COMPUTATIONAL-1") || igual(usage, "COMPUTATIONAL-2"));
}

static int figura_numerica(const char *figura) {
  return figura && strspn(figura, "9SsVvPp()0123456789") == strlen(figura);
}

static const TokenCobol *uso_da_declaracao(Parser *p) {
  return p->decl.uso >= 0 ? T(p->decl.uso) : NULL;
}

/* Fim das clausulas no token i: exige VALUE no nivel 88, PIC no item
   elementar (o item sem PIC precisa ser grupo: o proximo nivel e maior) e
   o ponto final. Mensagem de erro, ou NULL se estiver tudo certo. */
static const char *falta_na_declaracao(Parser *p, int i) {
  Declaracao *d = &p->decl;
  if (d->n == 88 && !d->valor) return "clausula VALUE";
  if (!d->pic && d->n != 88 && !dispensa_pic(uso_da_declaracao(p))) {
    int proximo = igual(T(i), ".") ? nivel(T(i + 1)) : 0;
    if (d->n == 77 || proximo <= d->n || proximo > 49) return "clausula PIC ou subcampo";
  }
  if (!igual(T(i), ".")) return ".";
  return NULL;
}

static void fim_das_clausulas(Parser *p, int i) {
  const char *falta = falta_na_declaracao(p, i);
  if (falta) erro_em(p, i, falta);
}

/* Valida a cadeia de PIC (secao 3.3): simbolos de figura e repeticoes
   positivas entre parenteses, como 9(5), S9(3)V99, X(10), -ZZZ9.99. */
static void validar_figura(Parser *p, int i) {
  const char *c = T(i)->texto;
  int simbolos = 0;
  while (*c) {
    if (*c == '(') {
      if (!simbolos) erro_em(p, i, "figura PIC (por exemplo, 9(5), A ou X)");
      c++;
      size_t digitos = strspn(c, "0123456789");
      if (!digitos || c[digitos] != ')') erro_em(p, i, "figura PIC (por exemplo, 9(5), A ou X)");
      if (strspn(c, "0") == digitos) erro_em(p, i, "repeticao positiva na figura PIC");
      c += digitos + 1;
    } else if (strchr("9AXSVPZB0/,.+-*$CRDBEN", toupper((unsigned char)*c))) {
      simbolos++;
      c++;
    } else {
      erro_em(p, i, "figura PIC (por exemplo, 9(5), A ou X)");
    }
  }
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

static void memoria_insuficiente(Parser *p) {
  fprintf(stderr, "%s: memoria insuficiente\n", p->arquivo);
  longjmp(p->erro, 1);
}

/* Registra o item na AST. ZERO em item nao numerico vira o literal "0";
   o registro 01 de um FD passa a apontar para o arquivo (para o WRITE). */
static ItemDados *anexar_item(Parser *p, int n, const char *nome_item, const char *figura_pic,
                              ValorFaixa *valores, int nivel_tok) {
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
  ItemDados *item = ast_novo_item(n, nome_item, figura_pic, tipo, texto, POS(nivel_tok));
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
      if (!novo) memoria_insuficiente(p);
      p->registros = novo;
    }
    ast_copiar_nome(p->registros[p->n_registros].registro, nome_item);
    ast_copiar_nome(p->registros[p->n_registros].arquivo, p->fd_atual);
    p->n_registros++;
  }
  return item;
}

/* Indices de INDEXED BY: viram itens 77 no fim da DATA DIVISION. */
static void novo_indice(Parser *p, int i) {
  ItemDados *item = ast_novo_item(77, T(i)->texto, "9(9)", VALOR_NUMERICO, "1", POS(i));
  item->eh_indice = 1;
  item->uso = USO_INDICE;
  Expr *um = ast_nova_expr(EX_NUM, "1", POS(i));
  item->valores = ast_alocar(sizeof *item->valores);
  item->valores->de = um;
  AST_ANEXAR(p->indices, item);
}

/* Registro especial RETURN-CODE (como no GnuCOBOL): PIC S9(9) com valor 0,
   criado quando a PROCEDURE DIVISION o usa sem declara-lo. O STOP RUN
   devolve seu valor como codigo de saida. */
static void registro_especial_retorno(Parser *p, int inicio) {
  for (const ItemDados *it = p->programa->itens; it; it = it->proximo) {
    if (!strcasecmp(it->nome, "RETURN-CODE")) return;
  }
  for (const TokenCobol *t = T(inicio); t->tipo; t++) {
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

static void iniciar_declaracao(Parser *p, int i) {
  Declaracao *d = &p->decl;
  memset(d, 0, sizeof *d);
  d->inicio = i;
  d->n = nivel(T(i));
  d->nome = "";
  d->uso = -1;
  if (!((d->n >= 1 && d->n <= 49) || d->n == 66 || d->n == 77 || d->n == 88))
    erro_em(p, i, "nivel 01 a 49, 66, 77 ou 88");
  if (d->n == 1 || d->n == 77) area_a(p, i, "nivel");
  /* Ate o ponto final, os erros seguem as regras da declaracao. */
  d->ativa = d->n != 66;
}

static void fechar_declaracao(Parser *p, int ponto) {
  Declaracao *d = &p->decl;
  d->ativa = 0;
  int profundidade = profundidade_do_nivel(&p->resumo, d->n);
  int elementar = d->pic || d->n == 88 || dispensa_pic(uso_da_declaracao(p));
  emitir_linha(p, p->recuo_dados + profundidade, elementar ? "" : "[grupo] ", d->inicio, ponto);
  p->resumo.itens++;
  ItemDados *item = anexar_item(p, d->n, d->nome, d->figura, d->valores, d->inicio);
  item->ocorrencias = d->ocorrencias;
  ast_copiar_nome(item->redefine, d->redefine);
  item->uso = uso_do_token(uso_da_declaracao(p));
  item->sinal_separado = d->sinal_separado;
  item->sinal_inicial = d->sinal_inicial;
  item->justificado = d->justificado;
  item->branco_se_zero = d->branco_se_zero;
  ast_copiar_nome(item->indexado_por, d->indexado_por);
}

/* ---- Cabecalhos ---- */

static void cabecalho(Parser *p, int i, const char *divisao) {
  area_a(p, i, "cabecalho de divisao");
  emitir(p, 0, "%s DIVISION (linha %d)\n", divisao, origem_linha(T(i)->linha));
}

static void secao(Parser *p, int i, int recuo) {
  area_a(p, i, "secao");
  emitir(p, recuo, "%s SECTION\n", T(i)->texto);
}

/* Paragrafo cujo conteudo e uma unica entrada terminada por ponto, como
   SOURCE-COMPUTER. IBM-PC WITH DEBUGGING MODE. ou SPECIAL-NAMES.
   DECIMAL-POINT IS COMMA CRT STATUS IS TECLA. */
static void paragrafo_livre(Parser *p, int paragrafo, int recuo, Faixa texto) {
  char prefixo[64];
  for (int i = texto.ini; i <= texto.fim; i++) {
    if (igual(T(i), "DECIMAL-POINT") && igual(T(i + 1), "IS") && igual(T(i + 2), "COMMA"))
      p->virgula_decimal = 1;
  }
  snprintf(prefixo, sizeof prefixo, "%s: ", T(paragrafo)->texto);
  emitir_linha(p, recuo, prefixo, texto.ini, texto.fim + 1);
}

static void comentario(Parser *p, int paragrafo, int inicio, int fim) {
  char prefixo[64];
  snprintf(prefixo, sizeof prefixo, "%s: ", T(paragrafo)->texto);
  emitir_linha(p, 1, prefixo, inicio, fim);
}

static void novo_paragrafo(Parser *p, int i) {
  Paragrafo *par = ast_novo_paragrafo(T(i)->texto, igual(T(i + 1), "SECTION"), POS(i));
  AST_ANEXAR(p->programa->paragrafos, par);
  p->comandos = &par->comandos;
}

/* ---- Outras instrucoes ---- */

static Selecao *ultima_selecao(Parser *p) {
  Selecao *s = p->programa->selects;
  while (s->proximo) s = s->proximo;
  return s;
}

/* INITIALIZE ... REPLACING categoria [DATA] BY valor */
static void substituicao(Parser *p, int categoria, Expr *valor) {
  Comando *c = aberto(p);
  Expr *s = ast_nova_expr(EX_PALAVRA, T(categoria)->texto, POS(categoria));
  s->esq = valor;
  verificar_expr(c, s->esq);
  AST_ANEXAR(c->substituicoes, s);
}

/* Item de INSPECT TALLYING (com contador) ou REPLACING (sem). */
static void item_inspect(Parser *p, int tipo, Expr *valor, Expr *contador) {
  ItemInspect *it = ast_alocar(sizeof *it);
  it->contador = contador;
  it->tipo = tipo;
  it->valor = valor;
  if (valor) verificar_expr(p->inspect, valor);
  AST_ANEXAR(p->inspect->inspecoes, it);
  p->item_inspect = it;
}

static void novo_contador(Parser *p, Expr *contador) {
  verificar_expr(p->inspect, contador);
  p->contador_inspect = contador;
}

static void substituir_por(Parser *p, Expr *por) {
  p->item_inspect->por = por;
  verificar_expr(p->inspect, por);
}

static void novo_alvo_unstring(Parser *p, Expr *alvo) {
  AlvoUnstring *a = ast_alocar(sizeof *a);
  a->alvo = alvo;
  verificar_expr(aberto(p), alvo);
  AST_ANEXAR(aberto(p)->alvos_unstring, a);
  p->alvo_unstring = a;
}

static void argumento_call(Parser *p, Expr *arg) {
  verificar_expr(aberto(p), arg);
  AST_ANEXAR(aberto(p)->lidos, arg);
}

}

%define api.pure full
%expect 395
%define api.location.type {Faixa}
%define parse.error custom
%define parse.lac full
%locations
%param {Parser *p}

%initial-action {
  @$.ini = 0;
  @$.fim = -1;
}

%union {
  int idx;          /* tokens: indice no vetor; tambem numeros e opcoes */
  const char *txt;
  Expr *expr;
  Cond *cond;
  Comando *cmd;
  Objeto *obj;
  ValorFaixa *vf;
  Cauda cauda;
  Funcao fn;
  Sufixo *suf;
  Aritmetica *arit;
  Quando *quando;
}

/* Palavras reservadas: o lexer as entrega como RESERVADA (ou com tipo
   proprio, como DISPLAY); o adaptador escolhe o token pelo texto. */
%token <idx> K_IDENTIFICATION "IDENTIFICATION" K_ENVIRONMENT "ENVIRONMENT" K_DATA "DATA"
%token <idx> K_PROCEDURE "PROCEDURE" K_DIVISION "DIVISION" K_SECTION "SECTION" K_DISPLAY "DISPLAY"
%token <idx> K_ACCEPT "ACCEPT" K_PERFORM "PERFORM" K_STOP "STOP" K_RUN "RUN" K_IF "IF" K_ELSE "ELSE"
%token <idx> K_MOVE "MOVE" K_PROGRAM_ID "PROGRAM-ID" K_AUTHOR "AUTHOR" K_INSTALLATION "INSTALLATION"
%token <idx> K_DATE_WRITTEN "DATE-WRITTEN" K_DATE_COMPILED "DATE-COMPILED" K_SECURITY "SECURITY"
%token <idx> K_REMARKS "REMARKS" K_CONFIGURATION "CONFIGURATION" K_SOURCE_COMPUTER "SOURCE-COMPUTER"
%token <idx> K_OBJECT_COMPUTER "OBJECT-COMPUTER" K_SPECIAL_NAMES "SPECIAL-NAMES"
%token <idx> K_DECIMAL_POINT "DECIMAL-POINT" K_COMMA "COMMA" K_INPUT_OUTPUT "INPUT-OUTPUT"
%token <idx> K_FILE_CONTROL "FILE-CONTROL" K_SELECT "SELECT" K_OPTIONAL "OPTIONAL" K_ASSIGN "ASSIGN"
%token <idx> K_TO "TO" K_ORGANIZATION "ORGANIZATION" K_ACCESS "ACCESS" K_MODE "MODE"
%token <idx> K_RECORD "RECORD" K_KEY "KEY" K_STATUS "STATUS" K_LINE "LINE" K_SEQUENTIAL "SEQUENTIAL"
%token <idx> K_INDEXED "INDEXED" K_RELATIVE "RELATIVE" K_RANDOM "RANDOM" K_DYNAMIC "DYNAMIC"
%token <idx> K_FILE "FILE" K_WORKING_STORAGE "WORKING-STORAGE" K_LOCAL_STORAGE "LOCAL-STORAGE"
%token <idx> K_LINKAGE "LINKAGE" K_FD "FD" K_PIC "PIC" K_PICTURE "PICTURE" K_VALUE "VALUE"
%token <idx> K_VALUES "VALUES" K_IS "IS" K_OF "OF" K_IN "IN" K_OCCURS "OCCURS" K_TIMES "TIMES"
%token <idx> K_BY "BY" K_REDEFINES "REDEFINES" K_FILLER "FILLER" K_USAGE "USAGE" K_COMP "COMP"
%token <idx> K_COMP_3 "COMP-3" K_BINARY "BINARY" K_SIGN "SIGN" K_LEADING "LEADING"
%token <idx> K_TRAILING "TRAILING" K_SEPARATE "SEPARATE" K_CHARACTER "CHARACTER" K_THRU "THRU"
%token <idx> K_THROUGH "THROUGH" K_END "END" K_PROGRAM "PROGRAM" K_USING "USING" K_FROM "FROM"
%token <idx> K_INTO "INTO" K_GIVING "GIVING" K_ROUNDED "ROUNDED" K_REMAINDER "REMAINDER"
%token <idx> K_CORRESPONDING "CORRESPONDING" K_END_IF "END-IF" K_THEN "THEN" K_AND "AND" K_OR "OR"
%token <idx> K_NOT "NOT" K_EQUAL "EQUAL" K_GREATER "GREATER" K_LESS "LESS" K_THAN "THAN"
%token <idx> K_ZERO "ZERO" K_ZEROS "ZEROS" K_ZEROES "ZEROES" K_SPACE "SPACE" K_SPACES "SPACES"
%token <idx> K_TRUE "TRUE" K_FALSE "FALSE" K_HIGH_VALUES "HIGH-VALUES" K_LOW_VALUES "LOW-VALUES"
%token <idx> K_FUNCTION "FUNCTION" K_UNTIL "UNTIL" K_VARYING "VARYING" K_END_PERFORM "END-PERFORM"
%token <idx> K_INPUT "INPUT" K_OUTPUT "OUTPUT" K_I_O "I-O" K_EXTEND "EXTEND" K_END_READ "END-READ"
%token <idx> K_END_WRITE "END-WRITE" K_END_REWRITE "END-REWRITE" K_AT "AT" K_INVALID "INVALID"
%token <idx> K_NEXT "NEXT" K_END_START "END-START" K_WHEN "WHEN" K_OTHER "OTHER"
%token <idx> K_END_EVALUATE "END-EVALUATE" K_ALSO "ALSO" K_DELIMITED "DELIMITED" K_SIZE "SIZE"
%token <idx> K_WITH "WITH" K_POINTER "POINTER" K_END_STRING "END-STRING" K_ON "ON"
%token <idx> K_OVERFLOW "OVERFLOW" K_TALLYING "TALLYING" K_REPLACING "REPLACING"
%token <idx> K_CONVERTING "CONVERTING" K_FOR "FOR" K_ALL "ALL" K_FIRST "FIRST" K_BEFORE "BEFORE"
%token <idx> K_AFTER "AFTER" K_INITIAL "INITIAL" K_UPON "UPON" K_NO "NO" K_ADVANCING "ADVANCING"
%token <idx> K_RETURNING "RETURNING" K_ADD "ADD" K_SUBTRACT "SUBTRACT" K_MULTIPLY "MULTIPLY"
%token <idx> K_DIVIDE "DIVIDE" K_COMPUTE "COMPUTE" K_GO "GO" K_CONTINUE "CONTINUE" K_EXIT "EXIT"
%token <idx> K_GOBACK "GOBACK" K_OPEN "OPEN" K_CLOSE "CLOSE" K_READ "READ" K_WRITE "WRITE"
%token <idx> K_REWRITE "REWRITE" K_START "START" K_SET "SET" K_EVALUATE "EVALUATE" K_STRING "STRING"
%token <idx> K_INSPECT "INSPECT" K_INITIALIZE "INITIALIZE" K_UP "UP" K_DOWN "DOWN" K_ARE "ARE"
%token <idx> K_CHARACTERS "CHARACTERS" K_NUMERIC "NUMERIC" K_ALPHABETIC "ALPHABETIC"
%token <idx> K_POSITIVE "POSITIVE" K_NEGATIVE "NEGATIVE" K_ERROR "ERROR" K_END_ADD "END-ADD"
%token <idx> K_END_SUBTRACT "END-SUBTRACT" K_END_MULTIPLY "END-MULTIPLY" K_END_DIVIDE "END-DIVIDE"
%token <idx> K_END_COMPUTE "END-COMPUTE" K_TEST "TEST" K_PAGE "PAGE" K_LINES "LINES" K_CALL "CALL"
%token <idx> K_END_CALL "END-CALL" K_ALTER "ALTER" K_PROCEED "PROCEED" K_SEARCH "SEARCH"
%token <idx> K_END_SEARCH "END-SEARCH" K_EXCEPTION "EXCEPTION" K_REFERENCE "REFERENCE"
%token <idx> K_CONTENT "CONTENT" K_SENTENCE "SENTENCE" K_ALPHANUMERIC "ALPHANUMERIC"
%token <idx> K_ALTERNATE "ALTERNATE" K_DUPLICATES "DUPLICATES" K_DEPENDING "DEPENDING"
%token <idx> K_ASCENDING "ASCENDING" K_DESCENDING "DESCENDING" K_QUOTE "QUOTE" K_QUOTES "QUOTES"
%token <idx> K_HIGH_VALUE "HIGH-VALUE" K_LOW_VALUE "LOW-VALUE" K_NULL "NULL" K_NULLS "NULLS"
%token <idx> K_JUSTIFIED "JUSTIFIED" K_JUST "JUST" K_BLANK "BLANK" K_SYNC "SYNC"
%token <idx> K_SYNCHRONIZED "SYNCHRONIZED" K_EXTERNAL "EXTERNAL" K_GLOBAL "GLOBAL"
%token <idx> K_RENAMES "RENAMES" K_SD "SD" K_REPOSITORY "REPOSITORY" K_I_O_CONTROL "I-O-CONTROL"
%token <idx> K_COMP_1 "COMP-1" K_COMP_2 "COMP-2" K_COMP_4 "COMP-4" K_COMP_5 "COMP-5"
%token <idx> K_COMPUTATIONAL "COMPUTATIONAL" K_COMPUTATIONAL_1 "COMPUTATIONAL-1"
%token <idx> K_COMPUTATIONAL_2 "COMPUTATIONAL-2" K_COMPUTATIONAL_3 "COMPUTATIONAL-3"
%token <idx> K_COMPUTATIONAL_4 "COMPUTATIONAL-4" K_COMPUTATIONAL_5 "COMPUTATIONAL-5"
%token <idx> K_PACKED_DECIMAL "PACKED-DECIMAL" K_INDEX "INDEX" K_LOCK "LOCK" K_COMMON "COMMON"
%token <idx> K_SCREEN "SCREEN" K_REPORT "REPORT" K_UNSTRING "UNSTRING" K_END_UNSTRING "END-UNSTRING"
%token <idx> K_DELIMITER "DELIMITER" K_COUNT "COUNT" K_COLUMN "COLUMN" K_COL "COL"

/* Tipos de token contextuais, escolhidos pelo adaptador (yylex) olhando
   os tokens vizinhos. Cada um reproduz uma decisao que depende de mais de
   um token de antecipacao. */
%token <idx> K_IDENTIFICATION_DIV K_ENVIRONMENT_DIV K_DATA_DIV K_PROCEDURE_DIV
                                    /* palavra seguida de DIVISION */
%token <idx> K_ID_DIV K_ID_INICIO   /* ID DIVISION; ID no inicio do fonte */
%token <idx> K_FILE_SEC K_WORKING_STORAGE_SEC K_LOCAL_STORAGE_SEC K_LINKAGE_SEC
%token <idx> K_SCREEN_SEC K_REPORT_SEC      /* palavra seguida de SECTION */
%token <idx> K_NEXT_SENTENCE        /* NEXT seguido de SENTENCE */
%token <idx> K_END_PROGRAM          /* END seguido de PROGRAM */
%token <idx> K_ALL_ID               /* ALL seguido de identificador */
%token <idx> K_NOT_CMP              /* NOT seguido de comparador */
%token <idx> K_NOT_CLASSE           /* NOT seguido de IS ou de uma classe */
%token <idx> K_NOT_ON K_NOT_SIZE K_NOT_OVERFLOW K_NOT_EXCEPTION
%token <idx> K_NOT_AT               /* NOT seguido de AT, END ou INVALID */
%token <idx> K_ON_SIZE              /* ON seguido de SIZE */
%token <idx> K_OR_EQUAL             /* OR seguido de EQUAL */
%token <idx> K_OBJ_TRUE K_OBJ_FALSE /* TRUE/FALSE depois de EVALUATE, WHEN, ALSO */
%token <idx> T_ID                   /* identificador */
%token <idx> T_ID_A T_ID_B          /* rotulo: nome seguido de . ou SECTION, Area A ou B */
%token <idx> T_TIMES_ID T_TIMES_NUM /* identificador/numero seguido de TIMES */
%token <idx> T_LENGTH_OF            /* LENGTH seguido de OF */
%token <idx> T_ANY                  /* ANY em WHEN */
%token <idx> T_PARAGRAPH            /* EXIT PARAGRAPH */
%token <idx> T_DISK                 /* ASSIGN TO DISK "arquivo" */
%token <idx> T_NUMBER               /* AT LINE NUMBER */
%token <idx> T_LEFT T_RIGHT         /* SYNC LEFT/RIGHT, JUSTIFIED RIGHT */
%token <idx> T_YMD                  /* ACCEPT ... FROM DATE YYYYMMDD */
%token <idx> T_INIT_CAT             /* categorias de INITIALIZE REPLACING */
%token <idx> T_CLASSE_ID            /* ALPHABETIC-UPPER, ALPHABETIC-LOWER */
%token <idx> T_CATEGORIA            /* primeira categoria de INITIALIZE REPLACING */
%token <idx> T_NOME_FUNCAO          /* nome depois de FUNCTION */
%token <idx> T_ALTER_ORIGEM         /* paragrafo seguido de TO, depois de ALTER */
%token <idx> T_CONTADOR             /* identificador seguido de FOR em INSPECT TALLYING */
%token <idx> T_NUM                  /* numero com parte decimal */
%token <idx> T_INT T_INT_A T_INT_B  /* inteiro; inteiro usado como rotulo */
%token <idx> T_NIVEL66              /* nivel 66 no inicio de uma declaracao */
%token <idx> T_STR T_FIG            /* literal alfanumerico; figura de PIC */
%token <idx> T_TEXTO                /* texto livre: comentario, paragrafo, FD */
%token <idx> AP_EXPR AP_COND        /* "(" de expressao; "(" que pode abrir condicao */
%token <idx> POT "**"
%token <idx> '.' ',' ';' ')' ':' '=' '<' '>' '+' '-' '*' '/'

%left '+' '-'
%left '*' '/'
%right POT

%type <idx> nome nome_x nome_par rotulo cab_rotulo constante constante_x fig nome_programa
%type <idx> modo_open nivel_tok pic_kw value_kw uso_palavra par_ident sec_dados_kw
%type <idx> or_kw notk not_pref not_pref_w classe0 classe_z sinal_ini
%type <idx> tam_cab arq_cab ovf_cab exc_cab corr_opt giving_kw opcao_exit
%type <idx> aceitar_origem_opt antes_depois_inspect
%type <idx> com_noadv avanco_linhas set_op div_prep virgula_opt rounded_opt quando_cab
%type <idx> separador_opt nome_ou_filler66 todos_opt busca_todos
%type <txt> cmp cmp_relacional
%type <expr> expressao unario primario expr_c unario_c primario_c operando operando_x
%type <expr> literal literal_x referencia referencia_x referencia_a ref_cadeia_x ref_cadeia_a
%type <expr> operandos referencias refs_rounded ref_rounded segunda giving farg
%type <expr> tamanho_opt indices_resto fargs_resto into_opt from_opt delims delim_opt
%type <expr> remainder_opt
%type <fn> func_cadeia
%type <suf> sufixo
%type <cond> condicao cond_ou cond_e cond_nao cond_prim
%type <cond> condicao_w cond_ou_w cond_e_w cond_nao_w cond_prim_w
%type <cauda> cauda_opt cauda_rel cauda_parcial
%type <obj> obj_sujeito obj_quando
%type <vf> valores valor_faixa
%type <arit> add_meio arit_meio
%type <cmd> i_display i_accept i_move i_if i_perform i_arit i_compute i_read
%type <cmd> i_write i_start i_set i_evaluate i_string i_inspect i_unstring i_call i_alter
%type <cmd> i_search i_initialize

%start programa

%%

/* ================================================================== */
/* Programa                                                            */
/* ================================================================== */

programa:
    identificacao ambiente_opt dados_opt
      {
        AST_ANEXAR(p->programa->itens, p->indices);
        registro_especial_retorno(p, @$.fim + 1);
        p->programa->virgula_decimal = p->virgula_decimal;
      }
    procedimento
  ;

/* ================================================================== */
/* IDENTIFICATION DIVISION                                             */
/* ================================================================== */

identificacao:
    cab_identificacao K_PROGRAM_ID '.'
      { area_a(p, $2, "paragrafo"); }
    nome_programa
      {
        char nome_id[TAM_NOME * 2];
        snprintf(nome_id, sizeof nome_id, "%s", T($5)->texto);
        if (T($5)->tipo == STRING) { /* "PROG" -> PROG */
          size_t n = strlen(nome_id);
          if (n >= 2) {
            memmove(nome_id, nome_id + 1, n - 2);
            nome_id[n - 2] = '\0';
          }
        }
        p->programa = ast_novo_programa(nome_id, POS($5));
      }
    programa_tipo_opt '.'
      { emitir(p, 1, "PROGRAM-ID: %s\n", T($5)->texto); }
    paragrafos_ident
  ;

cab_identificacao:
    K_IDENTIFICATION K_DIVISION '.'      { cabecalho(p, $1, "IDENTIFICATION"); }
  | K_IDENTIFICATION_DIV K_DIVISION '.'  { cabecalho(p, $1, "IDENTIFICATION"); }
  | K_ID_DIV K_DIVISION '.'              { cabecalho(p, $1, "ID"); }
  | K_ID_INICIO K_DIVISION '.'           { cabecalho(p, $1, "ID"); }
  ;

/* Nome de programa: palavra ou literal ("PROG-1" ou 'PROG-1'). */
nome_programa: T_STR | nome ;

/* PROGRAM-ID. NOME [IS INITIAL|COMMON PROGRAM]. */
programa_tipo_opt:
    %empty
  | K_IS K_INITIAL programa_opt
  | K_IS K_COMMON programa_opt
  | K_INITIAL programa_opt
  | K_COMMON programa_opt
  ;

programa_opt: %empty | K_PROGRAM ;

paragrafos_ident: %empty | paragrafos_ident paragrafo_ident ;

/* Entrada de comentario: texto livre (pode conter pontos, como em
   2018.02.26) ate o proximo paragrafo ou cabecalho de divisao. */
paragrafo_ident:
    par_ident { area_a(p, $1, "paragrafo"); } '.' comentario_opt
  ;

comentario_opt:
    %empty
      { comentario(p, @$.ini - 2, @$.ini, @$.ini); }
  | T_TEXTO
      {
        /* O texto precisa terminar com ponto, que nao entra no resumo. */
        if (!igual(T(@1.fim), ".")) erro_em(p, @1.fim + 1, ".");
        comentario(p, @1.ini - 2, @1.ini, @1.fim);
      }
  ;

par_ident: K_AUTHOR | K_INSTALLATION | K_DATE_WRITTEN | K_DATE_COMPILED | K_SECURITY | K_REMARKS ;

/* ================================================================== */
/* ENVIRONMENT DIVISION                                                */
/* ================================================================== */

ambiente_opt:
    %empty
  | cab_ambiente configuracao_opt entrada_saida_opt
  ;

cab_ambiente:
    K_ENVIRONMENT K_DIVISION '.'      { cabecalho(p, $1, "ENVIRONMENT"); }
  | K_ENVIRONMENT_DIV K_DIVISION '.'  { cabecalho(p, $1, "ENVIRONMENT"); }
  ;

configuracao_opt:
    %empty
  | K_CONFIGURATION K_SECTION '.' { secao(p, $1, 1); } paragrafos_configuracao
  ;

paragrafos_configuracao: %empty | paragrafos_configuracao paragrafo_configuracao ;

paragrafo_configuracao:
    K_SOURCE_COMPUTER paragrafo_livre
  | K_OBJECT_COMPUTER paragrafo_livre
  | K_SPECIAL_NAMES paragrafo_livre
  | K_REPOSITORY paragrafo_livre
  ;

/* O paragrafo fica em $0 (o token anterior). */
paragrafo_livre:
    { area_a(p, @0.fim, "paragrafo"); } '.' conteudo_livre
  ;

conteudo_livre:
    %empty           { emitir(p, 2, "%s\n", T(@$.ini - 2)->texto); }
  | '.'              { paragrafo_livre(p, @$.ini - 2, 2, (Faixa){@1.ini, @1.ini - 1}); }
  | T_TEXTO '.'      { paragrafo_livre(p, @$.ini - 2, 2, @1); }
  ;

entrada_saida_opt:
    %empty
  | K_INPUT_OUTPUT K_SECTION '.' { secao(p, $1, 1); } controle_arquivos_opt controle_es_opt
  ;

controle_arquivos_opt:
    %empty
  | K_FILE_CONTROL { area_a(p, $1, "paragrafo"); } '.' { emitir(p, 2, "FILE-CONTROL\n"); } selecoes
  ;

controle_es_opt:
    %empty
  | K_I_O_CONTROL paragrafo_livre
  ;

selecoes: %empty | selecoes selecao ;

selecao:
    K_SELECT optional_opt nome K_ASSIGN to_opt disk_opt destino_fisico
      {
        int fisico = @7.ini;
        Selecao *sel = ast_novo_select(T($3)->texto, T(fisico)->texto, POS($3));
        sel->destino_literal = T(fisico)->tipo == STRING;
        sel->opcional = @2.fim >= @2.ini;
        sel->organizacao = ORG_SEQUENCIAL;
        AST_ANEXAR(p->programa->selects, sel);
      }
    clausulas_select '.'
      {
        emitir_linha(p, 3, "", $1, $10);
        p->resumo.arquivos++;
      }
  ;

optional_opt: %empty | K_OPTIONAL ;
to_opt: %empty | K_TO ;
disk_opt: %empty | T_DISK ;
destino_fisico: T_STR | nome ;

clausulas_select: %empty | clausulas_select clausula_select ;

clausula_select:
    K_ORGANIZATION is_opt organizacao
  | organizacao
  | K_ACCESS mode_opt is_opt modo_acesso
  | K_RECORD record_opt K_KEY is_opt referencia duplicatas_opt
  | K_ALTERNATE record_opt K_KEY is_opt referencia duplicatas_opt
  | K_FILE K_STATUS is_opt referencia    { ultima_selecao(p)->status = $4; }
  | K_STATUS is_opt referencia           { ultima_selecao(p)->status = $3; }
  | K_LOCK mode_opt is_opt nome
  ;

organizacao:
    K_LINE K_SEQUENTIAL  { ultima_selecao(p)->organizacao = ORG_LINHA_SEQUENCIAL; }
  | K_INDEXED            { ultima_selecao(p)->organizacao = ORG_INDEXADA; }
  | K_RELATIVE           { ultima_selecao(p)->organizacao = ORG_RELATIVA; }
  | K_SEQUENTIAL
  ;

modo_acesso: K_SEQUENTIAL | K_RANDOM | K_DYNAMIC ;
record_opt: %empty | K_RECORD ;
mode_opt: %empty | K_MODE ;
is_opt: %empty | K_IS ;
duplicatas_opt: %empty | K_WITH K_DUPLICATES | K_DUPLICATES ;

/* ================================================================== */
/* DATA DIVISION                                                       */
/* ================================================================== */

dados_opt:
    %empty
  | cab_dados declaracoes secoes_dados
  ;

cab_dados:
    K_DATA K_DIVISION '.'      { cabecalho(p, $1, "DATA"); p->recuo_dados = 2; }
  | K_DATA_DIV K_DIVISION '.'  { cabecalho(p, $1, "DATA"); p->recuo_dados = 2; }
  ;

secoes_dados: %empty | secoes_dados secao_dados ;

secao_dados:
    K_FILE_SEC K_SECTION '.'
      {
        p->fd_atual[0] = '\0';
        p->em_working = 0;
        p->secao_dados = 1;
        secao(p, $1, 1);
        p->recuo_dados = 2;
      }
    itens_arquivo
  | sec_dados_kw K_SECTION '.'
      {
        p->fd_atual[0] = '\0';
        p->em_working = T($1)->tipo && (igual(T($1), "WORKING-STORAGE") ||
                                        igual(T($1), "LOCAL-STORAGE"));
        p->secao_dados = igual(T($1), "LINKAGE") ? 2 : 0;
        secao(p, $1, 1);
        p->recuo_dados = 2;
      }
    declaracoes
  ;

sec_dados_kw: K_WORKING_STORAGE_SEC | K_LOCAL_STORAGE_SEC | K_LINKAGE_SEC | K_SCREEN_SEC | K_REPORT_SEC ;

itens_arquivo: %empty | itens_arquivo declaracao | itens_arquivo descritor_arquivo ;

declaracoes: %empty | declaracoes declaracao ;

/* FD/SD nome [clausulas descritivas: BLOCK CONTAINS, RECORD CONTAINS,
   LABEL RECORDS, DATA RECORD, RECORDING MODE...]. */
descritor_arquivo:
    fd_kw { area_a(p, @1.ini, "descritor"); } nome
      {
        AST_ANEXAR(p->programa->fds, ast_novo_fd(T($3)->texto, POS($3)));
        ast_copiar_nome(p->fd_atual, T($3)->texto);
      }
    texto_opt '.'
      {
        emitir_linha(p, 2, "", @1.ini, $6);
        p->recuo_dados = 3;
      }
  ;

fd_kw: K_FD | K_SD ;
texto_opt: %empty | T_TEXTO ;

/* T_TIMES_NUM: nivel seguido de TIMES por engano (01 TIMES X), para o erro sair no TIMES. */
nivel_tok: T_INT | T_INT_A | T_INT_B | T_TIMES_NUM ;

declaracao:
    nivel_tok { iniciar_declaracao(p, $1); } corpo_declaracao
      { fim_das_clausulas(p, @$.fim + 1); }
    '.'
      { fechar_declaracao(p, $5); }
  | T_NIVEL66 { iniciar_declaracao(p, $1); } nome_ou_filler66 K_RENAMES referencia thru_ref_opt '.'
      {
        /* Nivel 66 (RENAMES) aparece no resumo, mas nao na AST. */
        emitir_linha(p, p->recuo_dados, "", $1, $7);
        p->resumo.itens++;
      }
  ;

/* O nome e opcional (equivale a FILLER) quando a primeira clausula vem
   em seguida, como em 05 PIC X(10) VALUE SPACES. */
corpo_declaracao:
    K_FILLER { p->decl.nome = "FILLER"; } redefines_opt clausulas
  | nome { p->decl.nome = T($1)->texto; } redefines_opt clausulas
  | clausula_pic_value clausulas
  ;

nome_ou_filler66:
    K_FILLER
  | nome
  | pic_kw    { erro_em(p, $1, "RENAMES"); }
  | value_kw  { erro_em(p, $1, "RENAMES"); }
  ;

thru_ref_opt: %empty | thru_kw referencia ;
thru_kw: K_THRU | K_THROUGH ;

redefines_opt:
    %empty
  | K_REDEFINES referencia { ast_copiar_nome(p->decl.redefine, $2->texto); }
  ;

clausulas: %empty | clausulas clausula ;

clausula_pic_value: clausula_pic | clausula_value ;

clausula:
    clausula_pic
  | clausula_value
  | clausula_occurs
  | K_USAGE is_opt uso_palavra       { p->decl.uso = $3; }
  | uso_palavra
      {
        /* USAGE implicito: 05 X PIC 9(5) COMP-3. So um por item. */
        if (p->decl.uso >= 0) fim_das_clausulas(p, $1);
        p->decl.uso = $1;
      }
  | sinal_ini separate_opt
  | K_SIGN is_opt sinal_ini separate_opt
  | justified_kw right_opt                  { p->decl.justificado = 1; }
  | K_BLANK when_opt zeros_kw               { p->decl.branco_se_zero = 1; }
  | sync_kw lado_opt
  | K_EXTERNAL
  | K_GLOBAL
  ;

clausula_pic:
    pic_kw
      {
        if (p->decl.pic || p->decl.n == 88) fim_das_clausulas(p, $1);
        p->decl.pic = 1;
      }
    is_opt T_FIG
      {
        validar_figura(p, $4);
        p->decl.figura = T($4)->texto;
      }
  ;

clausula_value:
    value_kw
      {
        if (p->decl.valor) fim_das_clausulas(p, $1);
        p->decl.valor = 1;
      }
    is_are_opt valores
      { p->decl.valores = $4; }
  ;

pic_kw: K_PIC | K_PICTURE ;
value_kw: K_VALUE | K_VALUES ;
is_are_opt: %empty | K_IS | K_ARE ;

/* Varios valores (e faixas THRU) so no nivel 88. */
valores:
    valor_faixa
  | valores
      {
        if (p->decl.n != 88) fim_das_clausulas(p, @$.fim + 1);
      }
    separador_88 valor_faixa
      { $$ = $1; AST_ANEXAR($$, $4); }
  ;

separador_88: %empty | ',' ;

valor_faixa:
    literal
      { $$ = ast_alocar(sizeof *$$); $$->de = $1; }
  | literal thru_kw literal
      { $$ = ast_alocar(sizeof *$$); $$->de = $1; $$->ate = $3; }
  ;

clausula_occurs:
    K_OCCURS quantidade occurs_ate_opt times_opt dependendo_opt chaves_opt indexado_opt
  ;

quantidade:
    T_INT         { p->decl.ocorrencias = atoi(T($1)->texto); }
  | T_INT_A       { p->decl.ocorrencias = atoi(T($1)->texto); }
  | T_INT_B       { p->decl.ocorrencias = atoi(T($1)->texto); }
  | T_TIMES_NUM
      {
        if (!inteiro(T($1))) erro_em(p, $1, "quantidade inteira para OCCURS");
        p->decl.ocorrencias = atoi(T($1)->texto);
      }
  ;

occurs_ate_opt: %empty | K_TO quantidade ;
times_opt: %empty | K_TIMES ;
dependendo_opt: %empty | K_DEPENDING on_opt referencia ;
on_opt: %empty | K_ON ;
chaves_opt: %empty | chaves_opt ordem_kw key_opt is_opt referencias ;
ordem_kw: K_ASCENDING | K_DESCENDING ;
key_opt: %empty | K_KEY ;

indexado_opt:
    %empty
  | K_INDEXED K_BY indices_occurs
  ;

indices_occurs: indice_occurs | indices_occurs indice_occurs ;

indice_occurs:
    virgula_opt nome
      {
        if (!p->decl.indexado_por[0]) ast_copiar_nome(p->decl.indexado_por, T($2)->texto);
        novo_indice(p, $2);
      }
  ;

uso_palavra:
    K_COMP | K_COMP_1 | K_COMP_2 | K_COMP_3 | K_COMP_4 | K_COMP_5 | K_COMPUTATIONAL
  | K_COMPUTATIONAL_1 | K_COMPUTATIONAL_2 | K_COMPUTATIONAL_3 | K_COMPUTATIONAL_4
  | K_COMPUTATIONAL_5 | K_BINARY | K_PACKED_DECIMAL | K_DISPLAY | K_INDEX | K_POINTER
  ;

sinal_ini:
    K_LEADING   { p->decl.sinal_inicial = 1; }
  | K_TRAILING
  ;

separate_opt:
    %empty
  | K_SEPARATE character_opt { p->decl.sinal_separado = 1; }
  ;

character_opt: %empty | K_CHARACTER ;
justified_kw: K_JUSTIFIED | K_JUST ;
right_opt: %empty | T_RIGHT ;
when_opt: %empty | K_WHEN ;
zeros_kw: K_ZERO | K_ZEROS | K_ZEROES ;
sync_kw: K_SYNC | K_SYNCHRONIZED ;
lado_opt: %empty | T_LEFT | T_RIGHT ;

/* ================================================================== */
/* PROCEDURE DIVISION                                                  */
/* ================================================================== */

procedimento:
    proc_kw K_DIVISION
      { area_a(p, @1.ini, "cabecalho de divisao"); p->recuo_proc = 1; }
    using_opt '.'
      {
        emitir(p, 0, "PROCEDURE DIVISION (linha %d)\n", origem_linha(T(@1.ini)->linha));
        if (@4.fim >= @4.ini) emitir_linha(p, 1, "", @4.ini, @4.fim + 1);
      }
    corpo_procedimento fim_programa_opt
  ;

proc_kw: K_PROCEDURE | K_PROCEDURE_DIV ;

using_opt:
    %empty
  | K_USING usos
  ;

usos: uso | usos uso ;

uso:
    por_opt referencia virgula_opt
      { AST_ANEXAR(p->programa->usando, $2); }
  ;

por_opt: %empty | K_BY K_REFERENCE | K_BY K_VALUE ;
virgula_opt: %empty { $$ = 0; } | ',' { $$ = 1; } ;

corpo_procedimento: %empty | corpo_procedimento item_procedimento ;

item_procedimento:
    cab_rotulo K_SECTION
      {
        area_a(p, $1, "secao");
        emitir(p, 1, "SECTION %s (linha %d)\n", T($1)->texto, origem_linha(T($1)->linha));
        p->recuo_proc = 2;
      }
    '.'
  | cab_rotulo
      {
        area_a(p, $1, "paragrafo");
        emitir(p, p->recuo_proc, "PARAGRAFO %s (linha %d)\n", T($1)->texto,
               origem_linha(T($1)->linha));
        p->resumo.paragrafos++;
      }
    '.'
  | '.'   /* sentenca vazia: ponto isolado */
  | sentenca
  ;

cab_rotulo:
    rotulo { novo_paragrafo(p, $1); $$ = $1; }
  ;

rotulo: T_ID_A | T_ID_B | T_INT_A | T_INT_B ;

sentenca:
    {
      if (!p->comandos) {
        /* Sentencas antes do primeiro paragrafo: paragrafo sem nome. */
        Paragrafo *par = ast_novo_paragrafo("", 0, POS(@$.ini));
        AST_ANEXAR(p->programa->paragrafos, par);
        p->comandos = &par->comandos;
      }
    }
    instrucoes_sentenca '.'
      {
        p->resumo.sentencas++;
        p->sentenca++;
      }
  ;

/* Cada instrucao de primeiro nivel da sentenca vira uma linha do resumo;
   as aninhadas (IF, PERFORM em linha...) aparecem no texto da externa. */
instrucoes_sentenca: instrucao_sentenca | instrucoes_sentenca instrucao_sentenca ;

instrucao_sentenca:
    instrucao
      {
        char prefixo[32];
        snprintf(prefixo, sizeof prefixo, "[%d] ", origem_linha(T(@1.ini)->linha));
        emitir_linha(p, p->recuo_proc + 1, prefixo, @1.ini, @1.fim + 1);
        p->resumo.instrucoes++;
      }
  ;

fim_programa_opt:
    %empty
  | K_END_PROGRAM K_PROGRAM nome_programa '.'
      { emitir(p, 0, "END PROGRAM %s\n", T($3)->texto); }
  ;

/* Bloco de instrucoes (corpo de IF, PERFORM, AT END...): os comandos vao
   para a lista escolhida antes com entrar(). */
bloco: instrucao | bloco instrucao ;

/* ================================================================== */
/* Instrucoes                                                          */
/* ================================================================== */

instrucao:
    i_display | i_accept | i_move | i_if | i_stop | i_perform | i_go | i_arit | i_compute
  | i_open | i_close | i_initialize | i_read | i_write | i_start | i_set | i_evaluate
  | i_string | i_inspect | i_unstring | i_call | i_alter | i_search | i_exit | i_next
  | i_goback | i_continue
  ;

/* ---- DISPLAY / ACCEPT ---- */

i_display:
    K_DISPLAY <cmd>{ $$ = novo_comando(p, CMD_DISPLAY, $1); } operandos
      {
        $2->lidos = $3;
        for (Expr *e = $2->lidos; e; e = e->proximo) para_semantica($2, e, &$2->operandos);
      }
    posicao_tela upon_opt com_noadv
      { if ($7) $2->opcao = 1; $$ = $2; }
  ;

upon_opt: %empty | K_UPON nome ;

com_noadv:
    %empty                    { $$ = 0; }
  | K_WITH K_NO K_ADVANCING   { $$ = 1; }
  | K_NO K_ADVANCING          { $$ = 1; }
  ;

/* Extensao do GnuCOBOL para tela: AT LINE n COLUMN m, ou AT nnnn (ignorada). */
posicao_tela:
    %empty
  | K_AT operando
  | K_AT linhas_colunas
  ;

linhas_colunas: linha_coluna | linhas_colunas linha_coluna ;
linha_coluna: linha_coluna_kw number_opt operando ;
linha_coluna_kw: K_LINE | K_COLUMN | K_COL ;
number_opt: %empty | T_NUMBER ;

i_accept:
    K_ACCEPT <cmd>{ $$ = novo_comando(p, CMD_ACCEPT, $1); } referencia
      {
        $2->expr = $3;
        para_semantica($2, $3, &$2->destino);
      }
    posicao_tela aceitar_origem_opt
      { $2->opcao = $6; $$ = $2; }
  ;

aceitar_origem_opt:
    %empty  { $$ = 0; }
  | K_FROM nome ymd_opt
      {
        const TokenCobol *origem = T($2);
        int longo = @3.fim >= @3.ini;
        $$ = 0;
        if (igual(origem, "DATE")) $$ = longo ? ACEITAR_DATA_LONGA : ACEITAR_DATA;
        else if (igual(origem, "DAY")) $$ = longo ? ACEITAR_DIA_LONGO : ACEITAR_DIA;
        else if (igual(origem, "TIME")) $$ = ACEITAR_HORA;
        else if (igual(origem, "DAY-OF-WEEK")) $$ = ACEITAR_DIA_DA_SEMANA;
      }
  ;

ymd_opt: %empty | T_YMD ;

/* ---- MOVE ---- */

i_move:
    K_MOVE <cmd>{ $$ = novo_comando(p, CMD_MOVE, $1); } corr_opt operando K_TO referencias
      {
        Comando *c = $$ = $2;
        if ($3) c->opcao = 1;
        c->expr = $4;
        para_semantica(c, c->expr, &c->origem);
        c->alvos = $6;
        for (Expr *e = c->alvos; e; e = e->proximo) para_semantica(c, e, &c->destino);
        if (c->opcao == 1) {
          c->tipo = CMD_NAO_SUPORTADO;
          snprintf(c->texto, sizeof c->texto, "MOVE CORRESPONDING");
          c->origem = c->destino = NULL;
          verificar_expr(c, c->expr);
          for (Expr *e = c->alvos; e; e = e->proximo) verificar_expr(c, e);
        }
      }
  ;

corr_opt: %empty { $$ = 0; } | K_CORRESPONDING { $$ = 1; } ;

/* ---- IF ---- */

i_if:
    K_IF <cmd>{ $$ = abrir(p, novo_comando(p, CMD_IF, $1)); } condicao
      {
        $2->condicao = $3;
        verificar_cond($2, $3);
      }
    then_opt { entrar(p, &$2->entao); } bloco { sair(p); } senao_opt end_if_opt
      { fechar(p); $$ = $2; }
  ;

then_opt: %empty | K_THEN ;

senao_opt:
    %empty
  | K_ELSE { entrar(p, &aberto(p)->senao); } bloco { sair(p); }
  ;

/* Sem END-IF, o IF termina no ponto ou no terminador da instrucao que o
   contem (por exemplo END-PERFORM). */
end_if_opt: %empty | K_END_IF ;

/* ---- STOP RUN, GO TO, EXIT, NEXT SENTENCE, GOBACK, CONTINUE ---- */

i_stop: K_STOP K_RUN { novo_comando(p, CMD_STOP_RUN, $1); } ;

i_go:
    K_GO to_opt destino
      { ast_copiar_nome(novo_comando(p, CMD_GOTO, $1)->alvo, T(@3.ini)->texto); }
  ;

destino: nome_par of_in_opt ;
of_in_opt: %empty | of_in nome ;
of_in: K_OF | K_IN ;

i_exit:
    K_EXIT opcao_exit
      { novo_comando(p, CMD_EXIT, $1)->opcao = $2; }
  ;

opcao_exit:
    %empty         { $$ = 0; }
  | K_PERFORM      { $$ = SAIR_PERFORM; }
  | K_SECTION      { $$ = SAIR_SECAO; }
  | T_PARAGRAPH    { $$ = SAIR_PARAGRAFO; }
  | K_PROGRAM      { $$ = SAIR_PROGRAMA; }
  ;

i_next: K_NEXT_SENTENCE K_SENTENCE { novo_comando(p, CMD_PROXIMA_SENTENCA, $1); } ;

/* No programa principal encerra como STOP RUN; num subprograma (modulo
   chamado por CALL) volta para quem chamou. */
i_goback: K_GOBACK { novo_comando(p, CMD_STOP_RUN, $1)->opcao = 1; } ;

i_continue: K_CONTINUE { novo_comando(p, CMD_CONTINUE, $1); } ;

/* ---- PERFORM ---- */

i_perform:
    K_PERFORM <cmd>{ $$ = abrir(p, novo_comando(p, CMD_PERFORM, $1)); } corpo_perform
      { fechar(p); $$ = $2; }
  ;

corpo_perform:
    destino
      {
        Comando *c = aberto(p);
        ast_copiar_nome(c->alvo, T(@1.ini)->texto);
      }
    thru_destino_opt teste_opt variacao_perform_opt
  | { aberto(p)->em_linha = 1; } teste_opt variacao_perform_opt
      { entrar(p, &aberto(p)->corpo); } bloco { sair(p); } K_END_PERFORM
  ;

thru_destino_opt:
    %empty
  | thru_kw destino { ast_copiar_nome(aberto(p)->alvo_ate, T(@2.ini)->texto); }
  ;

teste_opt:
    %empty
  | K_WITH K_TEST K_AFTER    { aberto(p)->teste_depois = 1; }
  | K_WITH K_TEST K_BEFORE
  ;

variacao_perform_opt:
    %empty
  | K_VARYING variacoes
  | K_UNTIL condicao
      {
        aberto(p)->condicao = $2;
        verificar_cond(aberto(p), $2);
      }
  | T_TIMES_ID K_TIMES
      {
        aberto(p)->expr = referencia_nova(p, $1);
        verificar_expr(aberto(p), aberto(p)->expr);
      }
  | T_TIMES_NUM K_TIMES
      {
        aberto(p)->expr = literal(p, @1, 0);
        verificar_expr(aberto(p), aberto(p)->expr);
      }
  ;

variacoes: variacao | variacoes K_AFTER variacao ;

variacao:
    referencia K_FROM operando K_BY operando K_UNTIL condicao
      {
        Comando *c = aberto(p);
        Variacao *v = ast_alocar(sizeof *v);
        v->var = $1;
        v->de = $3;
        v->passo = $5;
        v->ate = $7;
        verificar_expr(c, v->var);
        verificar_expr(c, v->de);
        verificar_expr(c, v->passo);
        verificar_cond(c, v->ate);
        AST_ANEXAR(c->variacoes, v);
      }
  ;

/* ---- ADD / SUBTRACT / MULTIPLY / DIVIDE ---- */

i_arit:
    K_ADD <cmd>{ $$ = abrir(p, novo_comando(p, CMD_ADD, $1)); } corr_opt operandos add_meio
      remainder_opt { if ($3) $2->opcao = 3; fechar_aritmetica(p, $2, $1, $4, $5, $6); }
    tratamento_tamanho end_add_opt
      { fechar(p); $$ = $2; }
  | K_SUBTRACT <cmd>{ $$ = abrir(p, novo_comando(p, CMD_SUBTRACT, $1)); } corr_opt operandos
      K_FROM arit_meio remainder_opt
      { if ($3) $2->opcao = 3; fechar_aritmetica(p, $2, $1, $4, $6, $7); }
    tratamento_tamanho end_subtract_opt
      { fechar(p); $$ = $2; }
  | K_MULTIPLY <cmd>{ $$ = abrir(p, novo_comando(p, CMD_MULTIPLY, $1)); } corr_opt operandos
      K_BY arit_meio remainder_opt
      { if ($3) $2->opcao = 3; fechar_aritmetica(p, $2, $1, $4, $6, $7); }
    tratamento_tamanho end_multiply_opt
      { fechar(p); $$ = $2; }
  | K_DIVIDE <cmd>{ $$ = abrir(p, novo_comando(p, CMD_DIVIDE, $1)); } operando div_prep
      arit_meio remainder_opt
      { $2->opcao = $4; fechar_aritmetica(p, $2, $1, $3, $5, $6); }
    tratamento_tamanho end_divide_opt
      { fechar(p); $$ = $2; }
  ;

/* ADD A B GIVING C: no COBOL-85 o TO e opcional na forma GIVING. */
add_meio:
    K_TO arit_meio  { $$ = $2; }
  | giving          { $$ = aritmetica(NULL, $1, 1); }
  ;

arit_meio:
    segunda         { $$ = aritmetica($1, NULL, 0); }
  | segunda giving  { $$ = aritmetica($1, $2, 1); }
  | giving          { $$ = aritmetica(NULL, $1, 1); }
  ;

div_prep: K_INTO { $$ = 1; } | K_BY { $$ = 2; } ;

segunda:
    operando rounded_opt
      { $$ = $1; if ($2) $1->arredondar = 1; }
  | segunda referencia_x rounded_opt
      { $$ = $1; if ($3) $2->arredondar = 1; AST_ANEXAR($$, $2); }
  ;

giving:
    giving_kw referencia rounded_opt
      { $$ = $2; if ($3) $2->arredondar = 1; }
  | giving referencia_x rounded_opt
      { $$ = $1; if ($3) $2->arredondar = 1; AST_ANEXAR($$, $2); }
  ;

giving_kw: K_GIVING ;
rounded_opt: %empty { $$ = 0; } | K_ROUNDED { $$ = 1; } ;
remainder_opt: %empty { $$ = NULL; } | K_REMAINDER referencia { $$ = $2; } ;

end_add_opt: %empty | K_END_ADD ;
end_subtract_opt: %empty | K_END_SUBTRACT ;
end_multiply_opt: %empty | K_END_MULTIPLY ;
end_divide_opt: %empty | K_END_DIVIDE ;

/* [NOT] ON SIZE ERROR das instrucoes aritmeticas. */
tratamento_tamanho: %empty | tratamento_tamanho frase_tamanho ;

frase_tamanho:
    tam_cab K_ERROR
      { entrar(p, $1 ? &aberto(p)->corpo_nao : &aberto(p)->corpo); }
    bloco
      { sair(p); }
  ;

tam_cab:
    K_SIZE                     { $$ = 0; }
  | K_ON_SIZE K_SIZE           { $$ = 0; }
  | K_NOT_SIZE K_SIZE          { $$ = 1; }
  | K_NOT_ON on_kw K_SIZE      { $$ = 1; }
  ;

on_kw: K_ON | K_ON_SIZE ;

/* ---- COMPUTE ---- */

i_compute:
    K_COMPUTE <cmd>{ $$ = abrir(p, novo_comando(p, CMD_COMPUTE, $1)); } refs_rounded
      {
        $2->alvos = $3;
        for (Expr *e = $2->alvos; e; e = e->proximo) para_semantica($2, e, &$2->destino);
      }
    igual_kw expressao
      {
        $2->expr = $6;
        operandos_da_expressao($2, $2->expr);
      }
    tratamento_tamanho end_compute_opt
      { fechar(p); $$ = $2; }
  ;

igual_kw: '=' | K_EQUAL ;
end_compute_opt: %empty | K_END_COMPUTE ;

/* ---- OPEN / CLOSE ---- */

i_open:
    K_OPEN { p->tok_verbo = $1; } grupos_open
  ;

grupos_open: grupo_open | grupos_open grupo_open ;

grupo_open:
    modo_open referencias
      {
        int modo = igual(T($1), "INPUT") ? ABRIR_ENTRADA : igual(T($1), "OUTPUT") ? ABRIR_SAIDA
                   : igual(T($1), "I-O") ? ABRIR_ES : ABRIR_EXTENSAO;
        comandos_de_arquivo(p, CMD_OPEN, modo, $2);
      }
  ;

modo_open: K_INPUT | K_OUTPUT | K_I_O | K_EXTEND ;

i_close:
    K_CLOSE referencias
      {
        p->tok_verbo = $1;
        comandos_de_arquivo(p, CMD_CLOSE, 0, $2);
      }
    com_lock_opt
  ;

com_lock_opt: %empty | K_WITH K_LOCK ;

/* ---- INITIALIZE ---- */

i_initialize:
    K_INITIALIZE <cmd>{ $$ = abrir(p, novo_comando(p, CMD_INITIALIZE, $1)); } referencias
      {
        $2->alvos = $3;
        for (Expr *e = $2->alvos; e; e = e->proximo) verificar_expr($2, e);
      }
    substituicoes_opt
      { fechar(p); $$ = $2; }
  ;

substituicoes_opt:
    %empty
  | K_REPLACING substituicao_primeira substituicoes
  ;

substituicoes: %empty | substituicoes substituicao ;

/* A primeira categoria e qualquer palavra (ALPHANUMERIC, NUMERIC...). */
substituicao_primeira: T_CATEGORIA data_opt K_BY operando { substituicao(p, $1, $4); } ;

substituicao:
    categoria data_opt K_BY operando { substituicao(p, @1.ini, $4); }
  ;

categoria: K_ALPHANUMERIC | K_NUMERIC | K_ALPHABETIC | T_INIT_CAT ;
data_opt: %empty | K_DATA | K_DATA_DIV ;

/* ---- READ / WRITE / REWRITE / START ---- */

i_read:
    K_READ <cmd>{ $$ = abrir(p, novo_comando(p, CMD_READ, $1)); } nome
      {
        ast_copiar_nome($2->arquivo, T($3)->texto);
        $2->pos = POS($3);
      }
    proximo_opt into_opt
      {
        if ($6) {
          $2->expr = $6;
          verificar_expr($2, $6);
        }
      }
    chave_leitura_opt tratamento_arquivo end_read_opt
      { fechar(p); $$ = $2; }
  ;

proximo_opt: %empty | K_RECORD | next_kw record_opt ;
next_kw: K_NEXT | K_NEXT_SENTENCE ;
into_opt: %empty { $$ = NULL; } | K_INTO referencia { $$ = $2; } ;

chave_leitura_opt:
    %empty
  | K_KEY is_opt referencia { verificar_expr(aberto(p), $3); }
  ;

end_read_opt: %empty | K_END_READ ;

/* AT END / NOT AT END / INVALID KEY / NOT INVALID KEY */
tratamento_arquivo: %empty | tratamento_arquivo frase_arquivo ;

frase_arquivo:
    arq_cab
      { entrar(p, $1 ? &aberto(p)->corpo_nao : &aberto(p)->corpo); }
    bloco
      { sair(p); }
  ;

arq_cab:
    arq_fim                  { $$ = 0; }
  | K_NOT_AT arq_fim         { $$ = 1; }
  ;

arq_fim: K_AT K_END | K_END | K_INVALID key_opt ;

i_write:
    K_WRITE <cmd>{ $$ = abrir(p, novo_comando(p, CMD_WRITE, $1)); } corpo_write end_write_opt
      { fechar(p); $$ = $2; }
  | K_REWRITE <cmd>{ $$ = abrir(p, novo_comando(p, CMD_REWRITE, $1)); } corpo_write end_rewrite_opt
      { fechar(p); $$ = $2; }
  ;

corpo_write:
    referencia
      {
        Comando *c = aberto(p);
        c->alvos = $1;
        verificar_expr(c, c->alvos);
        ast_copiar_nome(c->arquivo, arquivo_do_registro(p, c->alvos->texto));
      }
    from_opt
      {
        if ($3) {
          aberto(p)->expr = $3;
          verificar_expr(aberto(p), $3);
        }
      }
    avanco_opt tratamento_arquivo
  ;

from_opt: %empty { $$ = NULL; } | K_FROM operando { $$ = $2; } ;

avanco_opt:
    %empty
  | antes_depois advancing_opt K_PAGE
      { aberto(p)->pagina = 1; }
  | antes_depois advancing_opt operando avanco_linhas
      {
        aberto(p)->avanco = $3;
        verificar_expr(aberto(p), $3);
      }
  ;

antes_depois:
    K_BEFORE  { aberto(p)->opcao = 1; }
  | K_AFTER   { aberto(p)->opcao = 2; }
  ;

advancing_opt: %empty | K_ADVANCING ;
avanco_linhas: %empty { $$ = 0; } | K_LINES { $$ = 0; } | K_LINE { $$ = 0; } ;
end_write_opt: %empty | K_END_WRITE ;
end_rewrite_opt: %empty | K_END_REWRITE ;

i_start:
    K_START
      <cmd>{
        $$ = abrir(p, novo_comando(p, CMD_NAO_SUPORTADO, $1));
        snprintf($$->texto, sizeof $$->texto, "START");
      }
    referencia { verificar_expr($2, $3); } chave_start_opt tratamento_arquivo end_start_opt
      { fechar(p); $$ = $2; }
  ;

chave_start_opt:
    %empty
  | K_KEY is_opt cmp referencia { verificar_expr(aberto(p), $4); }
  ;

end_start_opt: %empty | K_END_START ;

/* ---- SET ---- */

i_set:
    K_SET <cmd>{ $$ = novo_comando(p, CMD_SET, $1); } referencias
      {
        $2->alvos = $3;
        for (Expr *e = $2->alvos; e; e = e->proximo) verificar_expr($2, e);
      }
    set_op operando
      {
        Comando *c = $$ = $2;
        c->opcao = $5 >= 0 ? $5 : igual(T(@6.ini), "TRUE") ? SET_VERDADEIRO : SET_PARA;
        c->expr = $6;
        if (c->opcao != SET_VERDADEIRO) verificar_expr(c, c->expr);
      }
  ;

set_op:
    K_UP K_BY     { $$ = SET_SOMAR; }
  | K_DOWN K_BY   { $$ = SET_SUBTRAIR; }
  | K_TO          { $$ = -1; }
  ;

/* ---- EVALUATE ---- */

i_evaluate:
    K_EVALUATE
      <cmd>{
        Comando *c = $$ = abrir(p, novo_comando(p, CMD_EVALUATE, $1));
        if (p->n_ev >= MAX_PILHA) pilha_cheia(p);
        p->ev[p->n_ev].c = c;
        p->ev[p->n_ev].sujeito = NULL;
        p->ev[p->n_ev].q = NULL;
        p->n_ev++;
      }
    sujeitos K_WHEN quandos end_evaluate_opt
      { p->n_ev--; fechar(p); $$ = $2; }
  ;

sujeitos: sujeito | sujeitos K_ALSO sujeito ;

sujeito:
    obj_sujeito
      {
        Comando *c = aberto(p);
        verificar_objeto(c, $1);
        AST_ANEXAR(c->sujeitos, $1);
      }
  ;

obj_sujeito:
    K_OBJ_TRUE    { $$ = objeto_simples(OBJ_VERDADE); }
  | K_OBJ_FALSE   { $$ = objeto_simples(OBJ_FALSO); }
  | condicao      { $$ = objeto_de_condicao($1, 0); }
  ;

/* Um WHEN sem instrucoes so pode vir antes de outro WHEN. */
quandos:
    quando_com
  | quando_sem K_WHEN quandos
  | quando_com K_WHEN quandos
  ;

quando_sem: quando_cab ;

quando_com:
    quando_cab
      { entrar(p, &p->ev[p->n_ev - 1].q->comandos); }
    bloco
      { sair(p); }
  ;

quando_cab:
    K_OTHER
      {
        Quando *q = ast_alocar(sizeof *q);
        q->outro = 1;
        p->ev[p->n_ev - 1].q = q;
        AST_ANEXAR(p->ev[p->n_ev - 1].c->quandos, q);
        $$ = 0;
      }
  | {
      p->ev[p->n_ev - 1].q = ast_alocar(sizeof *p->ev[p->n_ev - 1].q);
      p->ev[p->n_ev - 1].sujeito = p->ev[p->n_ev - 1].c->sujeitos;
    }
    objetos_quando
      {
        AST_ANEXAR(p->ev[p->n_ev - 1].c->quandos, p->ev[p->n_ev - 1].q);
        $$ = 0;
      }
  ;

objetos_quando: objeto_quando | objetos_quando K_ALSO objeto_quando ;

objeto_quando: obj_quando { objeto_quando(p, $1); } ;

obj_quando:
    T_ANY         { $$ = objeto_simples(OBJ_QUALQUER); }
  | K_OBJ_TRUE    { $$ = objeto_simples(OBJ_VERDADE); }
  | K_OBJ_FALSE   { $$ = objeto_simples(OBJ_FALSO); }
  | { conferir_parcial(p, @$.ini); }
    cauda_parcial
      { $$ = objeto_parcial(p, $2, @2.ini); }
  | condicao_w
      { $$ = objeto_de_condicao($1, 1); }
  | condicao_w
      {
        /* WHEN a THRU b: so para valores. */
        Objeto *o = objeto_de_condicao($1, 1);
        if (o->tipo != OBJ_VALOR) erro_em(p, @$.fim + 1, "instrucao");
        $<obj>$ = o;
      }
    thru_kw expressao
      { $$ = $<obj>2; $$->ate = $4; }
  ;

end_evaluate_opt: %empty | K_END_EVALUATE ;

/* ---- STRING ---- */

i_string:
    K_STRING <cmd>{ $$ = abrir(p, novo_comando(p, CMD_STRING, $1)); } grupos_string K_INTO referencia
      {
        $2->alvos = $5;
        verificar_expr($2, $5);
      }
    ponteiro_opt tratamento_estouro end_string_opt
      { fechar(p); $$ = $2; }
  ;

grupos_string: grupo_string | grupos_string grupo_string ;

grupo_string:
    operandos delim_opt
      {
        Comando *c = aberto(p);
        verificar_expr(c, $2);
        for (Expr *e = $1; e;) {
          Expr *seguinte = e->proximo;
          e->proximo = NULL;
          ParteString *parte = ast_alocar(sizeof *parte);
          parte->valor = e;
          parte->delimitador = $2;
          AST_ANEXAR(c->partes, parte);
          verificar_expr(c, e);
          e = seguinte;
        }
      }
  ;

delim_opt:
    %empty                              { $$ = NULL; }
  | K_DELIMITED by_opt K_SIZE           { $$ = NULL; }
  | K_DELIMITED by_opt operando         { $$ = $3; }
  ;

by_opt: %empty | K_BY ;

ponteiro_opt:
    %empty
  | K_WITH K_POINTER referencia  { aberto(p)->ponteiro = $3; verificar_expr(aberto(p), $3); }
  | K_POINTER referencia         { aberto(p)->ponteiro = $2; verificar_expr(aberto(p), $2); }
  ;

end_string_opt: %empty | K_END_STRING ;

/* [NOT] ON OVERFLOW de STRING e UNSTRING. */
tratamento_estouro: %empty | tratamento_estouro frase_estouro ;

frase_estouro:
    ovf_cab
      { entrar(p, $1 ? &aberto(p)->corpo_nao : &aberto(p)->corpo); }
    bloco
      { sair(p); }
  ;

ovf_cab:
    on_kw K_OVERFLOW              { $$ = 0; }
  | K_OVERFLOW                    { $$ = 0; }
  | K_NOT_ON on_kw K_OVERFLOW     { $$ = 1; }
  | K_NOT_OVERFLOW K_OVERFLOW     { $$ = 1; }
  ;

/* ---- INSPECT ---- */

i_inspect:
    K_INSPECT <cmd>{ $$ = novo_comando(p, CMD_INSPECT, $1); } operando
      {
        $2->expr = $3;
        verificar_expr($2, $3);
        p->inspect = $2;
      }
    corpo_inspect
      { $$ = $2; }
  ;

corpo_inspect:
    K_CONVERTING operando K_TO operando
      {
        Comando *c = p->inspect;
        c->conversao_de = $2;
        c->conversao_para = $4;
        verificar_expr(c, $2);
        verificar_expr(c, $4);
      }
    limite_conversao_opt
  | K_TALLYING contagens substituicoes_inspect_opt
  | K_REPLACING substituicoes_inspect
  ;

limite_conversao_opt:
    %empty
  | antes_depois_inspect initial_opt operando
      {
        Comando *c = p->inspect;
        c->conversao_limite = $1;
        c->conversao_limite_valor = $3;
        verificar_expr(c, $3);
      }
  ;

antes_depois_inspect: K_BEFORE { $$ = 1; } | K_AFTER { $$ = 2; } ;
initial_opt: %empty | K_INITIAL ;

/* Outro contador so comeca num identificador seguido de FOR. */
contagens: contagem | contagens contagem_x ;

contagem: contador K_FOR itens_contagem ;
contagem_x: contador_x K_FOR itens_contagem ;

contador: referencia { novo_contador(p, $1); } | contador_x ;
contador_x: T_CONTADOR { novo_contador(p, referencia_nova(p, $1)); } ;

itens_contagem: item_contagem | itens_contagem item_contagem ;

item_contagem:
    K_CHARACTERS { item_inspect(p, INS_CARACTERES, NULL, p->contador_inspect); }
    limite_inspect_opt
  | todos_kw operando { item_inspect(p, INS_TODOS, $2, p->contador_inspect); }
    limite_inspect_opt
  | K_LEADING operando { item_inspect(p, INS_INICIAIS, $2, p->contador_inspect); }
    limite_inspect_opt
  ;

todos_kw: K_ALL | K_ALL_ID ;

substituicoes_inspect_opt: %empty | K_REPLACING substituicoes_inspect ;

substituicoes_inspect: substituicao_inspect | substituicoes_inspect substituicao_inspect ;

substituicao_inspect:
    K_CHARACTERS K_BY operando
      { item_inspect(p, INS_CARACTERES, NULL, NULL); substituir_por(p, $3); }
    limite_inspect_opt
  | todos_kw operando K_BY operando
      { item_inspect(p, INS_TODOS, $2, NULL); substituir_por(p, $4); }
    limite_inspect_opt
  | K_LEADING operando K_BY operando
      { item_inspect(p, INS_INICIAIS, $2, NULL); substituir_por(p, $4); }
    limite_inspect_opt
  | K_FIRST operando K_BY operando
      { item_inspect(p, INS_PRIMEIRO, $2, NULL); substituir_por(p, $4); }
    limite_inspect_opt
  ;

limite_inspect_opt:
    %empty
  | antes_depois_inspect initial_opt operando
      {
        ItemInspect *it = p->item_inspect;
        it->limite = $1;
        it->limite_valor = $3;
        verificar_expr(p->inspect, $3);
      }
  ;

/* ---- UNSTRING ---- */

i_unstring:
    K_UNSTRING <cmd>{ $$ = abrir(p, novo_comando(p, CMD_UNSTRING, $1)); } referencia
      {
        $2->expr = $3;
        verificar_expr($2, $3);
      }
    delimitadores_opt K_INTO alvos_unstring ponteiro_opt contador_opt tratamento_estouro
    end_unstring_opt
      { fechar(p); $$ = $2; }
  ;

delimitadores_opt:
    %empty
  | K_DELIMITED by_opt delims
  ;

delims:
    operando
      { verificar_expr(aberto(p), $1); AST_ANEXAR(aberto(p)->delimitadores, $1); $$ = $1; }
  | delims or_kw operando
      { verificar_expr(aberto(p), $3); AST_ANEXAR(aberto(p)->delimitadores, $3); $$ = $1; }
  ;

alvos_unstring: alvo_unstring | alvos_unstring alvo_unstring_x ;

alvo_unstring: referencia { novo_alvo_unstring(p, $1); } partes_alvo virgula_opt ;
alvo_unstring_x: referencia_x { novo_alvo_unstring(p, $1); } partes_alvo virgula_opt ;

partes_alvo: delimitador_em_opt contador_em_opt ;

delimitador_em_opt:
    %empty
  | K_DELIMITER in_opt referencia
      { p->alvo_unstring->delimitador_em = $3; verificar_expr(aberto(p), $3); }
  ;

contador_em_opt:
    %empty
  | K_COUNT in_opt referencia
      { p->alvo_unstring->contador = $3; verificar_expr(aberto(p), $3); }
  ;

in_opt: %empty | K_IN ;

contador_opt:
    %empty
  | K_TALLYING in_opt referencia { aberto(p)->contador = $3; verificar_expr(aberto(p), $3); }
  ;

end_unstring_opt: %empty | K_END_UNSTRING ;

/* ---- CALL ---- */

i_call:
    K_CALL <cmd>{ $$ = abrir(p, novo_comando(p, CMD_CALL, $1)); } operando
      {
        Comando *c = $2;
        snprintf(c->texto, sizeof c->texto, "CALL %s", $3->texto ? $3->texto : "");
        c->expr = $3;
        if ($3->tipo != EX_STR) verificar_expr(c, $3);
      }
    using_call_opt retorno_opt tratamento_excecao end_call_opt
      { fechar(p); $$ = $2; }
  ;

using_call_opt:
    %empty
  | K_USING argumento argumentos
  ;

argumentos: %empty | argumentos argumento_x ;

argumento: por_call_opt operando virgula_opt { argumento_call(p, $2); } ;

argumento_x:
    por_call operando virgula_opt { argumento_call(p, $2); }
  | operando_x virgula_opt { argumento_call(p, $1); }
  ;

por_call_opt: %empty | por_call ;
por_call: K_BY K_REFERENCE | K_BY K_CONTENT | K_BY K_VALUE ;

retorno_opt:
    %empty
  | K_RETURNING referencia { verificar_expr(aberto(p), $2); }
  | K_GIVING referencia { verificar_expr(aberto(p), $2); }
  ;

tratamento_excecao: %empty | tratamento_excecao frase_excecao ;

frase_excecao:
    exc_cab
      { entrar(p, $1 ? &aberto(p)->corpo_nao : &aberto(p)->corpo); }
    bloco
      { sair(p); }
  ;

exc_cab:
    on_kw excecao_kw               { $$ = 0; }
  | excecao_kw                     { $$ = 0; }
  | K_NOT_ON on_kw excecao_kw      { $$ = 1; }
  | K_NOT_EXCEPTION excecao_kw     { $$ = 1; }
  ;

excecao_kw: K_EXCEPTION | K_OVERFLOW ;
end_call_opt: %empty | K_END_CALL ;

/* ---- ALTER ---- */

i_alter:
    K_ALTER
      <cmd>{
        $$ = novo_comando(p, CMD_NAO_SUPORTADO, $1);
        snprintf($$->texto, sizeof $$->texto, "ALTER");
      }
    alteracoes
      { $$ = $2; }
  ;

/* ALTER A TO B C TO D: o proximo par so comeca num nome seguido de TO. */
alteracoes: alteracao | alteracoes alteracao_x ;
alteracao: origem_alter K_TO proceed_opt destino ;
alteracao_x: T_ALTER_ORIGEM K_TO proceed_opt destino ;
origem_alter: T_ALTER_ORIGEM | destino ;
proceed_opt: %empty | K_PROCEED K_TO ;

/* ---- SEARCH ---- */

i_search:
    K_SEARCH <cmd>{ $$ = abrir(p, novo_comando(p, CMD_SEARCH, $1)); } busca_todos referencia
      {
        if ($3) $2->opcao = 1;
        $2->expr = $4;
        verificar_expr($2, $4);
      }
    varying_opt fim_busca_opt quandos_busca end_search_opt
      { fechar(p); $$ = $2; }
  ;

busca_todos: %empty { $$ = 0; } | todos_kw { $$ = 1; } ;

varying_opt:
    %empty
  | K_VARYING referencia { aberto(p)->ponteiro = $2; verificar_expr(aberto(p), $2); }
  ;

fim_busca_opt:
    %empty
  | K_AT K_END { entrar(p, &aberto(p)->corpo); } bloco { sair(p); }
  ;

quandos_busca: %empty | quandos_busca quando_busca ;

quando_busca:
    K_WHEN condicao
      {
        Quando *q = ast_alocar(sizeof *q);
        Objeto *o = ast_alocar(sizeof *o);
        o->tipo = OBJ_COND;
        o->cond = $2;
        verificar_cond(aberto(p), o->cond);
        q->objetos = o;
        $<quando>$ = q;
        entrar(p, &q->comandos);
      }
    bloco
      {
        sair(p);
        AST_ANEXAR(aberto(p)->quandos, $<quando>3);
      }
  ;

end_search_opt: %empty | K_END_SEARCH ;

/* ================================================================== */
/* Condicoes                                                           */
/* ================================================================== */

/* Precedencia: NOT > AND > OR. */
condicao: cond_ou { $$ = fim_condicao(p, $1); } ;

cond_ou:
    cond_e
  | cond_ou or_kw cond_e   { $$ = nova_cond(CD_OU, $2, $1, $3); $$->pos = POS($2); }
  ;

cond_e:
    cond_nao
  | cond_e K_AND cond_nao  { $$ = nova_cond(CD_E, $2, $1, $3); $$->pos = POS($2); }
  ;

cond_nao:
    not_pref cond_nao      { $$ = nova_cond(CD_NAO, $1, $2, NULL); $$->pos = POS($1); }
  | cond_prim
  ;

cond_prim:
    abreviada_sem_sujeito cmp expressao
      {
        /* Relacao abreviada sem sujeito: A > 1 AND < 5 */
        Abreviacao *ab = &p->ab[p->n_ab];
        $$ = nova_relacao(ab->sujeito, $2, $3, 0, POS(@2.ini));
      }
  | AP_COND { abrir_parenteses(p, $1); } cond_ou ')'
      { p->n_ab--; $$ = $3; }
  | expr_c cauda_opt
      { $$ = relacao(p, $1, $2, &p->ab[p->n_ab], @1.ini); }
  ;

/* Sem relacao anterior, o comparador nao tem sujeito: e o lugar de um
   operando. */
abreviada_sem_sujeito:
    %empty
      {
        if (!p->ab[p->n_ab].sujeito) erro_em(p, @$.ini, "identificador");
      }
  ;

/* Condicao de WHEN do EVALUATE: os comecos de condicao parcial (WHEN > 5,
   WHEN NOT NUMERIC) ficam com cauda_parcial. */
condicao_w: cond_ou_w { $$ = fim_condicao(p, $1); } ;

cond_ou_w:
    cond_e_w
  | cond_ou_w or_kw cond_e   { $$ = nova_cond(CD_OU, $2, $1, $3); $$->pos = POS($2); }
  ;

cond_e_w:
    cond_nao_w
  | cond_e_w K_AND cond_nao  { $$ = nova_cond(CD_E, $2, $1, $3); $$->pos = POS($2); }
  ;

cond_nao_w:
    not_pref_w cond_nao      { $$ = nova_cond(CD_NAO, $1, $2, NULL); $$->pos = POS($1); }
  | cond_prim_w
  ;

cond_prim_w:
    AP_COND { abrir_parenteses(p, $1); } cond_ou ')'
      { p->n_ab--; $$ = $3; }
  | expr_c cauda_opt
      { $$ = relacao(p, $1, $2, &p->ab[p->n_ab], @1.ini); }
  ;

or_kw: K_OR | K_OR_EQUAL ;

not_pref: K_NOT | K_NOT_CLASSE | K_NOT_ON | K_NOT_SIZE | K_NOT_OVERFLOW | K_NOT_EXCEPTION | K_NOT_AT ;
not_pref_w: K_NOT | K_NOT_ON | K_NOT_SIZE | K_NOT_OVERFLOW | K_NOT_EXCEPTION | K_NOT_AT ;
notk: not_pref | K_NOT_CMP ;

cauda_opt:
    %empty     { $$ = cauda(0, NULL, 0, NULL, 0); }
  | cauda_rel
  ;

cauda_rel:
    cmp expressao                     { $$ = cauda(1, $1, 0, $2, 0); }
  | K_IS cmp expressao                { $$ = cauda(1, $2, 0, $3, 0); }
  | notk cmp expressao                { $$ = cauda(1, $2, 1, $3, 0); }
  | K_IS notk cmp expressao           { $$ = cauda(1, $3, 1, $4, 0); }
  | classe0                           { $$ = cauda(2, NULL, 0, NULL, $1); }
  | K_IS classe_z                     { $$ = cauda(2, NULL, 0, NULL, $2); }
  | notk classe_z                     { $$ = cauda(2, NULL, 1, NULL, $2); }
  | K_IS notk classe_z                { $$ = cauda(2, NULL, 1, NULL, $3); }
  ;

cauda_parcial:
    cmp expressao                     { $$ = cauda(1, $1, 0, $2, 0); }
  | K_IS cmp expressao                { $$ = cauda(1, $2, 0, $3, 0); }
  | K_NOT_CMP cmp expressao           { $$ = cauda(1, $2, 1, $3, 0); }
  | K_IS notk cmp expressao           { $$ = cauda(1, $3, 1, $4, 0); }
  | classe0                           { $$ = cauda(2, NULL, 0, NULL, $1); }
  | K_IS classe_z                     { $$ = cauda(2, NULL, 0, NULL, $2); }
  | K_NOT_CLASSE classe_z             { $$ = cauda(2, NULL, 1, NULL, $2); }
  | K_IS notk classe_z                { $$ = cauda(2, NULL, 1, NULL, $3); }
  ;

classe0: K_NUMERIC | K_ALPHABETIC | T_CLASSE_ID | K_POSITIVE | K_NEGATIVE ;
classe_z: classe0 | K_ZERO ;

/* Operador relacional: "=", "<", ">", "<=", ">=", "<>". */
cmp:
    cmp_relacional
  | K_EQUAL to_opt                            { $$ = "="; }
  | K_GREATER than_opt                        { $$ = ">"; }
  | K_GREATER than_opt K_OR_EQUAL K_EQUAL to_opt  { $$ = ">="; }
  | K_LESS than_opt                           { $$ = "<"; }
  | K_LESS than_opt K_OR_EQUAL K_EQUAL to_opt     { $$ = "<="; }
  ;

cmp_relacional:
    '='       { $$ = "="; }
  | '>'       { $$ = ">"; }
  | '>' '='   { $$ = ">="; }
  | '<'       { $$ = "<"; }
  | '<' '='   { $$ = "<="; }
  | '<' '>'   { $$ = "<>"; }
  ;

than_opt: %empty | K_THAN ;

/* ================================================================== */
/* Expressoes                                                          */
/* ================================================================== */

/* ** tem prioridade maior que * e /, que tem prioridade maior que + e -.
   O sinal (+ ou -) vale so para o operando que vem logo depois. */
expressao:
    expressao '+' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expressao '-' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expressao '*' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expressao '/' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expressao POT expressao     { $$ = binaria(p, $1, $2, $3); }
  | unario
  ;

unario:
    '+' primario    { $$ = $2; }
  | '-' primario    { $$ = negativo(p, $1, $2); }
  | primario
  ;

primario:
    ap expressao ')'  { $$ = $2; }
  | operando
  ;

ap: AP_EXPR | AP_COND ;

/* Expressao no comeco de uma condicao: um "(" que abre condicao fica com
   cond_prim. */
expr_c:
    expr_c '+' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expr_c '-' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expr_c '*' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expr_c '/' expressao     { $$ = binaria(p, $1, $2, $3); }
  | expr_c POT expressao     { $$ = binaria(p, $1, $2, $3); }
  | unario_c
  ;

unario_c:
    '+' primario    { $$ = $2; }
  | '-' primario    { $$ = negativo(p, $1, $2); }
  | primario_c
  ;

primario_c:
    AP_EXPR expressao ')'  { $$ = $2; }
  | operando
  ;

/* ================================================================== */
/* Operandos e referencias                                             */
/* ================================================================== */

/* operando_x e referencia_x nao comecam por rotulo na Area A: e assim que
   uma lista de operandos termina antes do proximo paragrafo. */
operando:
    operando_x
  | referencia_a
  | T_INT_A          { $$ = literal(p, @1, 0); }
  ;

operando_x:
    literal_x
  | K_ALL_ID referencia   { $$ = $2; $$->todos = 1; }  /* ALL identificador (UNSTRING, INSPECT) */
  | func_cadeia           { $$ = $1.e; }
  | referencia_x
  ;

literal:
    todos_opt constante   { $$ = literal(p, @2, $1); }
  ;

literal_x:
    constante_x           { $$ = literal(p, @1, 0); }
  | K_ALL constante       { $$ = literal(p, @2, 1); }
  ;

todos_opt: %empty { $$ = 0; } | K_ALL { $$ = 1; } | K_ALL_ID { $$ = 1; } ;

constante: constante_x | T_INT_A ;

constante_x: T_NUM | T_INT | T_INT_B | T_TIMES_NUM | T_STR | fig | K_TRUE | K_FALSE ;

fig:
    K_ZERO | K_ZEROS | K_ZEROES | K_SPACE | K_SPACES | K_HIGH_VALUES | K_LOW_VALUES
  | K_HIGH_VALUE | K_LOW_VALUE | K_QUOTE | K_QUOTES | K_NULL | K_NULLS
  ;

referencia: referencia_x | referencia_a ;

referencia_x:
    ref_cadeia_x
  | T_LENGTH_OF K_OF referencia   /* LENGTH OF X: registrador especial com o tamanho de X */
      { $$ = $3; $$->tamanho_de = 1; }
  ;

referencia_a: ref_cadeia_a ;

ref_cadeia_x:
    nome_x                  { $$ = referencia_nova(p, $1); }
  | ref_cadeia_x sufixo     { $$ = aplicar_sufixo($1, $2); }
  ;

ref_cadeia_a:
    T_ID_A                  { $$ = referencia_nova(p, $1); }
  | ref_cadeia_a sufixo     { $$ = aplicar_sufixo($1, $2); }
  ;

sufixo:
    of_in nome
      { $$ = sufixo_novo(0); $$->nome = T($2)->texto; }
  | ap expressao indices_resto ')'
      { $$ = sufixo_novo(1); $$->indices = $2; AST_ANEXAR($$->indices, $3); }
  | ap expressao ':' tamanho_opt ')'
      { $$ = sufixo_novo(2); $$->inicio = $2; $$->tamanho = $4; }
  ;

indices_resto:
    %empty                                 { $$ = NULL; }
  | indices_resto virgula_opt expressao    { $$ = $1; AST_ANEXAR($$, $3); }
  ;

tamanho_opt: %empty { $$ = NULL; } | expressao ;

/* Funcao intrinseca: argumentos e/ou referencia parcial:
   F(A), F(A)(1:8), CURRENT-DATE(1:8). */
func_cadeia:
    K_FUNCTION T_NOME_FUNCAO
      {
        $$.e = ast_nova_expr(EX_FUNC, T($2)->texto, POS($1));
        $$.primeiro_grupo = 1;
      }
  | func_cadeia ap ')'
      { $$ = $1; $$.primeiro_grupo = 0; }
  | func_cadeia ap farg ':' tamanho_opt ')'
      {
        $$ = $1;
        $$.e->ref_inicio = $3;
        $$.e->ref_tamanho = $5;
        $$.primeiro_grupo = 0;
      }
  | func_cadeia ap farg
      { if (!$1.primeiro_grupo) erro_em(p, @$.fim + 1, ":"); }
    fargs_resto ')'
      {
        $$ = $1;
        AST_ANEXAR($$.e->args, $3);
        AST_ANEXAR($$.e->args, $5);
        $$.primeiro_grupo = 0;
      }
  ;

farg:
    K_LEADING    { $$ = ast_nova_expr(EX_PALAVRA, T($1)->texto, POS($1)); }
  | K_TRAILING   { $$ = ast_nova_expr(EX_PALAVRA, T($1)->texto, POS($1)); }
  | expressao
  ;

fargs_resto:
    %empty                           { $$ = NULL; }
  | fargs_resto virgula_opt farg     { $$ = $1; AST_ANEXAR($$, $3); }
  ;

/* Lista de operandos (DISPLAY, STRING...): devolvida encadeada. */
operandos:
    operando_x
  | operandos operando_x               { $$ = $1; AST_ANEXAR($$, $2); }
  | operandos separador operando       { $$ = $1; AST_ANEXAR($$, $3); }
  ;

separador: ',' | ';' ;
separador_opt: %empty { $$ = 0; } | separador { $$ = 1; } ;

/* Lista de referencias (MOVE ... TO, SET, OPEN...). */
referencias:
    separador_opt referencia           { $$ = $2; }
  | referencias separador referencia   { $$ = $1; AST_ANEXAR($$, $3); }
  | referencias referencia_x           { $$ = $1; AST_ANEXAR($$, $2); }
  ;

/* Com ROUNDED opcional depois de cada uma (COMPUTE). */
refs_rounded:
    separador_opt ref_rounded             { $$ = $2; }
  | refs_rounded separador ref_rounded    { $$ = $1; AST_ANEXAR($$, $3); }
  | refs_rounded referencia_x rounded_opt
      { $$ = $1; if ($3) $2->arredondar = 1; AST_ANEXAR($$, $2); }
  ;

ref_rounded: referencia rounded_opt { $$ = $1; if ($2) $1->arredondar = 1; } ;

nome: nome_x | T_ID_A ;
nome_x: T_ID | T_ID_B | T_TIMES_ID | T_INIT_CAT ;
nome_par: T_ID | T_ID_A | T_ID_B | T_INT | T_INT_A | T_INT_B ;

%%

/* ================================================================== */
/* Adaptador: vetor de tokens -> tokens do Bison                        */
/* ================================================================== */

static const struct { const char *texto; int tipo; } palavras[] = {
  {"IDENTIFICATION", K_IDENTIFICATION}, {"ENVIRONMENT", K_ENVIRONMENT}, {"DATA", K_DATA},
  {"PROCEDURE", K_PROCEDURE}, {"DIVISION", K_DIVISION}, {"SECTION", K_SECTION},
  {"DISPLAY", K_DISPLAY}, {"ACCEPT", K_ACCEPT}, {"PERFORM", K_PERFORM}, {"STOP", K_STOP},
  {"RUN", K_RUN}, {"IF", K_IF}, {"ELSE", K_ELSE}, {"MOVE", K_MOVE},
  {"PROGRAM-ID", K_PROGRAM_ID}, {"AUTHOR", K_AUTHOR}, {"INSTALLATION", K_INSTALLATION},
  {"DATE-WRITTEN", K_DATE_WRITTEN}, {"DATE-COMPILED", K_DATE_COMPILED},
  {"SECURITY", K_SECURITY}, {"REMARKS", K_REMARKS}, {"CONFIGURATION", K_CONFIGURATION},
  {"SOURCE-COMPUTER", K_SOURCE_COMPUTER}, {"OBJECT-COMPUTER", K_OBJECT_COMPUTER},
  {"SPECIAL-NAMES", K_SPECIAL_NAMES}, {"DECIMAL-POINT", K_DECIMAL_POINT}, {"COMMA", K_COMMA},
  {"INPUT-OUTPUT", K_INPUT_OUTPUT}, {"FILE-CONTROL", K_FILE_CONTROL}, {"SELECT", K_SELECT},
  {"OPTIONAL", K_OPTIONAL}, {"ASSIGN", K_ASSIGN}, {"TO", K_TO},
  {"ORGANIZATION", K_ORGANIZATION}, {"ACCESS", K_ACCESS}, {"MODE", K_MODE},
  {"RECORD", K_RECORD}, {"KEY", K_KEY}, {"STATUS", K_STATUS}, {"LINE", K_LINE},
  {"SEQUENTIAL", K_SEQUENTIAL}, {"INDEXED", K_INDEXED}, {"RELATIVE", K_RELATIVE},
  {"RANDOM", K_RANDOM}, {"DYNAMIC", K_DYNAMIC}, {"FILE", K_FILE},
  {"WORKING-STORAGE", K_WORKING_STORAGE}, {"LOCAL-STORAGE", K_LOCAL_STORAGE},
  {"LINKAGE", K_LINKAGE}, {"FD", K_FD}, {"PIC", K_PIC}, {"PICTURE", K_PICTURE},
  {"VALUE", K_VALUE}, {"VALUES", K_VALUES}, {"IS", K_IS}, {"OF", K_OF}, {"IN", K_IN},
  {"OCCURS", K_OCCURS}, {"TIMES", K_TIMES}, {"BY", K_BY}, {"REDEFINES", K_REDEFINES},
  {"FILLER", K_FILLER}, {"USAGE", K_USAGE}, {"COMP", K_COMP}, {"COMP-3", K_COMP_3},
  {"BINARY", K_BINARY}, {"SIGN", K_SIGN}, {"LEADING", K_LEADING}, {"TRAILING", K_TRAILING},
  {"SEPARATE", K_SEPARATE}, {"CHARACTER", K_CHARACTER}, {"THRU", K_THRU},
  {"THROUGH", K_THROUGH}, {"END", K_END}, {"PROGRAM", K_PROGRAM}, {"USING", K_USING},
  {"FROM", K_FROM}, {"INTO", K_INTO}, {"GIVING", K_GIVING}, {"ROUNDED", K_ROUNDED},
  {"REMAINDER", K_REMAINDER}, {"CORRESPONDING", K_CORRESPONDING}, {"END-IF", K_END_IF},
  {"THEN", K_THEN}, {"AND", K_AND}, {"OR", K_OR}, {"NOT", K_NOT}, {"EQUAL", K_EQUAL},
  {"GREATER", K_GREATER}, {"LESS", K_LESS}, {"THAN", K_THAN}, {"ZERO", K_ZERO},
  {"ZEROS", K_ZEROS}, {"ZEROES", K_ZEROES}, {"SPACE", K_SPACE}, {"SPACES", K_SPACES},
  {"TRUE", K_TRUE}, {"FALSE", K_FALSE}, {"HIGH-VALUES", K_HIGH_VALUES},
  {"LOW-VALUES", K_LOW_VALUES}, {"FUNCTION", K_FUNCTION}, {"UNTIL", K_UNTIL},
  {"VARYING", K_VARYING}, {"END-PERFORM", K_END_PERFORM}, {"INPUT", K_INPUT},
  {"OUTPUT", K_OUTPUT}, {"I-O", K_I_O}, {"EXTEND", K_EXTEND}, {"END-READ", K_END_READ},
  {"END-WRITE", K_END_WRITE}, {"END-REWRITE", K_END_REWRITE}, {"AT", K_AT},
  {"INVALID", K_INVALID}, {"NEXT", K_NEXT}, {"END-START", K_END_START}, {"WHEN", K_WHEN},
  {"OTHER", K_OTHER}, {"END-EVALUATE", K_END_EVALUATE}, {"ALSO", K_ALSO},
  {"DELIMITED", K_DELIMITED}, {"SIZE", K_SIZE}, {"WITH", K_WITH}, {"POINTER", K_POINTER},
  {"END-STRING", K_END_STRING}, {"ON", K_ON}, {"OVERFLOW", K_OVERFLOW},
  {"TALLYING", K_TALLYING}, {"REPLACING", K_REPLACING}, {"CONVERTING", K_CONVERTING},
  {"FOR", K_FOR}, {"ALL", K_ALL}, {"FIRST", K_FIRST}, {"BEFORE", K_BEFORE},
  {"AFTER", K_AFTER}, {"INITIAL", K_INITIAL}, {"UPON", K_UPON}, {"NO", K_NO},
  {"ADVANCING", K_ADVANCING}, {"RETURNING", K_RETURNING}, {"ADD", K_ADD},
  {"SUBTRACT", K_SUBTRACT}, {"MULTIPLY", K_MULTIPLY}, {"DIVIDE", K_DIVIDE},
  {"COMPUTE", K_COMPUTE}, {"GO", K_GO}, {"CONTINUE", K_CONTINUE}, {"EXIT", K_EXIT},
  {"GOBACK", K_GOBACK}, {"OPEN", K_OPEN}, {"CLOSE", K_CLOSE}, {"READ", K_READ},
  {"WRITE", K_WRITE}, {"REWRITE", K_REWRITE}, {"START", K_START}, {"SET", K_SET},
  {"EVALUATE", K_EVALUATE}, {"STRING", K_STRING}, {"INSPECT", K_INSPECT},
  {"INITIALIZE", K_INITIALIZE}, {"UP", K_UP}, {"DOWN", K_DOWN}, {"ARE", K_ARE},
  {"CHARACTERS", K_CHARACTERS}, {"NUMERIC", K_NUMERIC}, {"ALPHABETIC", K_ALPHABETIC},
  {"POSITIVE", K_POSITIVE}, {"NEGATIVE", K_NEGATIVE}, {"ERROR", K_ERROR},
  {"END-ADD", K_END_ADD}, {"END-SUBTRACT", K_END_SUBTRACT}, {"END-MULTIPLY", K_END_MULTIPLY},
  {"END-DIVIDE", K_END_DIVIDE}, {"END-COMPUTE", K_END_COMPUTE}, {"TEST", K_TEST},
  {"PAGE", K_PAGE}, {"LINES", K_LINES}, {"CALL", K_CALL}, {"END-CALL", K_END_CALL},
  {"ALTER", K_ALTER}, {"PROCEED", K_PROCEED}, {"SEARCH", K_SEARCH},
  {"END-SEARCH", K_END_SEARCH}, {"EXCEPTION", K_EXCEPTION}, {"REFERENCE", K_REFERENCE},
  {"CONTENT", K_CONTENT}, {"SENTENCE", K_SENTENCE}, {"ALPHANUMERIC", K_ALPHANUMERIC},
  {"ALTERNATE", K_ALTERNATE}, {"DUPLICATES", K_DUPLICATES}, {"DEPENDING", K_DEPENDING},
  {"ASCENDING", K_ASCENDING}, {"DESCENDING", K_DESCENDING}, {"QUOTE", K_QUOTE},
  {"QUOTES", K_QUOTES}, {"HIGH-VALUE", K_HIGH_VALUE}, {"LOW-VALUE", K_LOW_VALUE},
  {"NULL", K_NULL}, {"NULLS", K_NULLS}, {"JUSTIFIED", K_JUSTIFIED}, {"JUST", K_JUST},
  {"BLANK", K_BLANK}, {"SYNC", K_SYNC}, {"SYNCHRONIZED", K_SYNCHRONIZED},
  {"EXTERNAL", K_EXTERNAL}, {"GLOBAL", K_GLOBAL}, {"RENAMES", K_RENAMES}, {"SD", K_SD},
  {"REPOSITORY", K_REPOSITORY}, {"I-O-CONTROL", K_I_O_CONTROL}, {"COMP-1", K_COMP_1},
  {"COMP-2", K_COMP_2}, {"COMP-4", K_COMP_4}, {"COMP-5", K_COMP_5},
  {"COMPUTATIONAL", K_COMPUTATIONAL}, {"COMPUTATIONAL-1", K_COMPUTATIONAL_1},
  {"COMPUTATIONAL-2", K_COMPUTATIONAL_2}, {"COMPUTATIONAL-3", K_COMPUTATIONAL_3},
  {"COMPUTATIONAL-4", K_COMPUTATIONAL_4}, {"COMPUTATIONAL-5", K_COMPUTATIONAL_5},
  {"PACKED-DECIMAL", K_PACKED_DECIMAL}, {"INDEX", K_INDEX}, {"LOCK", K_LOCK},
  {"COMMON", K_COMMON}, {"SCREEN", K_SCREEN}, {"REPORT", K_REPORT}, {"UNSTRING", K_UNSTRING},
  {"END-UNSTRING", K_END_UNSTRING}, {"DELIMITER", K_DELIMITER}, {"COUNT", K_COUNT},
  {"COLUMN", K_COLUMN}, {"COL", K_COL},
};

static int palavra(const char *texto) {
  for (size_t i = 0; i < sizeof palavras / sizeof *palavras; i++) {
    if (!strcasecmp(texto, palavras[i].texto)) return palavras[i].tipo;
  }
  return 0;
}

/* Usada pelo lexer: palavra reservada ou identificador. As 14 primeiras da
   tabela tem regra propria no lexer (DISPLAY, MOVE...). */
int palavra_sintatica(const char *texto) {
  for (size_t i = NUM_PALAVRAS_DO_LEXER; i < sizeof palavras / sizeof *palavras; i++) {
    if (!strcasecmp(texto, palavras[i].texto)) return RESERVADA;
  }
  return IDENTIFICADOR;
}

/* Le os tokens a partir do indice i e devolve o tipo do Bison. */

static int eh_verbo(int tipo) {
  switch (tipo) {
    case K_DISPLAY: case K_ACCEPT: case K_MOVE: case K_IF: case K_STOP: case K_PERFORM:
    case K_GO: case K_ADD: case K_SUBTRACT: case K_MULTIPLY: case K_DIVIDE: case K_COMPUTE:
    case K_OPEN: case K_CLOSE: case K_READ: case K_WRITE: case K_REWRITE: case K_START:
    case K_SET: case K_EVALUATE: case K_STRING: case K_INSPECT: case K_INITIALIZE:
    case K_CONTINUE: case K_EXIT: case K_GOBACK: case K_CALL: case K_ALTER: case K_SEARCH:
    case K_UNSTRING: case K_NEXT_SENTENCE:
      return 1;
    default:
      return 0;
  }
}

static int eh_classe(const TokenCobol *t) {
  return igual(t, "NUMERIC") || igual(t, "ALPHABETIC") || igual(t, "ALPHABETIC-UPPER") ||
         igual(t, "ALPHABETIC-LOWER") || igual(t, "POSITIVE") || igual(t, "NEGATIVE");
}

static int cabecalho_divisao(const TokenCobol *t) {
  return (igual(t, "IDENTIFICATION") || igual(t, "ID") || igual(t, "ENVIRONMENT") ||
          igual(t, "DATA") || igual(t, "PROCEDURE")) && igual(t + 1, "DIVISION");
}

static int paragrafo_identificacao(const TokenCobol *t) {
  return igual(t, "AUTHOR") || igual(t, "INSTALLATION") || igual(t, "DATE-WRITTEN") ||
         igual(t, "DATE-COMPILED") || igual(t, "SECURITY") || igual(t, "REMARKS");
}

static int paragrafo_ambiente(const TokenCobol *t) {
  return igual(t, "SOURCE-COMPUTER") || igual(t, "OBJECT-COMPUTER") ||
         igual(t, "SPECIAL-NAMES") || igual(t, "REPOSITORY") || igual(t, "FILE-CONTROL") ||
         igual(t, "I-O-CONTROL");
}

static int nome_paragrafo(const TokenCobol *t) {
  return t->tipo == IDENTIFICADOR || inteiro(t);
}

/* Nome de paragrafo ou secao: seguido de ponto ou de SECTION. */
static int rotulo(const TokenCobol *t) {
  return nome_paragrafo(t) && (igual(t + 1, ".") || igual(t + 1, "SECTION"));
}

/* Indice do ")" que fecha o "(" em i (ou do fim do arquivo). */
static int fecha_parenteses(Parser *p, int i) {
  int nivel_par = 0;
  for (; T(i)->tipo; i++) {
    if (T(i)->tipo == ABRE_PARENTESES) nivel_par++;
    else if (T(i)->tipo == FECHA_PARENTESES && --nivel_par == 0) return i;
  }
  return i;
}

/* Regioes de texto livre: ultimo token da regiao que comeca em i, ou i - 1
   se ela estiver vazia. */
static int fim_comentario(Parser *p, int i) {
  while (T(i)->tipo && !paragrafo_identificacao(T(i)) && !cabecalho_divisao(T(i))) i++;
  return i - 1;
}

static int fim_paragrafo_livre(Parser *p, int i) {
  const TokenCobol *t = T(i);
  if (!t->tipo || cabecalho_divisao(t) || igual(t + 1, "SECTION") || paragrafo_ambiente(t))
    return i - 1;
  while (T(i)->tipo && !igual(T(i), ".")) {
    if (igual(T(i), "DECIMAL-POINT") && igual(T(i + 1), "IS") && igual(T(i + 2), "COMMA"))
      p->virgula_decimal = 1;
    i++;
  }
  return i - 1;
}

static int fim_descritor(Parser *p, int i) {
  while (T(i)->tipo && !igual(T(i), ".")) i++;
  return i - 1;
}

static int classificar_palavra(Parser *p, int i) {
  const TokenCobol *t = T(i), *seguinte = T(i + 1), *ant = i > 0 ? T(i - 1) : NULL;
  int tipo = palavra(t->texto);
  switch (tipo) {
    case K_IDENTIFICATION: case K_ENVIRONMENT: case K_DATA: case K_PROCEDURE:
      if (igual(seguinte, "DIVISION"))
        return tipo == K_IDENTIFICATION ? K_IDENTIFICATION_DIV
               : tipo == K_ENVIRONMENT ? K_ENVIRONMENT_DIV
               : tipo == K_DATA ? K_DATA_DIV : K_PROCEDURE_DIV;
      return tipo;
    case K_FILE: case K_WORKING_STORAGE: case K_LOCAL_STORAGE: case K_LINKAGE: case K_SCREEN:
    case K_REPORT:
      if (igual(seguinte, "SECTION"))
        return tipo == K_FILE ? K_FILE_SEC : tipo == K_WORKING_STORAGE ? K_WORKING_STORAGE_SEC
               : tipo == K_LOCAL_STORAGE ? K_LOCAL_STORAGE_SEC
               : tipo == K_LINKAGE ? K_LINKAGE_SEC : tipo == K_SCREEN ? K_SCREEN_SEC
               : K_REPORT_SEC;
      return tipo;
    case K_NEXT:
      return igual(seguinte, "SENTENCE") ? K_NEXT_SENTENCE : tipo;
    case K_END:
      return igual(seguinte, "PROGRAM") ? K_END_PROGRAM : tipo;
    case K_ALL:
      return seguinte->tipo == IDENTIFICADOR ? K_ALL_ID : tipo;
    case K_ON:
      return igual(seguinte, "SIZE") ? K_ON_SIZE : tipo;
    case K_OR:
      return igual(seguinte, "EQUAL") ? K_OR_EQUAL : tipo;
    case K_TRUE: case K_FALSE:
      if (ant && (igual(ant, "EVALUATE") || igual(ant, "WHEN") || igual(ant, "ALSO")))
        return tipo == K_TRUE ? K_OBJ_TRUE : K_OBJ_FALSE;
      return tipo;
    case K_NOT:
      if (eh_comparador(seguinte)) return K_NOT_CMP;
      if (igual(seguinte, "IS") || eh_classe(seguinte) || igual(seguinte, "ZERO"))
        return K_NOT_CLASSE;
      if (igual(seguinte, "ON")) return K_NOT_ON;
      if (igual(seguinte, "SIZE")) return K_NOT_SIZE;
      if (igual(seguinte, "OVERFLOW")) return K_NOT_OVERFLOW;
      if (igual(seguinte, "EXCEPTION")) return K_NOT_EXCEPTION;
      if (igual(seguinte, "AT") || igual(seguinte, "END") || igual(seguinte, "INVALID"))
        return K_NOT_AT;
      return tipo;
    default:
      return tipo;
  }
}

static int classificar_identificador(Parser *p, int i) {
  const TokenCobol *t = T(i), *seguinte = T(i + 1), *ant = i > 0 ? T(i - 1) : NULL;
  const TokenCobol *ant2 = i > 1 ? T(i - 2) : NULL;
  if (ant && igual(ant, "FUNCTION")) return T_NOME_FUNCAO;
  if (p->ultimo_verbo == K_ALTER && igual(seguinte, "TO")) return T_ALTER_ORIGEM;
  if (p->ultimo_verbo == K_INSPECT && igual(seguinte, "FOR") && ant && !igual(ant, "INSPECT"))
    return T_CONTADOR;
  if (igual(t, "LENGTH") && igual(seguinte, "OF")) return T_LENGTH_OF;
  if (igual(t, "ID")) {
    if (igual(seguinte, "DIVISION")) return K_ID_DIV;
    if (i == 0) return K_ID_INICIO;
  }
  if (ant) {
    if (igual(t, "ANY") && (igual(ant, "WHEN") || (igual(ant, "ALSO") && p->ultimo_when == K_WHEN)))
      return T_ANY;
    if (igual(t, "PARAGRAPH") && igual(ant, "EXIT")) return T_PARAGRAPH;
    if (igual(t, "DISK") && seguinte->tipo == STRING &&
        (igual(ant, "ASSIGN") || (igual(ant, "TO") && ant2 && igual(ant2, "ASSIGN"))))
      return T_DISK;
    if (igual(t, "NUMBER") && (igual(ant, "LINE") || igual(ant, "COLUMN") || igual(ant, "COL")))
      return T_NUMBER;
    if (igual(ant, "SYNC") || igual(ant, "SYNCHRONIZED")) {
      if (igual(t, "LEFT")) return T_LEFT;
      if (igual(t, "RIGHT")) return T_RIGHT;
    }
    if (igual(t, "RIGHT") && (igual(ant, "JUSTIFIED") || igual(ant, "JUST"))) return T_RIGHT;
    if ((igual(t, "YYYYMMDD") || igual(t, "YYYYDDD")) && p->ultimo_verbo == K_ACCEPT &&
        ant->tipo == IDENTIFICADOR && ant2 && igual(ant2, "FROM"))
      return T_YMD;
    if ((igual(t, "ALPHABETIC-UPPER") || igual(t, "ALPHABETIC-LOWER")) &&
        (igual(ant, "IS") || igual(ant, "NOT") || igual(ant, "WHEN") || igual(ant, "ALSO") ||
         ant->tipo == IDENTIFICADOR || ant->tipo == NUMERICO || ant->tipo == STRING ||
         ant->tipo == FECHA_PARENTESES))
      return T_CLASSE_ID;
  }
  if (rotulo(t)) return t->coluna <= 11 ? T_ID_A : T_ID_B;
  if (igual(seguinte, "TIMES")) return T_TIMES_ID;
  if (p->ultimo_verbo == K_INITIALIZE &&
      (igual(t, "ALPHANUMERIC-EDITED") || igual(t, "NUMERIC-EDITED") || igual(t, "NATIONAL")))
    return T_INIT_CAT;
  return T_ID;
}

static int classificar(Parser *p, int i, Faixa *f) {
  const TokenCobol *t = T(i), *ant = i > 0 ? T(i - 1) : NULL;
  f->ini = f->fim = i;
  /* INITIALIZE ... REPLACING: a primeira categoria e qualquer token. */
  if (t->tipo && ant && igual(ant, "REPLACING") && p->ultimo_verbo == K_INITIALIZE)
    return T_CATEGORIA;
  switch (t->tipo) {
    case 0: return YYEOF;
    case PONTO: return '.';
    case VIRGULA: return ',';
    case PONTO_VIRGULA: return ';';
    case FECHA_PARENTESES: return ')';
    case DOIS_PONTOS: return ':';
    case IGUAL: return '=';
    case MENOR_QUE: return '<';
    case MAIOR_QUE: return '>';
    case MAIS: return '+';
    case MENOS: return '-';
    case MULTIPLICACAO: return '*';
    case DIVISAO: return '/';
    case POTENCIA: return POT;
    case STRING: return T_STR;
    case FIGURA: return T_FIG;
    case ABRE_PARENTESES: {
      /* "(" que pode abrir uma condicao: o que segue o ")" nao continua uma
         expressao nem uma relacao, como em (A = 1) AND B; em (A + B) > C o
         "(" e de expressao. */
      const TokenCobol *depois = T(fecha_parenteses(p, i) + 1);
      if (!depois[-1].tipo) return AP_COND;
      int continua = eh_comparador(depois) || igual(depois, "IS") ||
                     (igual(depois, "NOT") && eh_comparador(depois + 1)) ||
                     depois->tipo == MAIS || depois->tipo == MENOS ||
                     depois->tipo == MULTIPLICACAO || depois->tipo == DIVISAO ||
                     depois->tipo == POTENCIA;
      return continua ? AP_EXPR : AP_COND;
    }
    case NUMERICO: {
      if (p->virgula_decimal && T(i + 1)->tipo == VIRGULA && T(i + 2)->tipo == NUMERICO &&
          colados(t, T(i + 1)) && colados(T(i + 1), T(i + 2))) {
        f->fim = i + 2;
        return T_NUM;
      }
      if (inteiro(t) && rotulo(t)) return t->coluna <= 11 ? T_INT_A : T_INT_B;
      if (inteiro(t) && p->ultimo_verbo == K_ALTER && igual(T(i + 1), "TO")) return T_ALTER_ORIGEM;
      if (igual(T(i + 1), "TIMES")) return T_TIMES_NUM;
      if (nivel(t) == 66 && ant && igual(ant, ".")) return T_NIVEL66;
      return inteiro(t) ? T_INT : T_NUM;
    }
    case IDENTIFICADOR:
      return classificar_identificador(p, i);
    default:
      /* Palavras reservadas e as que o lexer separa (DISPLAY, MOVE...). */
      if (ant && igual(ant, "FUNCTION") && t->tipo == RESERVADA) return T_NOME_FUNCAO;
      return classificar_palavra(p, i);
  }
}

static int yylex(YYSTYPE *valor, YYLTYPE *local, Parser *p) {
  int i = p->prox;
  const TokenCobol *ant = i > 0 ? T(i - 1) : NULL, *ant2 = i > 1 ? T(i - 2) : NULL;
  int fim = i - 1;

  /* Texto livre: entrada de comentario, paragrafo da ENVIRONMENT, FD. */
  if (ant && ant2 && igual(ant, ".") && paragrafo_identificacao(ant2) && ant2->tipo == RESERVADA)
    fim = fim_comentario(p, i);
  else if (ant && ant2 && igual(ant, ".") && ant2->tipo == RESERVADA &&
           paragrafo_ambiente(ant2) && !igual(ant2, "FILE-CONTROL"))
    fim = fim_paragrafo_livre(p, i);
  else if (ant2 && (igual(ant2, "FD") || igual(ant2, "SD")) && ant2->tipo == RESERVADA)
    fim = fim_descritor(p, i);
  if (fim >= i) {
    local->ini = i;
    local->fim = fim;
    valor->idx = i;
    p->prox = fim + 1;
    return T_TEXTO;
  }

  int tipo = classificar(p, i, local);
  /* Uma categoria de INITIALIZE nao e verbo, mesmo que seja DISPLAY. */
  if (tipo != T_CATEGORIA && eh_verbo(tipo)) p->ultimo_verbo = tipo == K_NEXT_SENTENCE ? 0 : tipo;
  if (tipo == K_WHEN || tipo == K_EVALUATE) p->ultimo_when = tipo;
  valor->idx = i;
  p->prox = local->fim + 1;
  return tipo;
}

/* ------------------------------------------------------------------ */
/* Mensagens de erro                                                   */
/* ------------------------------------------------------------------ */

/* O Bison sabe quais tokens eram aceitos no ponto do erro; a mensagem
   segue o que o compilador sempre disse nesse ponto: a palavra que falta,
   ou a categoria (identificador, literal, instrucao...). */
static const struct { int tipo; const char *texto; } obrigatorias[] = {
  {K_COMMON, "COMMON"}, {K_BEFORE, "BEFORE"},
{K_OVERFLOW, "OVERFLOW"}, {K_INVALID, "INVALID"},
  {K_WHEN, "WHEN"}, {K_BY, "BY"}, {K_TO, "TO"}, {K_FROM, "FROM"}, {K_INTO, "INTO"},
  {K_KEY, "KEY"}, {K_END, "END"}, {K_UNTIL, "UNTIL"}, {K_TIMES, "TIMES"}, {K_TEST, "TEST"},
  {K_STATUS, "STATUS"}, {K_SIZE, "SIZE"}, {K_SEQUENTIAL, "SEQUENTIAL"},
  {K_SENTENCE, "SENTENCE"}, {K_SECTION, "SECTION"}, {K_RUN, "RUN"},
  {K_REPLACING, "REPLACING"}, {K_RENAMES, "RENAMES"}, {K_PROGRAM_ID, "PROGRAM-ID"},
  {K_PROGRAM, "PROGRAM"}, {K_NO, "NO"}, {K_LOCK, "LOCK"}, {K_FOR, "FOR"},
  {K_ERROR, "ERROR"}, {K_DUPLICATES, "DUPLICATES"}, {K_ASSIGN, "ASSIGN"},
  {K_ADVANCING, "ADVANCING"}, {K_DIVISION, "DIVISION"}, {K_POINTER, "POINTER"},
};

/* Uma subcondicao entre parenteses que nao termina em ")" foi, no
   compilador, lida de novo como expressao aritmetica: "(" expressao ")".
   As funcoes abaixo percorrem essa expressao como ele fazia e acusam o
   erro no mesmo ponto. Devolvem o indice seguinte ao trecho lido. */
static int pular_expressao(Parser *p, int i);

static int pular_referencia(Parser *p, int i) {
  if (T(i)->tipo == IDENTIFICADOR && igual(T(i), "LENGTH") && igual(T(i + 1), "OF"))
    return pular_referencia(p, i + 2);
  if (T(i)->tipo != IDENTIFICADOR) erro_em(p, i, "identificador");
  for (i++;;) {
    if (igual(T(i), "OF") || igual(T(i), "IN")) {
      if (T(i + 1)->tipo != IDENTIFICADOR) erro_em(p, i + 1, "identificador");
      i += 2;
    } else if (igual(T(i), "(")) {
      i = pular_expressao(p, i + 1);
      if (igual(T(i), ":")) {
        if (!igual(T(i + 1), ")")) i = pular_expressao(p, i + 1);
        else i++;
      } else {
        while (!igual(T(i), ")")) {
          if (igual(T(i), ",")) i++;
          i = pular_expressao(p, i);
        }
      }
      if (!igual(T(i), ")")) erro_em(p, i, ")");
      i++;
    } else {
      return i;
    }
  }
}

static int eh_constante(const TokenCobol *t) {
  return t->tipo == NUMERICO || t->tipo == STRING || igual(t, "ZERO") || igual(t, "ZEROS") ||
         igual(t, "ZEROES") || igual(t, "SPACE") || igual(t, "SPACES") || igual(t, "TRUE") ||
         igual(t, "FALSE") || igual(t, "HIGH-VALUES") || igual(t, "LOW-VALUES") ||
         igual(t, "HIGH-VALUE") || igual(t, "LOW-VALUE") || igual(t, "QUOTE") ||
         igual(t, "QUOTES") || igual(t, "NULL") || igual(t, "NULLS");
}

static int pular_operando(Parser *p, int i) {
  if (eh_constante(T(i)) || (igual(T(i), "ALL") && T(i + 1)->tipo != IDENTIFICADOR)) {
    if (igual(T(i), "ALL")) i++;
    if (!eh_constante(T(i))) erro_em(p, i, "literal");
    if (p->virgula_decimal && T(i)->tipo == NUMERICO && igual(T(i + 1), ",") &&
        T(i + 2)->tipo == NUMERICO && colados(T(i), T(i + 1)) && colados(T(i + 1), T(i + 2)))
      return i + 3;
    return i + 1;
  }
  if (igual(T(i), "ALL")) return pular_referencia(p, i + 1);
  if (!igual(T(i), "FUNCTION")) return pular_referencia(p, i);
  i++;
  if (T(i)->tipo != IDENTIFICADOR && T(i)->tipo != RESERVADA) erro_em(p, i, "nome de funcao");
  int primeiro_grupo = 1;
  for (i++; igual(T(i), "(");) {
    i++;
    if (igual(T(i), ")")) {
      i++;
      primeiro_grupo = 0;
      continue;
    }
    i = igual(T(i), "LEADING") || igual(T(i), "TRAILING") ? i + 1 : pular_expressao(p, i);
    if (igual(T(i), ":")) {
      if (!igual(T(i + 1), ")")) i = pular_expressao(p, i + 1);
      else i++;
    } else if (primeiro_grupo) {
      while (!igual(T(i), ")")) {
        if (igual(T(i), ",")) i++;
        i = igual(T(i), "LEADING") || igual(T(i), "TRAILING") ? i + 1 : pular_expressao(p, i);
      }
    } else {
      erro_em(p, i, ":");
    }
    if (!igual(T(i), ")")) erro_em(p, i, ")");
    i++;
    primeiro_grupo = 0;
  }
  return i;
}

static int precedencia(const TokenCobol *t) {
  switch (t->tipo) {
    case MAIS: case MENOS: return 1;
    case MULTIPLICACAO: case DIVISAO: return 2;
    case POTENCIA: return 3;
    default: return 0;
  }
}

static int pular_expressao_min(Parser *p, int i, int minima) {
  if (igual(T(i), "+") || igual(T(i), "-")) i++;
  if (igual(T(i), "(")) {
    i = pular_expressao(p, i + 1);
    if (!igual(T(i), ")")) erro_em(p, i, ")");
    i++;
  } else {
    i = pular_operando(p, i);
  }
  int prec;
  while ((prec = precedencia(T(i))) >= minima && prec)
    i = pular_expressao_min(p, i + 1, prec + (prec != 3));
  return i;
}

static int pular_expressao(Parser *p, int i) {
  return pular_expressao_min(p, i, 1);
}

static const char *mensagem_de_erro(Parser *p, const yypcontext_t *ctx, int i) {
  int esperados[YYNTOKENS];
  yysymbol_kind_t lista[YYNTOKENS];
  int n = yypcontext_expected_tokens(ctx, lista, YYNTOKENS);
  memset(esperados, 0, sizeof esperados);
  for (int k = 0; k < n; k++) esperados[lista[k]] = 1;
#define E(s) esperados[YYSYMBOL_##s]
  const TokenCobol *ant = i > 0 ? T(i - 1) : NULL, *ant2 = i > 1 ? T(i - 2) : NULL;
  int verbos = E(K_MOVE); /* DISPLAY nao serve: tambem e formato de USAGE */

  if (p->decl.ativa && esperados[YYTRANSLATE('.')]) return falta_na_declaracao(p, i);
  if (p->n_ab > 0 && esperados[YYTRANSLATE(')')] && E(K_OR)) {
    /* "(" condicao seguido de algo que nao e ")": lido de novo como
       "(" expressao ")" (veja pular_expressao). */
    int fim = pular_expressao(p, p->ab_inicio[p->n_ab] + 1);
    if (!igual(T(fim), ")")) return erro_em(p, fim, ")"), ")";
  }
  if (n == 1 && E(YYEOF)) return "fim do arquivo";
  if (E(T_FIG)) return "figura PIC (por exemplo, 9(5), A ou X)";
  if (esperados[YYTRANSLATE('.')]) return verbos && E(YYEOF) ? "instrucao" : ".";
  if (verbos) return E(K_END_PERFORM) ? "END-PERFORM" : "instrucao";
  if (E(K_IDENTIFICATION)) return "IDENTIFICATION";
  if (E(T_NIVEL66))
    return !T(i)->tipo && (E(K_PROCEDURE) || E(K_PROCEDURE_DIV)) ? "PROCEDURE"
                                                                : "nivel 01 a 49, 66, 77 ou 88";
  if (E(T_TIMES_NUM) && E(T_INT) && !E(T_ID) && !E(T_STR)) return "quantidade inteira para OCCURS";
  if (E(K_PROCEDURE) || E(K_PROCEDURE_DIV)) return "PROCEDURE";
  if (E(K_INPUT) && E(K_OUTPUT)) return "modo de abertura";
  if (E(K_INDEXED) && E(K_LINE) && !E(K_ORGANIZATION)) return "organizacao do arquivo";
  if (E(K_RANDOM)) return "modo de acesso";
  if (E(K_COMP) && !E(K_USAGE)) return "formato de armazenamento";
  if (E(K_ZERO) && esperados[YYTRANSLATE('=')] && !E(T_ID)) return "comparacao ou teste de classe";
  if (esperados[YYTRANSLATE('=')] && !E(K_NUMERIC) && !E(T_ID)) return "comparador";
  if (E(T_NOME_FUNCAO)) return "nome de funcao";
  if (!E(T_STR)) {
    if (E(K_EQUAL) && !E(K_NUMERIC)) return "EQUAL";
    if (E(K_ZEROES)) return "ZEROES";
  }
  if (!E(T_ID)) {
    if (E(K_VALUE)) return "VALUE";
    if (E(K_FIRST)) return "FIRST";
    if (E(K_TRAILING)) return "TRAILING";
    if (E(K_LEADING)) return "LEADING";
  }
  for (size_t k = 0; k < sizeof obrigatorias / sizeof *obrigatorias; k++) {
    int tipo = obrigatorias[k].tipo;
    if (!esperados[YYTRANSLATE(tipo)]) continue;
    if (tipo == K_TO && ant && (igual(ant, "ASSIGN") || igual(ant, "GO") || igual(ant, "EQUAL")))
      continue;
    if (tipo == K_BY && ant && (igual(ant, "DELIMITED") || igual(ant, "USING"))) continue;
    if (tipo == K_KEY && ant && igual(ant, "INVALID")) continue;
    return obrigatorias[k].texto;
  }
  if (esperados[YYTRANSLATE(')')] && !E(T_ID)) return ")";
  if (E(T_ID)) {
    if (E(T_STR) && ant &&
        (igual(ant, "DISPLAY") || igual(ant, "ADD") || igual(ant, "SUBTRACT") ||
         igual(ant, "MULTIPLY") || igual(ant, "STRING") ||
         (igual(ant, "CORRESPONDING") && ant2 &&
          (igual(ant2, "ADD") || igual(ant2, "SUBTRACT") || igual(ant2, "MULTIPLY")))))
      return "identificador ou literal";
    if (E(T_INT) && !E(T_STR)) return "nome de paragrafo ou secao";
    return "identificador";
  }
  if (E(T_STR)) return "literal";
  if (esperados[YYTRANSLATE(':')]) return ":";
  return "instrucao";
#undef E
}

static int yyreport_syntax_error(const yypcontext_t *ctx, Parser *p) {
  int i = yypcontext_location(ctx)->ini;
  erro_em(p, i, mensagem_de_erro(p, ctx, i));
  return 0;
}

static void yyerror(YYLTYPE *local, Parser *p, const char *mensagem) {
  (void)local;
  fprintf(stderr, "%s: %s\n", p->arquivo, mensagem);
}

int analisar_sintaxe(const TokenCobol *tokens, const char *arquivo, Programa **programa) {
  Parser *p = calloc(1, sizeof *p);
  int resultado = 1;
  *programa = NULL;
  if (!p) return 1;
  p->tokens = tokens;
  p->arquivo = arquivo;
  if (!setjmp(p->erro) && yyparse(p) == 0) {
    Resumo *r = &p->resumo;
    fputs(r->texto ? r->texto : "", stdout);
    printf("\nResumo: %d arquivo(s), %d item(ns) de dados, %d paragrafo(s), "
           "%d sentenca(s), %d instrucao(oes), %d aviso(s).\n",
           r->arquivos, r->itens, r->paragrafos, r->sentencas, r->instrucoes, p->avisos);
    puts("Analise sintatica concluida sem erros.");
    *programa = p->programa;
    resultado = 0;
  }
  free(p->resumo.texto);
  free(p->registros);
  free(p);
  return resultado;
}

