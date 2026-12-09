#ifndef AST_H
#define AST_H

/*
 * AST do compilador COBOL - CONTRATO ENTRE PARSER E ANALISE SEMANTICA
 *
 * O parser deve montar um Programa* usando estas estruturas (ou as funcoes
 * ast_novo_* de ast.c) e entregar a analisar_semantica() (semantico.h).
 *
 * Convencoes:
 *  - Todos os nomes sao copiados do yytext (ate 30 caracteres). A comparacao
 *    na semantica e case-insensitive, como no lexer.
 *  - Listas sao encadeadas por "proximo", na ORDEM DO FONTE.
 *  - Literais guardam o lexema exatamente como no yytext (strings COM aspas).
 *  - Posicao vem de linha_do_token / coluna_do_token do lexer.
 */

#define TAM_NOME 31 /* 30 caracteres + '\0' */

typedef struct {
  int linha;
  int coluna;
} Posicao;

/* ------------------------------------------------------------------ */
/* ENVIRONMENT DIVISION                                                */
/* ------------------------------------------------------------------ */

/* SELECT nome ASSIGN TO destino.  (FILE-CONTROL) */
typedef struct Selecao {
  char nome[TAM_NOME];
  char *destino; /* texto do destino fisico; NULL se ausente */
  Posicao pos;
  struct Selecao *proximo;
} Selecao;

/* ------------------------------------------------------------------ */
/* DATA DIVISION                                                       */
/* ------------------------------------------------------------------ */

/* FD nome. */
typedef struct DescritorArquivo {
  char nome[TAM_NOME];
  Posicao pos;
  struct DescritorArquivo *proximo;
} DescritorArquivo;

typedef enum { VALOR_NENHUM, VALOR_NUMERICO, VALOR_STRING } TipoValor;

/*
 * Um item de dados (nivel 01-49, 77 ou 88).
 * A lista e PLANA: a hierarquia (grupos/subcampos) e reconstruida pela
 * semantica a partir dos numeros de nivel, como o proprio COBOL define.
 *
 *  pic   : texto da PICTURE SEM espacos, concatenando os lexemas
 *          (ex.: "9(5)V99", "X(10)", "A(3)"). NULL se nao houver PIC.
 *  valor : lexema do VALUE (strings com aspas). Em nivel 88 e o valor da
 *          condicao.
 *  nome  : vazio ou "FILLER" para itens sem nome.
 */
typedef struct ItemDados {
  int nivel;
  char nome[TAM_NOME];
  char *pic;
  TipoValor tipo_valor;
  char *valor;
  Posicao pos;
  struct ItemDados *proximo;
} ItemDados;

/* ------------------------------------------------------------------ */
/* PROCEDURE DIVISION                                                  */
/* ------------------------------------------------------------------ */

typedef enum { OP_IDENT, OP_NUM_LIT, OP_STR_LIT } TipoOperando;

/* Qualificador de "A OF B OF C": A tem qualificadores B -> C (nessa ordem) */
typedef struct Qualificador {
  char nome[TAM_NOME];
  struct Qualificador *proximo;
} Qualificador;

typedef struct Operando {
  TipoOperando tipo;
  char *texto; /* nome do identificador ou lexema do literal */
  Qualificador *qualificadores; /* so para OP_IDENT; NULL se nao qualificado */
  Posicao pos;
  struct Operando *proximo; /* usado em listas (DISPLAY a b c / MOVE a TO x y) */
} Operando;

/* Condicao do IF:  esq op dir   (op = '=', '<' ou '>')
 * ou apenas um nome de condicao (nivel 88): op = 0, dir = NULL. */
typedef struct {
  Operando *esq;
  char op;
  Operando *dir;
} Condicao;

