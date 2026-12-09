#ifndef AST_H
#define AST_H

#include <stddef.h>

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

/* Nos usados pela geracao de codigo (definidos mais abaixo). */
struct Expr;
struct Cond;
struct Comando;

/* ------------------------------------------------------------------ */
/* ENVIRONMENT DIVISION                                                */
/* ------------------------------------------------------------------ */

/* SELECT nome ASSIGN TO destino.  (FILE-CONTROL) */
typedef enum {
  ORG_SEQUENCIAL,       /* ORGANIZATION SEQUENTIAL (registros de tamanho fixo) */
  ORG_LINHA_SEQUENCIAL, /* ORGANIZATION LINE SEQUENTIAL (uma linha por registro) */
  ORG_INDEXADA,
  ORG_RELATIVA
} Organizacao;

typedef struct Selecao {
  char nome[TAM_NOME];
  char *destino; /* texto do destino fisico; NULL se ausente */
  Posicao pos;
  /* geracao de codigo */
  int destino_literal;      /* ASSIGN TO "arquivo.dat" (1) ou TO NOME (0) */
  int opcional;             /* SELECT OPTIONAL */
  Organizacao organizacao;
  struct Expr *status;      /* FILE STATUS IS item (ou NULL) */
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
typedef enum {
  USO_DISPLAY,
  USO_BINARIO,  /* COMP, COMP-4, COMP-5, BINARY */
  USO_DECIMAL,  /* COMP-3, PACKED-DECIMAL */
  USO_PONTO_FLUTUANTE, /* COMP-1, COMP-2 */
  USO_INDICE,
  USO_PONTEIRO
} Uso;

/* Valor (ou faixa) de VALUE; nivel 88 pode ter varios. */
typedef struct ValorFaixa {
  struct Expr *de;
  struct Expr *ate; /* THRU; NULL se valor unico */
  struct ValorFaixa *proximo;
} ValorFaixa;

typedef struct ItemDados {
  int nivel;
  char nome[TAM_NOME];
  char *pic;
  TipoValor tipo_valor;
  char *valor;
  Posicao pos;
  /* geracao de codigo */
  int ocorrencias;          /* OCCURS n (maximo em OCCURS n TO m); 0 = sem */
  char redefine[TAM_NOME];  /* REDEFINES nome; vazio = nao redefine */
  Uso uso;
  int sinal_separado;       /* SIGN ... SEPARATE */
  int sinal_inicial;        /* SIGN LEADING */
  int justificado;          /* JUSTIFIED RIGHT */
  int branco_se_zero;       /* BLANK WHEN ZERO */
  ValorFaixa *valores;      /* VALUE completo (ALL, figurativas, listas 88) */
  char arquivo[TAM_NOME];   /* registro 01 de um FD: nome do arquivo */
  int secao;                /* 0 WORKING/LOCAL, 1 FILE, 2 LINKAGE */
  int eh_indice;            /* criado para INDEXED BY (nao existe no fonte) */
  char indexado_por[TAM_NOME]; /* primeiro indice de INDEXED BY (SEARCH) */
  struct ItemDados *proximo;
} ItemDados;

/* ------------------------------------------------------------------ */
/* PROCEDURE DIVISION                                                  */
/* ------------------------------------------------------------------ */

typedef enum { OP_IDENT, OP_NUM_LIT, OP_STR_LIT } TipoOperando;

/* Qualificador de "A OF B OF C": A tem qualificadores B -> C (nessa ordem) */
typedef struct Qualificador Qualificador;
struct Qualificador {
  char nome[TAM_NOME];
  struct Qualificador *proximo;
};

/* ------------------------------------------------------------------ */
/* Expressoes e condicoes completas (geracao de codigo)                */
/* ------------------------------------------------------------------ */

typedef enum {
  EX_NUM,     /* literal numerico; texto normalizado com '.' decimal  */
  EX_STR,     /* literal alfanumerico; texto sem aspas, tamanho bytes  */
  EX_FIG,     /* constante figurativa                                   */
  EX_REF,     /* identificador: texto = nome                           */
  EX_BIN,     /* esq op dir; op em + - * / ^                            */
  EX_NEG,     /* -esq                                                    */
  EX_FUNC,    /* FUNCTION texto(args)                                    */
  EX_PALAVRA  /* argumento-palavra de funcao: LEADING, TRAILING          */
} TipoExpr;

typedef enum { FIG_ZERO, FIG_ESPACO, FIG_ALTO, FIG_BAIXO, FIG_ASPAS, FIG_NULO } Figurativa;

typedef struct Expr {
  TipoExpr tipo;
  Posicao pos;
  char *texto;
  int tamanho;                  /* EX_STR: numero de bytes              */
  Figurativa figurativa;        /* EX_FIG                               */
  int todos;                    /* ALL "x" / ALL ZERO                   */
  struct Qualificador *qualificadores; /* EX_REF: A OF B OF C -> B, C   */
  struct Expr *indices;         /* EX_REF: subscritos                   */
  struct Expr *ref_inicio;      /* EX_REF: referencia parcial (ini:tam) */
  struct Expr *ref_tamanho;     /*         tamanho; NULL = ate o fim    */
  int tamanho_de;               /* LENGTH OF referencia                  */
  char op;                      /* EX_BIN                               */
  struct Expr *esq, *dir;       /* EX_BIN, EX_NEG (esq)                 */
  struct Expr *args;            /* EX_FUNC                              */
  int arredondar;               /* destino com ROUNDED                  */
  struct Expr *proximo;
} Expr;

typedef enum { CD_E, CD_OU, CD_NAO, CD_REL, CD_CLASSE, CD_NOME } TipoCond;

typedef struct Cond {
  TipoCond tipo;
  Posicao pos;
  struct Cond *a, *b;  /* CD_E, CD_OU: a b; CD_NAO: a                  */
  Expr *esq, *dir;     /* CD_REL: esq rel dir; CD_CLASSE e CD_NOME: esq */
  char rel[3];         /* "=", "<", ">", "<=", ">=", "<>"               */
  char classe[20];     /* NUMERIC, ALPHABETIC, POSITIVE, ZERO...        */
} Cond;

/* EVALUATE: sujeitos e objetos de cada WHEN. */
typedef enum {
  OBJ_QUALQUER, /* ANY                     */
  OBJ_VALOR,    /* expressao [THRU expr]   */
  OBJ_COND,     /* condicao                */
  OBJ_VERDADE,  /* TRUE                    */
  OBJ_FALSO     /* FALSE                   */
} TipoObjeto;

typedef struct Objeto {
  TipoObjeto tipo;
  int negado;          /* NOT objeto */
  Expr *de, *ate;
  struct Cond *cond;
  struct Objeto *proximo;
} Objeto;

typedef struct Quando {
  Objeto *objetos;     /* um por sujeito (ALSO)                         */
  int outro;           /* WHEN OTHER                                    */
  struct Comando *comandos; /* NULL: compartilha os do proximo WHEN   */
  struct Quando *proximo;
} Quando;

/* PERFORM VARYING var FROM de BY passo UNTIL ate [AFTER ...] */
typedef struct Variacao {
  Expr *var, *de, *passo;
  Cond *ate;
  struct Variacao *proximo;
} Variacao;

/* STRING: cada origem com seu delimitador (NULL = DELIMITED BY SIZE). */
typedef struct ParteString {
  Expr *valor;
  Expr *delimitador;
  struct ParteString *proximo;
} ParteString;

/* UNSTRING ... INTO alvo [DELIMITER IN d] [COUNT IN c] */
typedef struct AlvoUnstring {
  Expr *alvo, *delimitador_em, *contador;
  struct AlvoUnstring *proximo;
} AlvoUnstring;

/* INSPECT TALLYING/REPLACING: CHARACTERS, ALL, LEADING ou FIRST. */
typedef enum { INS_CARACTERES, INS_TODOS, INS_INICIAIS, INS_PRIMEIRO } TipoInspecao;

typedef struct ItemInspect {
  TipoInspecao tipo;
  Expr *contador;      /* TALLYING: contador desta clausula           */
  Expr *valor;         /* ALL/LEADING/FIRST valor                       */
  Expr *por;           /* REPLACING ... BY por                          */
  int limite;          /* 0 nenhum, 1 BEFORE INITIAL, 2 AFTER INITIAL   */
  Expr *limite_valor;
  struct ItemInspect *proximo;
} ItemInspect;

/* Expressao ou condicao cujos nomes a semantica deve resolver. */
typedef struct Verificar {
  Expr *expr;
  struct Cond *cond;
  struct Verificar *proximo;
} Verificar;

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
  CMD_COMPUTE,  /* COMPUTE destino = expressao          */
  /* Comandos usados so pela geracao de codigo; a semantica verifica os
     nomes neles por meio de "verificar", "condicao" etc. */
  CMD_EVALUATE,
  CMD_CONTINUE,
  CMD_EXIT,          /* opcao: SAIR_* */
  CMD_PROXIMA_SENTENCA, /* NEXT SENTENCE */
  CMD_SET,           /* opcao: SET_* */
  CMD_INITIALIZE,
  CMD_STRING,
  CMD_UNSTRING,
  CMD_INSPECT,
  CMD_SEARCH,
  CMD_REWRITE,
  CMD_CALL,          /* CALL 'PROGRAMA' USING ...: expr = programa, lidos = argumentos */
  CMD_NAO_SUPORTADO  /* CALL, ALTER, START...: aviso na geracao */
} TipoComando;

