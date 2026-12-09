#include "parser.h"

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
          p->arquivo, t->linha, t->coluna, esperado, t->tipo ? "'" : "",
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
  fprintf(stderr, "%s:%d:%d: aviso: ", p->arquivo, t->linha, t->coluna);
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

static void literal(Parser *p) {
  aceitar(p, "ALL");
  if (!constante(p)) erro(p, "literal");
  const TokenCobol *t = p->token++;
  /* Com DECIMAL-POINT IS COMMA, 5,37 chega do lexer como 5 , 37. */
  if (p->virgula_decimal && t->tipo == NUMERICO && atual(p, ",") &&
      p->token[1].tipo == NUMERICO && colados(t, p->token) &&
      colados(p->token, p->token + 1)) p->token += 2;
}

/* Nomes de funcoes intrinsecas podem coincidir com palavras reservadas
   (RANDOM, LENGTH...). */
static void nome_funcao(Parser *p) {
  if (p->token->tipo == IDENTIFICADOR || p->token->tipo == RESERVADA) p->token++;
  else erro(p, "nome de funcao");
}

static void expressao(Parser *p);
static void operando(Parser *p);

static void referencia(Parser *p) {
  nome(p);
  for (;;) {
    if (aceitar(p, "OF") || aceitar(p, "IN")) {
      nome(p);
    } else if (aceitar(p, "(")) {
      expressao(p);
      if (aceitar(p, ":")) {
        /* Referencia parcial: NOME(inicio:tamanho), tamanho opcional. */
        if (!atual(p, ")")) expressao(p);
      } else {
        while (!atual(p, ")")) {
          aceitar(p, ",");
          expressao(p);
        }
      }
      exigir(p, ")");
    } else {
      return;
    }
  }
}

static void operando(Parser *p) {
  if (constante(p) || atual(p, "ALL")) {
    literal(p);
  } else if (aceitar(p, "FUNCTION")) {
    nome_funcao(p);
    /* Argumentos e, opcionalmente, referencia parcial: FUNCTION F(A)(1:8). */
    while (aceitar(p, "(")) {
      if (!atual(p, ")")) expressao(p);
      if (aceitar(p, ":")) {
        if (!atual(p, ")")) expressao(p);
      } else {
        while (!atual(p, ")")) {
          aceitar(p, ",");
          expressao(p);
        }
      }
      exigir(p, ")");
    }
  } else {
    referencia(p);
  }
}

static int operador(const Parser *p) {
  switch (p->token->tipo) {
    case MAIS: case MENOS: return 1;
    case MULTIPLICACAO: case DIVISAO: return 2;
    case POTENCIA: return 3;
    default: return 0;
  }
}

static void expressao_com_precedencia(Parser *p, int minima) {
  if (!aceitar(p, "+")) aceitar(p, "-");
  if (aceitar(p, "(")) {
    expressao(p);
    exigir(p, ")");
  } else {
    operando(p);
  }
  int precedencia;
  while ((precedencia = operador(p)) >= minima) {
    p->token++;
    expressao_com_precedencia(p, precedencia + (precedencia != 3));
  }
}

static void expressao(Parser *p) {
  expressao_com_precedencia(p, 1);
}

/* Consome um operador relacional e devolve '=', '<' ou '>' (0 se nao ha). */
static char comparador(Parser *p) {
  if (aceitar(p, "=")) return '=';
  if (aceitar(p, ">")) {
    aceitar(p, "=");
    return '>';
  }
  if (aceitar(p, "<")) {
    if (!aceitar(p, "=")) aceitar(p, ">");
    return '<';
  }
  if (aceitar(p, "EQUAL")) {
    aceitar(p, "TO");
    return '=';
  }
  if (atual(p, "GREATER") || atual(p, "LESS")) {
    char op = atual(p, "GREATER") ? '>' : '<';
    p->token++;
    aceitar(p, "THAN");
    if (atual(p, "OR") && igual(p->token + 1, "EQUAL")) {
      p->token += 2;
      aceitar(p, "TO");
    }
    return op;
  }
  return 0;
}

static Operando *operando_da_faixa(Parser *p, const TokenCobol *inicio,
                                   const TokenCobol *fim);

/* Se saida != NULL, preenche a Condicao da AST, que so representa
   "a op b" ou um nome de condicao (nivel 88): usa a primeira comparacao
   simples, ou o nome quando a condicao comeca por um nome isolado. Testes
   de classe, expressoes e subcondicoes entre parenteses nao entram. */