typedef enum {
  CMD_MOVE,     /* MOVE origem TO destino [destino ...] */
  CMD_DISPLAY,  /* DISPLAY operandos...                 */
  CMD_ACCEPT,   /* ACCEPT destino                       */
  CMD_PERFORM,  /* PERFORM alvo [THRU alvo_ate]         */
  CMD_GOTO,     /* GO TO alvo                           */
  CMD_IF,       /* IF cond entao [ELSE senao]           */
  CMD_STOP_RUN, /* STOP RUN                             */
  CMD_OPEN,     /* OPEN arquivo                         */
  CMD_READ,     /* READ arquivo                         */
  CMD_WRITE,    /* WRITE arquivo (nome do ARQUIVO, ver LEIA-ME) */
  CMD_CLOSE,    /* CLOSE arquivo                        */
  /* Aritmetica: operandos = valores lidos; destino = itens que recebem o
     resultado. Em ADD A TO B, B esta nos dois papeis e aparece so em
     destino. Em COMPUTE, operandos sao os da expressao (sem FUNCTION). */
  CMD_ADD,      /* ADD a b TO c / ADD a TO b GIVING c   */
  CMD_SUBTRACT, /* SUBTRACT a FROM b [GIVING c]         */
  CMD_MULTIPLY, /* MULTIPLY a BY b [GIVING c]           */
  CMD_DIVIDE,   /* DIVIDE a INTO|BY b [GIVING c] [REMAINDER r] */
  CMD_COMPUTE   /* COMPUTE destino = expressao          */
} TipoComando;

typedef struct Comando {
  TipoComando tipo;
  Posicao pos;

  Operando *origem;    /* MOVE: fonte (um unico operando)        */
  Operando *destino;   /* MOVE: destinos (lista); ACCEPT: alvo;
                          aritmetica: itens que recebem o resultado */
  Operando *operandos; /* DISPLAY: lista de operandos;
                          aritmetica: valores lidos               */
  int com_giving;      /* aritmetica: destino veio de GIVING ou
                          REMAINDER (aceita item numerico editado) */

  char alvo[TAM_NOME];     /* PERFORM / GO TO: paragrafo ou secao */
  char alvo_ate[TAM_NOME]; /* PERFORM ... THRU: vazio se ausente  */

  Condicao cond;               /* IF */
  struct Comando *entao;       /* IF: lista de comandos do THEN */
  struct Comando *senao;       /* IF: lista de comandos do ELSE (ou NULL) */

  char arquivo[TAM_NOME]; /* OPEN/READ/WRITE/CLOSE */

  struct Comando *proximo;
} Comando;

/* Paragrafo ou secao. nome vazio = paragrafo inicial sem nome. */
typedef struct Paragrafo {
  char nome[TAM_NOME];
  int eh_secao;
  Posicao pos;
  Comando *comandos;
  struct Paragrafo *proximo;
} Paragrafo;

/* ------------------------------------------------------------------ */
/* PROGRAMA                                                            */
/* ------------------------------------------------------------------ */

typedef struct {
  char nome[TAM_NOME]; /* PROGRAM-ID */
  Posicao pos_id;
  Selecao *selects;             /* FILE-CONTROL            */
  DescritorArquivo *fds;        /* FD da DATA DIVISION     */
  ItemDados *itens;             /* itens de dados (plano)  */
  Paragrafo *paragrafos;        /* PROCEDURE DIVISION      */
} Programa;

/* ------------------------------------------------------------------ */
/* Construtores (ast.c) - uteis para o parser e para testes            */
/* ------------------------------------------------------------------ */

char *ast_dup(const char *texto);
void ast_copiar_nome(char destino[TAM_NOME], const char *origem);

Programa *ast_novo_programa(const char *nome, Posicao pos);
Selecao *ast_novo_select(const char *nome, const char *destino, Posicao pos);
DescritorArquivo *ast_novo_fd(const char *nome, Posicao pos);
ItemDados *ast_novo_item(int nivel, const char *nome, const char *pic,
                         TipoValor tipo_valor, const char *valor, Posicao pos);
Operando *ast_novo_operando(TipoOperando tipo, const char *texto, Posicao pos);
Qualificador *ast_novo_qualificador(const char *nome);
Comando *ast_novo_comando(TipoComando tipo, Posicao pos);
Paragrafo *ast_novo_paragrafo(const char *nome, int eh_secao, Posicao pos);

/* Anexa "no" ao fim da lista "cabeca" (qualquer lista encadeada por proximo) */
#define AST_ANEXAR(cabeca, no)                                                \
  do {                                                                        \
    __typeof__(cabeca) *ast_p_ = &(cabeca);                                   \
    while (*ast_p_) ast_p_ = &(*ast_p_)->proximo;                             \
    *ast_p_ = (no);                                                           \
  } while (0)

#endif