enum { SAIR_NADA, SAIR_PARAGRAFO, SAIR_SECAO, SAIR_PERFORM, SAIR_PROGRAMA };
enum { SET_PARA, SET_SOMAR, SET_SUBTRAIR, SET_VERDADEIRO };
enum { ACEITAR_TECLADO, ACEITAR_DATA, ACEITAR_DATA_LONGA, ACEITAR_DIA,
       ACEITAR_DIA_LONGO, ACEITAR_HORA, ACEITAR_DIA_DA_SEMANA };
enum { ABRIR_ENTRADA, ABRIR_SAIDA, ABRIR_ES, ABRIR_EXTENSAO };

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

  /* ---- geracao de codigo (a semantica so le "verificar" e os nos
     de condicao, variacoes, sujeitos e quandos) ---- */
  int em_linha;          /* PERFORM em linha (corpo), sem paragrafo alvo  */
  Expr *expr;            /* MOVE/SET/COMPUTE: origem; PERFORM n TIMES;
                            READ INTO; WRITE FROM; ACCEPT/SEARCH: alvo  */
  Expr *alvos;           /* MOVE, aritmetica, COMPUTE, SET, INITIALIZE:
                            destinos (com ROUNDED em Expr.arredondar)   */
  Expr *lidos;           /* DISPLAY: itens; aritmetica: valores lidos;
                            CALL: argumentos                              */
  Expr *resto;           /* DIVIDE ... REMAINDER                          */
  Cond *condicao;        /* IF; PERFORM UNTIL                             */
  int teste_depois;      /* PERFORM WITH TEST AFTER                       */
  Variacao *variacoes;   /* PERFORM VARYING                               */
  struct Comando *corpo;     /* PERFORM em linha; ON SIZE ERROR; AT END;
                                INVALID KEY; ON OVERFLOW                  */
  struct Comando *corpo_nao; /* NOT ON SIZE ERROR; NOT AT END...          */
  Objeto *sujeitos;      /* EVALUATE                                      */
  Quando *quandos;       /* EVALUATE; SEARCH (objetos com a condicao)     */
  ParteString *partes;   /* STRING                                        */
  Expr *ponteiro;        /* STRING/UNSTRING WITH POINTER                  */
  Expr *delimitadores;   /* UNSTRING DELIMITED BY (Expr.todos = ALL)      */
  AlvoUnstring *alvos_unstring;
  Expr *contador;        /* UNSTRING TALLYING IN                          */
  ItemInspect *inspecoes;
  Expr *conversao_de, *conversao_para; /* INSPECT CONVERTING de TO para   */
  int conversao_limite;  /* INSPECT CONVERTING BEFORE (1) / AFTER (2)     */
  Expr *conversao_limite_valor;
  Expr *substituicoes;   /* INITIALIZE REPLACING: Expr.texto = categoria,
                            Expr.esq = valor                              */
  int opcao;             /* DISPLAY: 1 = sem avanco; ACCEPT/OPEN/SET/EXIT:
                            variante (enums acima); WRITE: 1 BEFORE, 2 AFTER */
  Expr *avanco;          /* WRITE ADVANCING n (NULL com PAGE)             */
  int pagina;            /* WRITE ... ADVANCING PAGE                      */
  int sentenca;          /* numero da sentenca (NEXT SENTENCE)            */
  char texto[64];        /* CMD_NAO_SUPORTADO: verbo                      */
  Verificar *verificar;  /* nomes que a semantica deve resolver, alem dos
                            Operandos acima (sem repeti-los)              */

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
  int virgula_decimal;          /* DECIMAL-POINT IS COMMA  */
  Expr *usando;                 /* PROCEDURE DIVISION USING (subprograma) */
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
Expr *ast_nova_expr(TipoExpr tipo, const char *texto, Posicao pos);
Cond *ast_nova_cond(TipoCond tipo, Posicao pos);
void *ast_alocar(size_t tamanho); /* zerado; encerra se faltar memoria */

/* Anexa "no" ao fim da lista "cabeca" (qualquer lista encadeada por proximo) */
#define AST_ANEXAR(cabeca, no)                                                \
  do {                                                                        \
    __typeof__(cabeca) *ast_p_ = &(cabeca);                                   \
    while (*ast_p_) ast_p_ = &(*ast_p_)->proximo;                             \
    *ast_p_ = (no);                                                           \
  } while (0)

#endif