static void condicao(Parser *p, Condicao *saida) {
  int primeiro = 1;
  do {
    aceitar(p, "NOT");
    const TokenCobol *inicio = p->token;
    int composto = 0;
    if (aceitar(p, "(")) {
      condicao(p, NULL);
      exigir(p, ")");
      composto = 1;
    } else {
      expressao(p);
    }
    const TokenCobol *fim = p->token;
    int is = aceitar(p, "IS");
    int not = aceitar(p, "NOT");
    char op = comparador(p);
    if (op) {
      const TokenCobol *inicio_dir = p->token;
      expressao(p);
      if (saida && !saida->esq && !composto) {
        Operando *esq = operando_da_faixa(p, inicio, fim);
        Operando *dir = operando_da_faixa(p, inicio_dir, p->token);
        if (esq && dir) {
          saida->esq = esq;
          saida->op = op;
          saida->dir = dir;
        }
      }
    } else if (is || not) {
      if (!aceitar(p, "NUMERIC") && !aceitar(p, "ALPHABETIC") &&
          !aceitar(p, "POSITIVE") && !aceitar(p, "NEGATIVE") &&
          !aceitar(p, "ZERO")) erro(p, "comparacao ou teste de classe");
    } else if (saida && primeiro && !composto) {
      Operando *nome_88 = operando_da_faixa(p, inicio, fim);
      if (nome_88 && nome_88->tipo == OP_IDENT) {
        saida->esq = nome_88;
        saida->op = 0;
        saida->dir = NULL;
      }
    }
    primeiro = 0;
  } while (aceitar(p, "AND") || aceitar(p, "OR"));
}

static int rotulo(const TokenCobol *t) {
  return nome_paragrafo(t) &&
         (igual(t + 1, ".") || igual(t + 1, "SECTION"));
}

static int inicia_operando(const Parser *p) {
  if (p->token->coluna <= 11 && rotulo(p->token)) return 0;
  return p->token->tipo == IDENTIFICADOR || constante(p) ||
         atual(p, "FUNCTION") || atual(p, "ALL");
}

/* operando()/referencia() que tambem devolvem o no da AST (NULL quando o
   operando nao cabe nela, como FUNCTION X(...) ou uma expressao). */
static Operando *operando_ast(Parser *p) {
  const TokenCobol *inicio = p->token;
  operando(p);
  return operando_da_faixa(p, inicio, p->token);
}

static Operando *referencia_ast(Parser *p) {
  const TokenCobol *inicio = p->token;
  referencia(p);
  return operando_da_faixa(p, inicio, p->token);
}

static void anexar_operando(Operando **lista, Operando *op) {
  if (lista && op) AST_ANEXAR(*lista, op);
}

static void operandos(Parser *p, Operando **lista) {
  if (!inicia_operando(p)) erro(p, "identificador ou literal");
  anexar_operando(lista, operando_ast(p));
  while (inicia_operando(p) || atual(p, ",") || atual(p, ";")) {
    if (!aceitar(p, ",")) aceitar(p, ";");
    anexar_operando(lista, operando_ast(p));
  }
}

static void referencias(Parser *p, Operando **lista) {
  anexar_operando(lista, referencia_ast(p));
  while ((p->token->tipo == IDENTIFICADOR &&
          !(p->token->coluna <= 11 && rotulo(p->token))) ||
         atual(p, ",") || atual(p, ";")) {
    if (!aceitar(p, ",")) aceitar(p, ";");
    anexar_operando(lista, referencia_ast(p));
  }
}

static Posicao posicao(const TokenCobol *t) {
  Posicao pos = {t->linha, t->coluna};
  return pos;
}

/* Cria o comando e o anexa a lista corrente (paragrafo, THEN ou ELSE). */
static Comando *novo_comando(Parser *p, TipoComando tipo, const TokenCobol *verbo) {
  Comando *c = ast_novo_comando(tipo, posicao(verbo));
  if (p->comandos) AST_ANEXAR(*p->comandos, c);
  return c;
}

/* Um comando de arquivo por nome: OPEN INPUT A B gera OPEN A e OPEN B. */
static void comandos_de_arquivo(Parser *p, TipoComando tipo, const Operando *arquivos) {
  for (const Operando *a = arquivos; a; a = a->proximo) {
    Comando *c = ast_novo_comando(tipo, a->pos);
    ast_copiar_nome(c->arquivo, a->texto);
    if (p->comandos) AST_ANEXAR(*p->comandos, c);
  }
}

/* WRITE recebe o registro; a AST (e a regra 4) usa o arquivo do FD. */
static const char *arquivo_do_registro(const Parser *p, const char *registro) {
  for (int i = 0; i < p->n_registros; i++) {
    if (!strcasecmp(p->registros[i].registro, registro)) return p->registros[i].arquivo;
  }
  return registro;
}

/* Converte os tokens [inicio, fim) de um operando ja validado em no da AST.
   Cabem: literal (com ALL opcional), constante figurativa e identificador
   com qualificadores OF/IN, subscritos e referencia parcial (ignorados).
   Expressoes, sinais e FUNCTION devolvem NULL. */
static Operando *operando_da_faixa(Parser *p, const TokenCobol *inicio,
                                   const TokenCobol *fim) {
  if (inicio < fim && igual(inicio, "ALL")) inicio++;
  if (inicio >= fim) return NULL;
  const TokenCobol *t = inicio;
  Posicao pos = posicao(t);
  long n = fim - inicio;

  if (t->tipo == NUMERICO) {
    if (n == 1) return ast_novo_operando(OP_NUM_LIT, t->texto, pos);
    /* 5,37 com DECIMAL-POINT IS COMMA: normaliza para 5.37 */
    if (n == 3 && igual(t + 1, ",") && t[2].tipo == NUMERICO) {
      char texto[80];
      snprintf(texto, sizeof texto, "%s.%s", t->texto, t[2].texto);
      return ast_novo_operando(OP_NUM_LIT, texto, pos);
    }
    return NULL;
  }
  if (n == 1 && t->tipo == STRING) return ast_novo_operando(OP_STR_LIT, t->texto, pos);
  if (n == 1 && (igual(t, "ZERO") || igual(t, "ZEROS") || igual(t, "ZEROES")))
    return ast_novo_operando(OP_NUM_LIT, "0", pos);
  if (n == 1 && (igual(t, "SPACE") || igual(t, "SPACES")))
    return ast_novo_operando(OP_STR_LIT, "\" \"", pos);
  if (n == 1 && (igual(t, "QUOTE") || igual(t, "QUOTES")))
    return ast_novo_operando(OP_STR_LIT, "'\"'", pos);
  if (n == 1 && (igual(t, "HIGH-VALUE") || igual(t, "HIGH-VALUES") ||
                 igual(t, "LOW-VALUE") || igual(t, "LOW-VALUES") ||
                 igual(t, "NULL") || igual(t, "NULLS")))
    return ast_novo_operando(OP_STR_LIT, "\"\"", pos); /* sem tamanho fixo */
  if (t->tipo != IDENTIFICADOR) return NULL;
  /* LENGTH OF X e ADDRESS OF X sao registradores especiais, nao variaveis. */
  if ((igual(t, "LENGTH") || igual(t, "ADDRESS")) && n > 1 && igual(t + 1, "OF"))
    return NULL;

  Operando *op = ast_novo_operando(OP_IDENT, t->texto, pos);
  for (t++; t < fim; t++) {
    if (igual(t, "(")) {
      int profundidade = 1;
      while (++t < fim && profundidade) {
        if (igual(t, "(")) profundidade++;
        else if (igual(t, ")")) profundidade--;
      }
      t--;
    } else if ((igual(t, "OF") || igual(t, "IN")) && t + 1 < fim) {
      t++;
      AST_ANEXAR(op->qualificadores, ast_novo_qualificador(t->texto));
    } else {
      return NULL; /* por exemplo, A + 1 */
    }
  }
  (void)p;
  return op;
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

static void perform(Parser *p, const TokenCobol *verbo) {
  int externo = nome_paragrafo(p->token) && !igual(p->token + 1, "TIMES");
  if (externo) {
    Comando *c = novo_comando(p, CMD_PERFORM, verbo);
    ast_copiar_nome(c->alvo, p->token->texto);
    destino(p);
    if (aceitar(p, "THRU") || aceitar(p, "THROUGH")) {
      ast_copiar_nome(c->alvo_ate, p->token->texto);
      destino(p);
    }
  }
  if (aceitar(p, "WITH")) {
    exigir(p, "TEST");
    if (!aceitar(p, "BEFORE")) exigir(p, "AFTER");
  }
  if (aceitar(p, "VARYING")) {
    do {
      referencia(p);
      exigir(p, "FROM");
      operando(p);
      exigir(p, "BY");
      operando(p);
      exigir(p, "UNTIL");
      condicao(p, NULL);
    } while (aceitar(p, "AFTER"));
  } else if (aceitar(p, "UNTIL")) {
    condicao(p, NULL);
  } else if ((p->token->tipo == NUMERICO || p->token->tipo == IDENTIFICADOR) &&
             igual(p->token + 1, "TIMES")) {
    p->token += 2;
  }
  if (!externo) {
    bloco(p);
    exigir(p, "END-PERFORM");
  }
}

static void tratamento_tamanho(Parser *p);

/* Junta a lista b ao fim de a. */
static void juntar(Operando **a, Operando *b) {
  if (b) AST_ANEXAR(*a, b);
}

static TipoComando comando_aritmetico(const char *verbo) {
  if (!strcasecmp(verbo, "ADD")) return CMD_ADD;
  if (!strcasecmp(verbo, "SUBTRACT")) return CMD_SUBTRACT;
  if (!strcasecmp(verbo, "MULTIPLY")) return CMD_MULTIPLY;
  return CMD_DIVIDE;
}

/* ADD/SUBTRACT/MULTIPLY/DIVIDE. Na AST, "operandos" sao os valores lidos e
   "destino" os itens que recebem o resultado:
     ADD a b TO c d          operandos a b      destino c d
     ADD a TO b GIVING c     operandos a b      destino c (com GIVING)
     MULTIPLY a BY b         operandos a        destino b
     DIVIDE a INTO b         operandos a        destino b
     DIVIDE a BY b GIVING c REMAINDER r   operandos a b   destino c r */
static void aritmetica(Parser *p, const char *verbo, const TokenCobol *inicio) {
  const char *preposicao = "BY";
  if (!strcasecmp(verbo, "ADD")) preposicao = "TO";
  if (!strcasecmp(verbo, "SUBTRACT")) preposicao = "FROM";
  Operando *primeira = NULL, *segunda = NULL, *resultado = NULL;
  int correspondente = 0;
  if (!strcasecmp(verbo, "DIVIDE")) {
    anexar_operando(&primeira, operando_ast(p));
    if (!aceitar(p, "INTO")) exigir(p, "BY");
  } else {
    correspondente = aceitar(p, "CORRESPONDING");
    operandos(p, &primeira);
    /* ADD A B GIVING C: no COBOL-85 o TO e opcional na forma GIVING. */
    if (strcasecmp(verbo, "ADD") || !atual(p, "GIVING")) exigir(p, preposicao);
  }
  if (!atual(p, "GIVING")) {
    anexar_operando(&segunda, operando_ast(p));
    aceitar(p, "ROUNDED");
    while (p->token->tipo == IDENTIFICADOR &&
           !(p->token->coluna <= 11 && rotulo(p->token))) {
      anexar_operando(&segunda, referencia_ast(p));
      aceitar(p, "ROUNDED");
    }
  }
  int giving = aceitar(p, "GIVING");
  if (giving) {
    do {
      anexar_operando(&resultado, referencia_ast(p));
      aceitar(p, "ROUNDED");
    } while (p->token->tipo == IDENTIFICADOR);
  }
  if (aceitar(p, "REMAINDER")) anexar_operando(&resultado, referencia_ast(p));

  /* CORRESPONDING opera sobre grupos, campo a campo: fica fora da AST.
     O comando entra antes do ON SIZE ERROR, que vem depois no fonte. */
  if (!correspondente) {
    Comando *c = novo_comando(p, comando_aritmetico(verbo), inicio);
    c->com_giving = giving;
    c->operandos = primeira;
    if (giving) {
      juntar(&c->operandos, segunda);
      c->destino = resultado;
    } else {
      c->destino = segunda;
    }
  }
  tratamento_tamanho(p);
  char fim[32];
  snprintf(fim, sizeof fim, "END-%s", verbo);
  aceitar(p, fim);
}

/* Variaveis e literais de uma expressao aritmetica [inicio, fim), para a
   AST. Chamadas de FUNCTION (com argumentos) e LENGTH OF ficam de fora. */
static void operandos_da_expressao(Parser *p, const TokenCobol *inicio,
                                   const TokenCobol *fim, Operando **lista) {
  const TokenCobol *t = inicio;
  while (t < fim) {
    if (igual(t, "FUNCTION") || ((igual(t, "LENGTH") || igual(t, "ADDRESS")) &&
                                 t + 1 < fim && igual(t + 1, "OF"))) {
      t += igual(t, "FUNCTION") ? 2 : 3; /* FUNCTION nome / LENGTH OF nome */
      while (t < fim && igual(t, "(")) { /* argumentos e referencia parcial */
        int profundidade = 0;
        do {
          if (igual(t, "(")) profundidade++;
          else if (igual(t, ")")) profundidade--;
          t++;
        } while (t < fim && profundidade);
      }
    } else if (t->tipo == IDENTIFICADOR) {
      const TokenCobol *nome_ini = t++;
      for (;;) {
        if (t + 1 < fim && (igual(t, "OF") || igual(t, "IN"))) {
          t += 2;
        } else if (t < fim && igual(t, "(")) {
          int profundidade = 0;
          do {
            if (igual(t, "(")) profundidade++;
            else if (igual(t, ")")) profundidade--;
            t++;
          } while (t < fim && profundidade);
        } else {
          break;
        }
      }
      anexar_operando(lista, operando_da_faixa(p, nome_ini, t));
    } else if (t->tipo == NUMERICO || t->tipo == STRING || igual(t, "ZERO") ||
               igual(t, "ZEROS") || igual(t, "ZEROES") || igual(t, "SPACE") ||
               igual(t, "SPACES")) {
      anexar_operando(lista, operando_da_faixa(p, t, t + 1));
      t++;
    } else {
      t++; /* operadores, parenteses, sinais */
    }
  }
}

/* [NOT] ON SIZE ERROR das instrucoes aritmeticas. */
static void tratamento_tamanho(Parser *p) {
  while (atual(p, "SIZE") || (atual(p, "ON") && igual(p->token + 1, "SIZE")) ||
         (atual(p, "NOT") && (igual(p->token + 1, "ON") ||
                              igual(p->token + 1, "SIZE")))) {
    aceitar(p, "NOT");
    aceitar(p, "ON");
    exigir(p, "SIZE");
    exigir(p, "ERROR");
    bloco(p);
  }
}

static void tratamento_arquivo(Parser *p) {
  while (atual(p, "AT") || atual(p, "INVALID") ||
         (atual(p, "NOT") && (igual(p->token + 1, "AT") ||
                              igual(p->token + 1, "INVALID")))) {
    aceitar(p, "NOT");
    if (aceitar(p, "AT")) {
      exigir(p, "END");
    } else {
      exigir(p, "INVALID");
      aceitar(p, "KEY");
    }
    bloco(p);
  }
}

static void inspect(Parser *p) {
  operando(p);
  if (aceitar(p, "CONVERTING")) {
    operando(p);
    exigir(p, "TO");
    operando(p);
    return;
  }
  if (aceitar(p, "TALLYING")) {
    referencia(p);
    exigir(p, "FOR");
    do {
      if (!aceitar(p, "CHARACTERS")) {
        if (!aceitar(p, "ALL")) exigir(p, "LEADING");
        operando(p);
      }
      if (aceitar(p, "BEFORE") || aceitar(p, "AFTER")) {
        aceitar(p, "INITIAL");
        operando(p);
      }
    } while (atual(p, "ALL") || atual(p, "LEADING") || atual(p, "CHARACTERS"));
    if (!atual(p, "REPLACING")) return;
  }
  exigir(p, "REPLACING");
  do {
    if (!aceitar(p, "CHARACTERS")) {
      if (!aceitar(p, "ALL") && !aceitar(p, "LEADING")) exigir(p, "FIRST");
      operando(p);
    }
    exigir(p, "BY");
    operando(p);
    if (aceitar(p, "BEFORE") || aceitar(p, "AFTER")) {
      aceitar(p, "INITIAL");
      operando(p);
    }
  } while (atual(p, "ALL") || atual(p, "LEADING") ||
           atual(p, "FIRST") || atual(p, "CHARACTERS"));
}

/* Extensao do GnuCOBOL para tela: AT LINE n COLUMN m, ou AT nnnn. */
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

static void instrucao(Parser *p) {
  const TokenCobol *inicio = p->token;
  const char *verbo = p->token->texto;
  if (aceitar(p, "DISPLAY")) {
    Operando *lista = NULL;
    operandos(p, &lista);
    if (lista) novo_comando(p, CMD_DISPLAY, inicio)->operandos = lista;
    posicao_tela(p);
    if (aceitar(p, "UPON")) nome(p);
    if (aceitar(p, "WITH") || atual(p, "NO")) {
      exigir(p, "NO");
      exigir(p, "ADVANCING");
    }
  } else if (aceitar(p, "ACCEPT")) {
    Operando *alvo = referencia_ast(p);
    if (alvo) novo_comando(p, CMD_ACCEPT, inicio)->destino = alvo;
    posicao_tela(p);
    if (aceitar(p, "FROM")) {
      nome(p);
      if (atual(p, "YYYYMMDD") || atual(p, "YYYYDDD")) p->token++;
    }
  } else if (aceitar(p, "MOVE")) {
    aceitar(p, "CORRESPONDING");
    Operando *origem = operando_ast(p);
    exigir(p, "TO");
    Operando *destinos = NULL;
    referencias(p, &destinos);
    if (origem && destinos) {
      Comando *c = novo_comando(p, CMD_MOVE, inicio);
      c->origem = origem;
      c->destino = destinos;
    }
  } else if (aceitar(p, "IF")) {
    Condicao cond = {0};
    condicao(p, &cond);
    aceitar(p, "THEN");
    /* Sem condicao representavel, os comandos internos vao para a lista
       corrente: continuam verificados, sem o no IF. */
    Comando **lista = p->comandos;
    Comando *c = NULL;
    if (cond.esq) {
      c = novo_comando(p, CMD_IF, inicio);
      c->cond = cond;
      p->comandos = &c->entao;
    }
    bloco(p);
    if (aceitar(p, "ELSE")) {
      if (c) p->comandos = &c->senao;
      bloco(p);
    }
    p->comandos = lista;
    /* Sem END-IF, o IF termina no ponto ou no terminador da instrucao que
       o contem (por exemplo END-PERFORM); quem chamou valida o que segue. */
    aceitar(p, "END-IF");
  } else if (aceitar(p, "STOP")) {
    exigir(p, "RUN");
    novo_comando(p, CMD_STOP_RUN, inicio);
  } else if (aceitar(p, "PERFORM")) {
    perform(p, inicio);
  } else if (aceitar(p, "GO")) {
    aceitar(p, "TO");
    ast_copiar_nome(novo_comando(p, CMD_GOTO, inicio)->alvo, p->token->texto);
    destino(p);
  } else if (aceitar(p, "ADD") || aceitar(p, "SUBTRACT") ||
             aceitar(p, "MULTIPLY") || aceitar(p, "DIVIDE")) {
    aritmetica(p, verbo, inicio);
  } else if (aceitar(p, "COMPUTE")) {
    Operando *destinos = NULL;
    do {
      anexar_operando(&destinos, referencia_ast(p));
      aceitar(p, "ROUNDED");
    } while (p->token->tipo == IDENTIFICADOR);
    if (!aceitar(p, "=")) exigir(p, "EQUAL");
    const TokenCobol *inicio_expr = p->token;
    expressao(p);
    Comando *c = novo_comando(p, CMD_COMPUTE, inicio);
    c->destino = destinos;
    operandos_da_expressao(p, inicio_expr, p->token, &c->operandos);
    tratamento_tamanho(p);
    aceitar(p, "END-COMPUTE");
  } else if (aceitar(p, "OPEN")) {
    do {
      if (!aceitar(p, "INPUT") && !aceitar(p, "OUTPUT") &&
          !aceitar(p, "I-O") && !aceitar(p, "EXTEND")) erro(p, "modo de abertura");
      Operando *arquivos = NULL;
      referencias(p, &arquivos);
      comandos_de_arquivo(p, CMD_OPEN, arquivos);
    } while (atual(p, "INPUT") || atual(p, "OUTPUT") ||
             atual(p, "I-O") || atual(p, "EXTEND"));
  } else if (aceitar(p, "CLOSE")) {
    Operando *arquivos = NULL;
    referencias(p, &arquivos);
    comandos_de_arquivo(p, CMD_CLOSE, arquivos);
  } else if (aceitar(p, "INITIALIZE")) {
    referencias(p, NULL);
    if (aceitar(p, "REPLACING")) {
      do {
        p->token++; /* categoria: ALPHANUMERIC, NUMERIC, ALPHABETIC... */
        aceitar(p, "DATA");
        exigir(p, "BY");
        operando(p);
      } while (atual(p, "ALPHANUMERIC") || atual(p, "NUMERIC") ||
               atual(p, "ALPHABETIC") || atual(p, "ALPHANUMERIC-EDITED") ||
               atual(p, "NUMERIC-EDITED") || atual(p, "NATIONAL"));
    }
  } else if (aceitar(p, "READ")) {
    comandos_de_arquivo(p, CMD_READ, referencia_ast(p));
    if (aceitar(p, "NEXT")) aceitar(p, "RECORD");
    if (aceitar(p, "INTO")) referencia(p);
    if (aceitar(p, "KEY")) {
      aceitar(p, "IS");
      referencia(p);
    }
    tratamento_arquivo(p);
    aceitar(p, "END-READ");
  } else if (aceitar(p, "WRITE") || aceitar(p, "REWRITE")) {
    Operando *registro = referencia_ast(p);
    if (registro && !strcasecmp(verbo, "WRITE")) {
      Comando *c = novo_comando(p, CMD_WRITE, inicio);
      ast_copiar_nome(c->arquivo, arquivo_do_registro(p, registro->texto));
    }
    if (aceitar(p, "FROM")) operando(p);
    if (aceitar(p, "BEFORE") || aceitar(p, "AFTER")) {
      aceitar(p, "ADVANCING");
      if (!aceitar(p, "PAGE")) {
        operando(p);
        if (!aceitar(p, "LINES")) aceitar(p, "LINE");
      }
    }
    tratamento_arquivo(p);
    aceitar(p, !strcasecmp(verbo, "WRITE") ? "END-WRITE" : "END-REWRITE");
  } else if (aceitar(p, "START")) {
    referencia(p);
    if (aceitar(p, "KEY")) {
      aceitar(p, "IS");
      if (!comparador(p)) erro(p, "comparador");
      referencia(p);
    }
    tratamento_arquivo(p);
    aceitar(p, "END-START");
  } else if (aceitar(p, "SET")) {
    referencias(p, NULL);
    if (aceitar(p, "UP") || aceitar(p, "DOWN")) exigir(p, "BY");
    else exigir(p, "TO");
    operando(p);
  } else if (aceitar(p, "EVALUATE")) {
    condicao(p, NULL);
    while (aceitar(p, "ALSO")) condicao(p, NULL);
    exigir(p, "WHEN");
    do {
      if (!aceitar(p, "OTHER")) {
        condicao(p, NULL);
        while (aceitar(p, "ALSO")) condicao(p, NULL);
      }
      if (!atual(p, "WHEN")) bloco(p);
    } while (aceitar(p, "WHEN"));
    aceitar(p, "END-EVALUATE");
  } else if (aceitar(p, "STRING")) {
    do {
      operandos(p, NULL);
      if (aceitar(p, "DELIMITED")) {
        exigir(p, "BY");
        if (!aceitar(p, "SIZE")) operando(p);
      }
    } while (inicia_operando(p));
    exigir(p, "INTO");
    referencia(p);
    if (aceitar(p, "WITH")) {
      exigir(p, "POINTER");
      referencia(p);
    }
    if (aceitar(p, "ON")) {
      exigir(p, "OVERFLOW");
      bloco(p);
    }
    aceitar(p, "END-STRING");
  } else if (aceitar(p, "INSPECT")) {
    inspect(p);
  } else if (aceitar(p, "UNSTRING")) {
    referencia(p);
    if (aceitar(p, "DELIMITED")) {
      aceitar(p, "BY");
      do {
        aceitar(p, "ALL");
        operando(p);
      } while (aceitar(p, "OR"));
    }
    exigir(p, "INTO");
    do {
      referencia(p);
      if (aceitar(p, "DELIMITER")) {
        aceitar(p, "IN");
        referencia(p);
      }
      if (aceitar(p, "COUNT")) {
        aceitar(p, "IN");
        referencia(p);
      }
      aceitar(p, ",");
    } while (p->token->tipo == IDENTIFICADOR &&
             !(p->token->coluna <= 11 && rotulo(p->token)));
    if (aceitar(p, "WITH") || atual(p, "POINTER")) {
      exigir(p, "POINTER");
      referencia(p);
    }
    if (aceitar(p, "TALLYING")) {
      aceitar(p, "IN");
      referencia(p);
    }
    while (atual(p, "ON") || atual(p, "OVERFLOW") ||
           (atual(p, "NOT") && (igual(p->token + 1, "ON") ||
                                igual(p->token + 1, "OVERFLOW")))) {
      aceitar(p, "NOT");
      aceitar(p, "ON");
      exigir(p, "OVERFLOW");
      bloco(p);
    }
    aceitar(p, "END-UNSTRING");
  } else if (aceitar(p, "CALL")) {
    operando(p);
    if (aceitar(p, "USING")) {
      do {
        if (aceitar(p, "BY")) {
          if (!aceitar(p, "REFERENCE") && !aceitar(p, "CONTENT")) exigir(p, "VALUE");
        }
        operando(p);
        aceitar(p, ",");
      } while (inicia_operando(p) || atual(p, "BY"));
    }
    if (aceitar(p, "RETURNING") || aceitar(p, "GIVING")) referencia(p);
    if (aceitar(p, "ON") || atual(p, "EXCEPTION") || atual(p, "OVERFLOW")) {
      if (!aceitar(p, "EXCEPTION")) exigir(p, "OVERFLOW");
      bloco(p);
    }
    aceitar(p, "END-CALL");
  } else if (aceitar(p, "ALTER")) {
    do {
      destino(p);
      exigir(p, "TO");
      if (aceitar(p, "PROCEED")) exigir(p, "TO");
      destino(p);
    } while (nome_paragrafo(p->token) && igual(p->token + 1, "TO"));
  } else if (aceitar(p, "SEARCH")) {
    aceitar(p, "ALL");
    referencia(p);
    if (aceitar(p, "VARYING")) referencia(p);
    if (aceitar(p, "AT")) {
      exigir(p, "END");
      bloco(p);
    }
    while (aceitar(p, "WHEN")) {
      condicao(p, NULL);
      if (!aceitar(p, "NEXT")) bloco(p);
      else exigir(p, "SENTENCE");
    }
    aceitar(p, "END-SEARCH");
  } else if (aceitar(p, "EXIT")) {
    if (!aceitar(p, "PERFORM") && !aceitar(p, "SECTION") &&
        !aceitar(p, "PARAGRAPH")) aceitar(p, "PROGRAM");
  } else if (aceitar(p, "NEXT")) {
    exigir(p, "SENTENCE");
  } else if (aceitar(p, "GOBACK")) {
    novo_comando(p, CMD_STOP_RUN, inicio); /* encerra o programa, como STOP RUN */
  } else if (!aceitar(p, "CONTINUE")) {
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
  emitir(p, 0, "%s DIVISION (linha %d)\n", divisao, t->linha);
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
  aceitar(p, "OPTIONAL");
  const TokenCobol *arquivo = p->token;
  nome(p);
  exigir(p, "ASSIGN");
  aceitar(p, "TO");
  const TokenCobol *fisico = p->token;
  if (p->token->tipo == STRING) p->token++;
  else nome(p);
  AST_ANEXAR(p->programa->selects,
             ast_novo_select(arquivo->texto, fisico->texto, posicao(arquivo)));
  for (;;) {
    if (aceitar(p, "ORGANIZATION") || atual(p, "LINE") || atual(p, "SEQUENTIAL") ||
        atual(p, "INDEXED") || atual(p, "RELATIVE")) {
      aceitar(p, "IS");
      if (aceitar(p, "LINE")) exigir(p, "SEQUENTIAL");
      else if (!aceitar(p, "SEQUENTIAL") && !aceitar(p, "INDEXED") &&
               !aceitar(p, "RELATIVE")) erro(p, "organizacao do arquivo");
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
      referencia(p);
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
static void anexar_item(Parser *p, int n, const char *nome_item, const char *figura_pic,
                        const TokenCobol *valor_inicio, const TokenCobol *valor_fim,
                        const TokenCobol *nivel_tok) {
  TipoValor tipo = VALOR_NENHUM;
  const char *texto = NULL;
  Operando *valor = valor_inicio ? operando_da_faixa(p, valor_inicio, valor_fim) : NULL;
  if (valor && valor->tipo != OP_IDENT) {
    tipo = valor->tipo == OP_NUM_LIT ? VALOR_NUMERICO : VALOR_STRING;
    texto = valor->texto;
    if (tipo == VALOR_NUMERICO && !strcmp(texto, "0") && valor_inicio->tipo != NUMERICO &&
        figura_pic && !figura_numerica(figura_pic)) {
      tipo = VALOR_STRING;
      texto = "\"0\"";
    }
  }
  /* Nivel 66 (RENAMES) nao existe na AST. */
  if (n != 66) {
    AST_ANEXAR(p->programa->itens,
               ast_novo_item(n, nome_item, figura_pic, tipo, texto, posicao(nivel_tok)));
  }
  if (n == 1 && p->fd_atual[0] && nome_item[0]) {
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
  if (aceitar(p, "REDEFINES")) referencia(p);
  int pic = 0;
  int valor = 0;
  const TokenCobol *usage = NULL;
  const char *figura_pic = NULL;
  const TokenCobol *valor_inicio = NULL, *valor_fim = NULL;
  for (;;) {
    if (!pic && n != 88 && (aceitar(p, "PIC") || aceitar(p, "PICTURE"))) {
      figura(p);
      figura_pic = p->token[-1].texto;
      pic = 1;
    } else if (!valor && (aceitar(p, "VALUE") || aceitar(p, "VALUES"))) {
      if (!aceitar(p, "IS")) aceitar(p, "ARE");
      valor_inicio = p->token;
      do {
        literal(p);
        if (!valor_fim) valor_fim = p->token; /* a AST guarda o primeiro valor */
        if (aceitar(p, "THRU") || aceitar(p, "THROUGH")) literal(p);
      } while (n == 88 && (aceitar(p, ",") || constante(p) || atual(p, "ALL")));
      valor = 1;
    } else if (aceitar(p, "OCCURS")) {
      if (!inteiro(p->token)) erro(p, "quantidade inteira para OCCURS");
      p->token++;
      if (aceitar(p, "TO")) {
        if (!inteiro(p->token)) erro(p, "quantidade inteira para OCCURS");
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
        referencias(p, NULL);
      }
      if (aceitar(p, "INDEXED")) {
        exigir(p, "BY");
        referencias(p, NULL);
      }
    } else if (aceitar(p, "USAGE")) {
      aceitar(p, "IS");
      if (!(usage = formato_armazenamento(p))) erro(p, "formato de armazenamento");
    } else if (!usage && (usage = formato_armazenamento(p))) {
      /* USAGE implicito: 05 X PIC 9(5) COMP-3. */
    } else if (aceitar(p, "SIGN") || atual(p, "LEADING") || atual(p, "TRAILING")) {
      aceitar(p, "IS");
      if (!aceitar(p, "LEADING")) exigir(p, "TRAILING");
      if (aceitar(p, "SEPARATE")) aceitar(p, "CHARACTER");
    } else if (aceitar(p, "JUSTIFIED") || aceitar(p, "JUST")) {
      aceitar(p, "RIGHT");
    } else if (aceitar(p, "BLANK")) {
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
  anexar_item(p, n, nome_item, figura_pic, valor_inicio, valor_fim, inicio);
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
  if (aceitar(p, "USING")) referencias(p, NULL);
  const TokenCobol *fim_using = p->token;
  exigir(p, ".");
  emitir(p, 0, "PROCEDURE DIVISION (linha %d)\n", cab->linha);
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
        emitir(p, 1, "SECTION %s (linha %d)\n", rot->texto, rot->linha);
        recuo = 2;
      } else {
        area_a(p, rot, "paragrafo");
        emitir(p, recuo, "PARAGRAFO %s (linha %d)\n", rot->texto, rot->linha);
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
        snprintf(prefixo, sizeof prefixo, "[%d] ", inicio->linha);
        emitir_linha(p, recuo + 1, prefixo, inicio, p->token);
        r->instrucoes++;
      } while (inicio_instrucao(p));
      exigir(p, ".");
      r->sentencas++;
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
