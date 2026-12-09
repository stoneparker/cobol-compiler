#include "semantico.h"
#include "origem.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ================================================================== */
/* Tipos internos                                                      */
/* ================================================================== */

typedef enum { SEV_INFO, SEV_AVISO, SEV_ERRO, SEV_SEVERO } Severidade;

typedef enum {
  CAT_NENHUMA, /* desconhecida (item com erro) - suprime erros em cascata */
  CAT_NUMERICA,
  CAT_ALFABETICA,
  CAT_ALFANUMERICA
} Categoria;

#ifdef VALUE_OBRIGATORIO
#define SEV_VALUE_AUSENTE SEV_ERRO
#else
#define SEV_VALUE_AUSENTE SEV_INFO
#endif

#define MAX_DIGITOS_NUMERICO 18

/* Tipo de um dado: vindo de uma PICTURE ou de um literal */
typedef struct {
  Categoria cat;
  int tamanho;          /* posicoes da PIC / tamanho do literal (0 = desconhecido) */
  int dig_int;          /* digitos antes do V (numerico) */
  int dig_dec;          /* digitos depois do V (numerico) */
  int com_sinal;        /* PIC iniciada por S */
  int editado;          /* PIC editada (Z, *, ., ',', CR...): tratada como alfanumerica */
  int literal_digitos;  /* literal string formado so por digitos */
} Tipo;

typedef struct {
  const ItemDados *item;
  int pai;      /* indice do item superior; -1 se for raiz */
  int eh_grupo;
  Tipo tipo;
  int usos;
} Simbolo;

typedef struct {
  Severidade sev;
  Posicao pos;
  int seq;
  char msg[256];
} Diagnostico;

/* ================================================================== */
/* Estado da analise                                                   */
/* ================================================================== */

static const Programa *programa;
static Simbolo *simbolos;
static int n_simbolos, cap_simbolos;
static Diagnostico *diagnosticos;
static int n_diagnosticos, cap_diagnosticos;

static void *realocar(void *ptr, size_t tamanho) {
  void *novo = realloc(ptr, tamanho);
  if (novo == NULL) {
    fprintf(stderr, "[S] Erro semantico SEVERO: memoria insuficiente\n");
    exit(2);
  }
  return novo;
}

static void reportar(Severidade sev, Posicao pos, const char *formato, ...) {
  if (n_diagnosticos == cap_diagnosticos) {
    cap_diagnosticos = cap_diagnosticos ? cap_diagnosticos * 2 : 64;
    diagnosticos = realocar(diagnosticos, cap_diagnosticos * sizeof *diagnosticos);
  }

  Diagnostico *d = &diagnosticos[n_diagnosticos];
  d->sev = sev;
  d->pos = pos;
  d->seq = n_diagnosticos;
  n_diagnosticos++;

  va_list args;
  va_start(args, formato);
  vsnprintf(d->msg, sizeof d->msg, formato, args);
  va_end(args);
}

/* ================================================================== */
/* Utilitarios                                                         */
/* ================================================================== */

static int mesmo_nome(const char *a, const char *b) {
  while (*a && *b) {
    if (toupper((unsigned char)*a) != toupper((unsigned char)*b)) {
      return 0;
    }
    a++;
    b++;
  }
  return *a == *b;
}

static int eh_filler(const char *nome) {
  return nome[0] == '\0' || mesmo_nome(nome, "FILLER");
}

static const char *nome_categoria(Categoria cat) {
  switch (cat) {
    case CAT_NUMERICA: return "numerico";
    case CAT_ALFABETICA: return "alfabetico";
    case CAT_ALFANUMERICA: return "alfanumerico";
    default: return "?";
  }
}

/* ================================================================== */
/* Tipos de PICTURE e de literais                                      */
/* ================================================================== */

/* Le "(n)" logo depois de pic[i]. Retorna 1 se OK (n em *repeticao e *avanco
 * = caracteres consumidos, incluindo parenteses), 0 se malformado, e define
 * *tem_repeticao. */
static int ler_repeticao(const char *pic, int i, int *repeticao, int *avanco,
                         int *tem_repeticao) {
  *repeticao = 1;
  *avanco = 0;
  *tem_repeticao = 0;

  if (pic[i + 1] != '(') {
    return 1;
  }

  *tem_repeticao = 1;
  int j = i + 2;
  int digitos = 0;
  long valor = 0;

  while (isdigit((unsigned char)pic[j])) {
    valor = valor * 10 + (pic[j] - '0');
    digitos++;
    j++;
    if (digitos > 6) {
      return 0;
    }
  }

  if (digitos == 0 || valor == 0 || pic[j] != ')') {
    return 0;
  }

  *repeticao = (int)valor;
  *avanco = j - i; /* consome '(' digitos ')' */
  return 1;
}

/* Analisa a PICTURE. Retorna 1 se valida (e preenche t); 0 se invalida. */
static int analisar_pic(const char *pic, Posicao pos, Tipo *t) {
  int tem_9 = 0, tem_x = 0, tem_a = 0, visto_v = 0, sinal = 0;
  int nao_suportado = 0;
  char simbolo_nao_suportado = 0;
  int primeiro = 1;

  memset(t, 0, sizeof *t);

  for (int i = 0; pic[i] != '\0'; i++) {
    char c = (char)toupper((unsigned char)pic[i]);
    int repeticao, avanco, tem_repeticao;

    if (c == ' ') {
      continue;
    }

    if (c == 'S') {
      if (!primeiro) {
        reportar(SEV_ERRO, pos, "PICTURE '%s': 'S' so pode aparecer no inicio", pic);
        return 0;
      }
      sinal = 1;
      primeiro = 0;
      continue;
    }
    primeiro = 0;

    if (c == '9' || c == 'X' || c == 'A' || c == 'V') {
      if (!ler_repeticao(pic, i, &repeticao, &avanco, &tem_repeticao)) {
        reportar(SEV_ERRO, pos, "PICTURE '%s': contagem de repeticao '(n)' invalida", pic);
        return 0;
      }
      i += avanco;

      if (c == 'V') {
        if (tem_repeticao) {
          reportar(SEV_ERRO, pos, "PICTURE '%s': 'V' nao aceita repeticao", pic);
          return 0;
        }
        if (visto_v) {
          reportar(SEV_ERRO, pos, "PICTURE '%s': mais de um 'V'", pic);
          return 0;
        }
        visto_v = 1;
        continue;
      }

      t->tamanho += repeticao;
      if (c == '9') {
        tem_9 = 1;
        if (visto_v) {
          t->dig_dec += repeticao;
        } else {
          t->dig_int += repeticao;
        }
      } else if (c == 'X') {
        tem_x = 1;
      } else {
        tem_a = 1;
      }
      continue;
    }

    /* Simbolos de PICTURE editada (Z, B, 0, ., ',', +, -, CR, DB...).
       Tambem ocupam posicoes, inclusive com repeticao, como Z(5). */
    if (!ler_repeticao(pic, i, &repeticao, &avanco, &tem_repeticao)) {
      reportar(SEV_ERRO, pos, "PICTURE '%s': contagem de repeticao '(n)' invalida", pic);
      return 0;
    }
    i += avanco;
    if (c != 'P') { /* P e fator de escala, nao ocupa posicao */
      t->tamanho += repeticao;
    }
    if (!nao_suportado) {
      nao_suportado = 1;
      simbolo_nao_suportado = c;
    }
  }

  if (t->tamanho == 0) {
    reportar(SEV_ERRO, pos, "PICTURE '%s' sem nenhuma posicao (9, X ou A)", pic);
    return 0;
  }

  if (nao_suportado) {
    /* A geracao de codigo formata o valor conforme a PICTURE editada;
       para as regras de tipo, o item e numerico editado (alfanumerico). */
    reportar(SEV_INFO, pos,
             "PICTURE '%s' editada (simbolo '%c'): item numerico editado, usado para exibicao",
             pic, simbolo_nao_suportado);
    t->cat = CAT_ALFANUMERICA;
    t->editado = 1;
    t->dig_int = t->dig_dec = 0;
    return 1;
  }

  if (tem_9 && !tem_x && !tem_a) {
    t->cat = CAT_NUMERICA;
    t->com_sinal = sinal;
    if (t->tamanho > MAX_DIGITOS_NUMERICO) {
      reportar(SEV_AVISO, pos, "PICTURE '%s': item numerico com mais de %d digitos",
               pic, MAX_DIGITOS_NUMERICO);
    }
  } else if (tem_a && !tem_9 && !tem_x) {
    t->cat = CAT_ALFABETICA;
  } else {
    t->cat = CAT_ALFANUMERICA;
  }

  if ((sinal || visto_v) && t->cat != CAT_NUMERICA) {
    reportar(SEV_ERRO, pos, "PICTURE '%s': 'S' e 'V' so sao validos em itens numericos", pic);
    return 0;
  }

  if (t->cat != CAT_NUMERICA) {
    t->dig_int = t->dig_dec = 0;
  }
  return 1;
}

static Tipo tipo_literal_numerico(const char *texto, int *negativo) {
  Tipo t;
  const char *p = texto;
  memset(&t, 0, sizeof t);
  t.cat = CAT_NUMERICA;
  *negativo = 0;

  if (*p == '+' || *p == '-') {
    *negativo = (*p == '-');
    p++;
  }
  while (*p == '0') {
    p++;
  }
  while (isdigit((unsigned char)*p)) {
    t.dig_int++;
    p++;
  }
  if (*p == '.') {
    p++;
    while (isdigit((unsigned char)*p)) {
      t.dig_dec++;
      p++;
    }
  }
  t.tamanho = t.dig_int + t.dig_dec;
  return t;
}

static Tipo tipo_literal_string(const char *texto) {
  Tipo t;
  size_t n = strlen(texto);
  const char *p = texto;
  int so_letras = 1, so_digitos = 1;
  memset(&t, 0, sizeof t);

  if (n >= 2 && (texto[0] == '"' || texto[0] == '\'') && texto[n - 1] == texto[0]) {
    p = texto + 1;
    n -= 2;
  }

  for (size_t i = 0; i < n; i++) {
    unsigned char c = (unsigned char)p[i];
    if (!(isalpha(c) || c == ' ')) {
      so_letras = 0;
    }
    if (!isdigit(c)) {
      so_digitos = 0;
    }
  }

  t.cat = CAT_ALFANUMERICA;
  t.tamanho = (int)n;
  if (n > 0 && so_letras) {
    t.cat = CAT_ALFABETICA;
  }
  if (n > 0 && so_digitos) {
    t.literal_digitos = 1;
  }
  return t;
}

/* ================================================================== */
/* Tabela de simbolos (DATA DIVISION)                                  */
/* ================================================================== */

static int nivel_valido(int nivel) {
  return (nivel >= 1 && nivel <= 49) || nivel == 77 || nivel == 88;
}

/* Reconstroi a hierarquia de grupos a partir dos numeros de nivel */
static void construir_hierarquia(void) {
  int pilha[64];
  int topo = 0;
  int ultimo_dado = -1; /* ultimo item que nao e 88: pai das condicoes */

  for (const ItemDados *it = programa->itens; it != NULL; it = it->proximo) {
    if (n_simbolos == cap_simbolos) {
      cap_simbolos = cap_simbolos ? cap_simbolos * 2 : 32;
      simbolos = realocar(simbolos, cap_simbolos * sizeof *simbolos);
    }

    int idx = n_simbolos++;
    memset(&simbolos[idx], 0, sizeof simbolos[idx]);
    simbolos[idx].item = it;
    simbolos[idx].pai = -1;

    int nivel = it->nivel;

    if (!nivel_valido(nivel)) {
      reportar(SEV_ERRO, it->pos, "nivel %d invalido (permitidos: 01-49, 77 e 88)", nivel);
      continue;
    }

    if (nivel == 1) {
      topo = 0;
      pilha[topo++] = idx;
      ultimo_dado = idx;
    } else if (nivel == 77) {
      topo = 0;
      ultimo_dado = idx;
    } else if (nivel == 88) {
      if (ultimo_dado < 0) {
        reportar(SEV_ERRO, it->pos, "condicao '%s' (nivel 88) sem item de dados anterior", it->nome);
      } else {
        simbolos[idx].pai = ultimo_dado;
      }
    } else {
      while (topo > 0 && simbolos[pilha[topo - 1]].item->nivel >= nivel) {
        topo--;
      }
      if (topo == 0) {
        reportar(SEV_ERRO, it->pos,
                 "item '%s' de nivel %02d sem item de grupo superior (01) ou subordinado a nivel 77",
                 it->nome, nivel);
      } else {
        simbolos[idx].pai = pilha[topo - 1];
        simbolos[simbolos[idx].pai].eh_grupo = 1;
      }
      pilha[topo++] = idx;
      ultimo_dado = idx;
    }
  }
}

/* Regra 2: unicidade. Mesmo nome e mesmo pai (mesmo escopo) = duplicado.
 * Mesmo nome com pais diferentes e permitido, desde que referenciado com OF. */
static void verificar_unicidade(void) {
  for (int j = 0; j < n_simbolos; j++) {
    const ItemDados *b = simbolos[j].item;
    if (eh_filler(b->nome) || !nivel_valido(b->nivel)) {
      continue;
    }
    for (int i = 0; i < j; i++) {
      const ItemDados *a = simbolos[i].item;
      if (eh_filler(a->nome) || !nivel_valido(a->nivel)) {
        continue;
      }
      if (simbolos[i].pai == simbolos[j].pai && mesmo_nome(a->nome, b->nome)) {
        reportar(SEV_ERRO, b->pos,
                 "identificador '%s' duplicado no mesmo escopo (ja declarado na linha %d de %s)",
                 b->nome, origem_linha(a->pos.linha), origem_arquivo(a->pos.linha));
        break;
      }
    }
  }
}

/* Compatibilidade do VALUE (ou valor de condicao 88) com o tipo do item */
static void validar_value(const ItemDados *it, const Tipo *t, const char *rotulo) {
  if (t->cat == CAT_NENHUMA || it->valor == NULL) {
    return;
  }

  if (it->tipo_valor == VALOR_NUMERICO) {
    int negativo;
    Tipo v = tipo_literal_numerico(it->valor, &negativo);

    if (t->cat != CAT_NUMERICA) {
      reportar(SEV_ERRO, it->pos, "%s numerico '%s' em item '%s' %s", rotulo, it->valor,
               it->nome, nome_categoria(t->cat));
      return;
    }
    if (v.dig_int > t->dig_int) {
      reportar(SEV_ERRO, it->pos, "%s '%s' excede a parte inteira da PICTURE do item '%s'",
               rotulo, it->valor, it->nome);
    }
    if (v.dig_dec > t->dig_dec) {
      reportar(SEV_AVISO, it->pos, "%s '%s' sera truncado na parte decimal (item '%s')",
               rotulo, it->valor, it->nome);
    }
    if (negativo && !t->com_sinal) {
      reportar(SEV_AVISO, it->pos, "%s negativo '%s' em item sem sinal (falta 'S' na PICTURE)",
               rotulo, it->valor);
    }
  } else if (it->tipo_valor == VALOR_STRING) {
    Tipo v = tipo_literal_string(it->valor);

    if (t->cat == CAT_NUMERICA) {
      reportar(SEV_ERRO, it->pos, "%s alfanumerico %s em item numerico '%s'", rotulo,
               it->valor, it->nome);
      return;
    }
    if (t->cat == CAT_ALFABETICA && v.cat != CAT_ALFABETICA && v.tamanho > 0) {
      reportar(SEV_ERRO, it->pos,
               "%s %s em item alfabetico '%s': so letras e espacos sao permitidos", rotulo,
               it->valor, it->nome);
    }
    if (t->tamanho > 0 && v.tamanho > t->tamanho) {
      reportar(SEV_AVISO, it->pos, "%s %s sera truncado: item '%s' tem apenas %d posicoes",
               rotulo, it->valor, it->nome, t->tamanho);
    }
  }
}

static void validar_item_elementar_ou_grupo(int idx) {
  Simbolo *s = &simbolos[idx];
  const ItemDados *it = s->item;

  if (s->eh_grupo) {
    s->tipo.cat = CAT_ALFANUMERICA; /* grupos sao tratados como alfanumericos */
    if (it->pic != NULL) {
      reportar(SEV_ERRO, it->pos, "item de grupo '%s' nao pode ter PICTURE", it->nome);
    }
    return;
  }

  if (it->pic == NULL) {
    reportar(SEV_ERRO, it->pos, "item elementar '%s' sem PICTURE", it->nome);
    s->tipo.cat = CAT_NENHUMA;
    return;
  }

  if (!analisar_pic(it->pic, it->pos, &s->tipo)) {
    s->tipo.cat = CAT_NENHUMA;
    return;
  }

  if (it->tipo_valor == VALOR_NENHUM) {
    reportar(SEV_VALUE_AUSENTE, it->pos, "item '%s' sem VALUE (sem valor inicial definido)",
             it->nome);
  } else {
    validar_value(it, &s->tipo, "VALUE");
  }
}

static void validar_condicao_88(int idx) {
  Simbolo *s = &simbolos[idx];
  const ItemDados *it = s->item;

  s->tipo.cat = CAT_NENHUMA;

  if (it->pic != NULL) {
    reportar(SEV_ERRO, it->pos, "condicao '%s' (nivel 88) nao pode ter PICTURE", it->nome);
  }
  if (it->tipo_valor == VALOR_NENHUM) {
    reportar(SEV_ERRO, it->pos, "condicao '%s' (nivel 88) sem VALUE", it->nome);
    return;
  }
  if (s->pai < 0) {
    return;
  }

  Simbolo *pai = &simbolos[s->pai];
  if (pai->eh_grupo) {
    reportar(SEV_ERRO, it->pos, "condicao '%s' deve estar subordinada a um item elementar",
             it->nome);
    return;
  }
  validar_value(it, &pai->tipo, "valor da condicao");
}

static void validar_itens(void) {
  /* Primeiro os itens de dados (88 dependem do tipo do pai) */
  for (int i = 0; i < n_simbolos; i++) {
    if (nivel_valido(simbolos[i].item->nivel) && simbolos[i].item->nivel != 88) {
      validar_item_elementar_ou_grupo(i);
    }
  }
  for (int i = 0; i < n_simbolos; i++) {
    if (simbolos[i].item->nivel == 88) {
      validar_condicao_88(i);
    }
  }
}

/* ================================================================== */
/* Resolucao de referencias (com qualificacao OF)                      */
/* ================================================================== */

static int qualificacao_confere(int idx, const Qualificador *q) {
  int atual = simbolos[idx].pai;

  for (; q != NULL; q = q->proximo) {
    while (atual >= 0 && !mesmo_nome(simbolos[atual].item->nome, q->nome)) {
      atual = simbolos[atual].pai;
    }
    if (atual < 0) {
      return 0;
    }
    atual = simbolos[atual].pai;
  }
  return 1;
}

/* Retorna o indice do simbolo referenciado ou -1 (erro ja reportado) */
static int resolver(const Operando *op) {
  int achados = 0, primeiro = -1, nome_existe = 0;

  for (int i = 0; i < n_simbolos; i++) {
    const ItemDados *it = simbolos[i].item;
    if (!nivel_valido(it->nivel) || eh_filler(it->nome) || !mesmo_nome(it->nome, op->texto)) {
      continue;
    }
    nome_existe = 1;
    if (qualificacao_confere(i, op->qualificadores)) {
      achados++;
      if (primeiro < 0) {
        primeiro = i;
      }
    }
  }

  if (achados == 1) {
    simbolos[primeiro].usos++;
    /* Em A OF B, B tambem e usado (como qualificador). */
    int atual = simbolos[primeiro].pai;
    for (const Qualificador *q = op->qualificadores; q != NULL; q = q->proximo) {
      while (atual >= 0 && !mesmo_nome(simbolos[atual].item->nome, q->nome)) {
        atual = simbolos[atual].pai;
      }
      if (atual < 0) {
        break;
      }
      simbolos[atual].usos++;
      atual = simbolos[atual].pai;
    }
    return primeiro;
  }
  if (achados > 1) {
    reportar(SEV_ERRO, op->pos,
             "referencia ambigua a '%s': existem %d declaracoes; qualifique com OF", op->texto,
             achados);
  } else if (nome_existe) {
    reportar(SEV_ERRO, op->pos, "qualificacao de '%s' nao corresponde a nenhuma declaracao",
             op->texto);
  } else {
    reportar(SEV_ERRO, op->pos, "variavel '%s' nao declarada na DATA DIVISION", op->texto);
  }
  return -1;
}

/* Tipo de um operando de dados. Retorna 0 se ha erro (ja reportado). */
static int tipo_do_operando(const Operando *op, Tipo *t) {
  int negativo;

  switch (op->tipo) {
    case OP_NUM_LIT:
      *t = tipo_literal_numerico(op->texto, &negativo);
      return 1;
    case OP_STR_LIT:
      *t = tipo_literal_string(op->texto);
      return 1;
    case OP_IDENT: {
      int idx = resolver(op);
      if (idx < 0) {
        return 0;
      }
      if (simbolos[idx].item->nivel == 88) {
        reportar(SEV_ERRO, op->pos,
                 "'%s' e um nome de condicao (nivel 88) e nao pode ser usado como dado", op->texto);
        return 0;
      }
      *t = simbolos[idx].tipo;
      return 1;
    }
  }
  return 0;
}

/* ================================================================== */
/* Tabelas de arquivos e paragrafos                                    */
/* ================================================================== */

static int select_existe(const char *nome) {
  for (const Selecao *s = programa->selects; s != NULL; s = s->proximo) {
    if (mesmo_nome(s->nome, nome)) {
      return 1;
    }
  }
  return 0;
}

static int fd_existe(const char *nome) {
  for (const DescritorArquivo *f = programa->fds; f != NULL; f = f->proximo) {
    if (mesmo_nome(f->nome, nome)) {
      return 1;
    }
  }
  return 0;
}

static int paragrafo_existe(const char *nome) {
  for (const Paragrafo *p = programa->paragrafos; p != NULL; p = p->proximo) {
    if (p->nome[0] != '\0' && mesmo_nome(p->nome, nome)) {
      return 1;
    }
  }
  return 0;
}

/* ================================================================== */
/* IDENTIFICATION e ENVIRONMENT / FD                                   */
/* ================================================================== */

static void verificar_identificacao(void) {
  if (programa->nome[0] == '\0') {
    reportar(SEV_ERRO, programa->pos_id, "PROGRAM-ID sem nome de programa");
  }
}

/* Regra 4 (parte declarativa) */
static void verificar_arquivos_declarados(void) {
  for (const Selecao *s = programa->selects; s != NULL; s = s->proximo) {
    if (s->destino == NULL || s->destino[0] == '\0') {
      reportar(SEV_ERRO, s->pos, "SELECT '%s' sem ASSIGN TO", s->nome);
    }
    for (const Selecao *o = programa->selects; o != s; o = o->proximo) {
      if (mesmo_nome(o->nome, s->nome)) {
        reportar(SEV_ERRO, s->pos, "arquivo '%s' declarado mais de uma vez no FILE-CONTROL",
                 s->nome);
        break;
      }
    }
    if (!fd_existe(s->nome)) {
      reportar(SEV_AVISO, s->pos, "arquivo '%s' declarado no FILE-CONTROL sem FD na DATA DIVISION",
               s->nome);
    }
  }

  for (const DescritorArquivo *f = programa->fds; f != NULL; f = f->proximo) {
    for (const DescritorArquivo *o = programa->fds; o != f; o = o->proximo) {
      if (mesmo_nome(o->nome, f->nome)) {
        reportar(SEV_ERRO, f->pos, "FD '%s' declarado mais de uma vez", f->nome);
        break;
      }
    }
    if (!select_existe(f->nome)) {
      reportar(SEV_ERRO, f->pos, "FD '%s' sem SELECT correspondente no FILE-CONTROL", f->nome);
    }
  }
}

/* ================================================================== */
/* PROCEDURE DIVISION                                                  */
/* ================================================================== */

static const char *rotulo_comando(TipoComando tipo) {
  switch (tipo) {
    case CMD_OPEN: return "OPEN";
    case CMD_READ: return "READ";
    case CMD_WRITE: return "WRITE";
    case CMD_CLOSE: return "CLOSE";
    case CMD_REWRITE: return "REWRITE";
    default: return "?";
  }
}

/* Regra 1: compatibilidade de MOVE */
static void verificar_move(const Comando *c, const Operando *origem, const Tipo *src,
                           const Operando *destino, const Tipo *dst) {
  if (src->cat == CAT_NENHUMA || dst->cat == CAT_NENHUMA) {
    return;
  }

  if (dst->cat == CAT_NUMERICA) {
    if (src->cat == CAT_ALFABETICA) {
      reportar(SEV_ERRO, c->pos,
               "MOVE incompativel: dado alfabetico '%s' nao pode ser movido para o item numerico '%s'",
               origem->texto, destino->texto);
    } else if (src->cat == CAT_ALFANUMERICA && !src->literal_digitos) {
      reportar(SEV_AVISO, c->pos,
               "MOVE de dado alfanumerico '%s' para o item numerico '%s': conteudo pode nao ser numerico",
               origem->texto, destino->texto);
    } else if (src->cat == CAT_NUMERICA && src->dig_int > dst->dig_int) {
      reportar(SEV_AVISO, c->pos,
               "MOVE de '%s' para '%s': parte inteira sera truncada (%d digitos para %d)",
               origem->texto, destino->texto, src->dig_int, dst->dig_int);
    }
    return;
  }

  if (dst->cat == CAT_ALFABETICA && src->cat == CAT_NUMERICA) {
    reportar(SEV_AVISO, c->pos, "MOVE de dado numerico '%s' para o item alfabetico '%s'",
             origem->texto, destino->texto);
    return;
  }

  if (src->cat != CAT_NUMERICA && src->tamanho > 0 && dst->tamanho > 0 &&
      src->tamanho > dst->tamanho) {
    reportar(SEV_AVISO, c->pos,
             "MOVE de '%s' (%d posicoes) para '%s' (%d posicoes): dado sera truncado",
             origem->texto, src->tamanho, destino->texto, dst->tamanho);
  }
}

static void analisar_move(const Comando *c) {
  Tipo src;

  if (c->origem == NULL && c->expr != NULL) {
    /* Origem calculada (FUNCTION, LENGTH OF): so os destinos. */
    for (const Operando *d = c->destino; d != NULL; d = d->proximo) {
      if (d->tipo == OP_IDENT) tipo_do_operando(d, &src);
    }
    return;
  }
  if (c->origem == NULL || c->destino == NULL) {
    reportar(SEV_ERRO, c->pos, "MOVE malformado: falta origem ou destino");
    return;
  }

  int src_ok = tipo_do_operando(c->origem, &src);

  for (const Operando *d = c->destino; d != NULL; d = d->proximo) {
    Tipo dst;

    if (d->tipo != OP_IDENT) {
      reportar(SEV_ERRO, d->pos, "destino do MOVE deve ser um identificador, nao um literal");
      continue;
    }
    if (tipo_do_operando(d, &dst) && src_ok) {
      verificar_move(c, c->origem, &src, d, &dst);
    }
  }
}

static void analisar_condicao(const Comando *c) {
  const Condicao *cond = &c->cond;

  if (cond->esq == NULL) {
    reportar(SEV_ERRO, c->pos, "IF sem condicao");
    return;
  }

  if (cond->op == 0) {
    if (cond->esq->tipo != OP_IDENT) {
      reportar(SEV_ERRO, cond->esq->pos, "condicao do IF invalida: esperado nome de condicao (88)");
      return;
    }
    int idx = resolver(cond->esq);
    if (idx >= 0 && simbolos[idx].item->nivel != 88) {
      reportar(SEV_ERRO, cond->esq->pos,
               "'%s' nao e um nome de condicao (nivel 88); falta operador de comparacao",
               cond->esq->texto);
    }
    return;
  }

  Tipo a, b;
  int a_ok = tipo_do_operando(cond->esq, &a);
  int b_ok = cond->dir != NULL ? tipo_do_operando(cond->dir, &b) : 0;

  if (cond->dir == NULL) {
    reportar(SEV_ERRO, c->pos, "IF com operador mas sem segundo operando");
    return;
  }

  if (a_ok && b_ok && a.cat != CAT_NENHUMA && b.cat != CAT_NENHUMA) {
    int a_num = a.cat == CAT_NUMERICA || a.literal_digitos;
    int b_num = b.cat == CAT_NUMERICA || b.literal_digitos;
    if (a_num != b_num) {
      reportar(SEV_AVISO, c->pos, "comparacao entre dado numerico e nao numerico ('%s' %c '%s')",
               cond->esq->texto, cond->op, cond->dir->texto);
    }
  }
}

/* ---- Expressoes e condicoes completas (Expr/Cond) ---- */

/* Operando temporario para reaproveitar resolver/tipo_do_operando. */
static int operando_de(const Expr *e, Operando *op) {
  memset(op, 0, sizeof *op);
  op->pos = e->pos;
  switch (e->tipo) {
    case EX_NUM:
      op->tipo = OP_NUM_LIT;
      op->texto = e->texto;
      return 1;
    case EX_STR:
      op->tipo = OP_STR_LIT;
      op->texto = "\"?\""; /* so o tipo interessa */
      return 1;
    case EX_REF:
      if (e->tamanho_de) return 0;
      op->tipo = OP_IDENT;
      op->texto = e->texto;
      op->qualificadores = e->qualificadores;
      return 1;
    default:
      return 0;
  }
}

static void verificar_expr(const Expr *e);

static void verificar_lista(const Expr *e) {
  for (; e != NULL; e = e->proximo) verificar_expr(e);
}

/* Resolve todos os nomes da expressao (identificadores, subscritos,
   referencias parciais e argumentos de funcoes). */
static void verificar_expr(const Expr *e) {
  if (e == NULL) return;
  switch (e->tipo) {
    case EX_REF: {
      Operando op;
      operando_de(e, &op);
      op.tipo = OP_IDENT;
      op.texto = e->texto;
      op.qualificadores = e->qualificadores;
      resolver(&op);
      verificar_lista(e->indices);
      break;
    }
    case EX_BIN:
      verificar_expr(e->esq);
      verificar_expr(e->dir);
      break;
    case EX_NEG:
      verificar_expr(e->esq);
      break;
    case EX_FUNC:
      verificar_lista(e->args);
      break;
    default:
      break;
  }
  verificar_expr(e->ref_inicio);
  verificar_expr(e->ref_tamanho);
}

static int eh_numerico(const Tipo *t) {
  return t->cat == CAT_NUMERICA || t->literal_digitos;
}

static void verificar_cond(const Cond *c, Posicao pos) {
  if (c == NULL) return;
  switch (c->tipo) {
    case CD_E:
    case CD_OU:
      verificar_cond(c->a, pos);
      verificar_cond(c->b, pos);
      break;
    case CD_NAO:
      verificar_cond(c->a, pos);
      break;
    case CD_CLASSE:
      verificar_expr(c->esq);
      break;
    case CD_NOME: {
      Operando op;
      if (!operando_de(c->esq, &op) || op.tipo != OP_IDENT) {
        reportar(SEV_ERRO, c->pos, "condicao invalida: esperado nome de condicao (88) ou comparacao");
        verificar_expr(c->esq);
        break;
      }
      int idx = resolver(&op);
      if (idx >= 0 && simbolos[idx].item->nivel != 88) {
        reportar(SEV_ERRO, c->pos,
                 "'%s' nao e um nome de condicao (nivel 88); falta operador de comparacao",
                 op.texto);
      }
      verificar_lista(c->esq->indices);
      break;
    }
    case CD_REL: {
      Operando a, b;
      Tipo ta, tb;
      int a_simples = operando_de(c->esq, &a) && c->esq->tipo != EX_FIG;
      int b_simples = operando_de(c->dir, &b) && c->dir->tipo != EX_FIG;
      int a_ok = a_simples ? tipo_do_operando(&a, &ta) : (verificar_expr(c->esq), 0);
      int b_ok = b_simples ? tipo_do_operando(&b, &tb) : (verificar_expr(c->dir), 0);
      if (a_simples) verificar_lista(c->esq->indices);
      if (b_simples) verificar_lista(c->dir->indices);
      if (a_ok && b_ok && ta.cat != CAT_NENHUMA && tb.cat != CAT_NENHUMA &&
          c->esq->ref_inicio == NULL && c->dir->ref_inicio == NULL &&
          eh_numerico(&ta) != eh_numerico(&tb)) {
        reportar(SEV_AVISO, c->pos, "comparacao entre dado numerico e nao numerico ('%s' %s '%s')",
                 c->esq->tipo == EX_STR ? "literal" : c->esq->texto, c->rel,
                 c->dir->tipo == EX_STR ? "literal" : c->dir->texto);
      }
      break;
    }
  }
}

static void verificar_extras(const Comando *c) {
  for (const Verificar *v = c->verificar; v != NULL; v = v->proximo) {
    if (v->expr) verificar_expr(v->expr);
    if (v->cond) verificar_cond(v->cond, c->pos);
  }
}

static const char *rotulo_aritmetico(TipoComando tipo) {
  switch (tipo) {
    case CMD_ADD: return "ADD";
    case CMD_SUBTRACT: return "SUBTRACT";
    case CMD_MULTIPLY: return "MULTIPLY";
    case CMD_DIVIDE: return "DIVIDE";
    case CMD_COMPUTE: return "COMPUTE";
    default: return "?";
  }
}

/* ADD, SUBTRACT, MULTIPLY, DIVIDE e COMPUTE: todos os nomes precisam estar
   declarados; os valores lidos precisam ser numericos; os destinos precisam
   ser itens numericos, ou numericos editados quando recebem o resultado de
   GIVING, REMAINDER ou COMPUTE. */
static void analisar_aritmetica(const Comando *c) {
  const char *instrucao = rotulo_aritmetico(c->tipo);
  int aceita_editado = c->com_giving || c->tipo == CMD_COMPUTE;
  Tipo t;

  for (const Operando *op = c->operandos; op != NULL; op = op->proximo) {
    if (!tipo_do_operando(op, &t) || t.cat == CAT_NENHUMA) {
      continue;
    }
    if (t.cat != CAT_NUMERICA) {
      reportar(SEV_ERRO, op->pos, "%s: operando '%s' nao e numerico (%s)", instrucao,
               op->texto, t.editado ? "numerico editado" : nome_categoria(t.cat));
    }
  }

  if (c->destino == NULL) {
    reportar(SEV_ERRO, c->pos, "%s sem item para receber o resultado", instrucao);
  }
  for (const Operando *d = c->destino; d != NULL; d = d->proximo) {
    if (d->tipo != OP_IDENT) {
      reportar(SEV_ERRO, d->pos, "%s: o resultado deve ir para um identificador, nao para o literal %s",
               instrucao, d->texto);
      continue;
    }
    if (!tipo_do_operando(d, &t) || t.cat == CAT_NENHUMA) {
      continue;
    }
    if (t.cat != CAT_NUMERICA && !(t.editado && aceita_editado)) {
      reportar(SEV_ERRO, d->pos, "%s: item '%s' que recebe o resultado nao e numerico (%s)",
               instrucao, d->texto, t.editado ? "numerico editado" : nome_categoria(t.cat));
    }
  }
}

static void analisar_set(const Comando *c) {
  if (c->opcao != SET_VERDADEIRO) return;
  for (const Expr *e = c->alvos; e != NULL; e = e->proximo) {
    Operando op;
    if (!operando_de(e, &op) || op.tipo != OP_IDENT) continue;
    int idx = resolver(&op);
    if (idx >= 0 && simbolos[idx].item->nivel != 88) {
      reportar(SEV_ERRO, e->pos, "SET '%s' TO TRUE: '%s' nao e um nome de condicao (nivel 88)",
               e->texto, e->texto);
    }
  }
}

static void analisar_comandos(const Comando *c, int *tem_stop_run) {
  for (; c != NULL; c = c->proximo) {
    verificar_extras(c);
    analisar_comandos(c->corpo, tem_stop_run);
    analisar_comandos(c->corpo_nao, tem_stop_run);
    for (const Quando *q = c->quandos; q != NULL; q = q->proximo) {
      analisar_comandos(q->comandos, tem_stop_run);
    }
    switch (c->tipo) {
      case CMD_MOVE:
        analisar_move(c);
        break;

      case CMD_DISPLAY: {
        Tipo t;
        if (c->operandos == NULL) {
          reportar(SEV_ERRO, c->pos, "DISPLAY sem operandos");
        }
        for (const Operando *op = c->operandos; op != NULL; op = op->proximo) {
          tipo_do_operando(op, &t);
        }
        break;
      }

      case CMD_ACCEPT: {
        Tipo t;
        if (c->destino == NULL || c->destino->tipo != OP_IDENT) {
          reportar(SEV_ERRO, c->pos, "ACCEPT exige um identificador como destino");
        } else {
          tipo_do_operando(c->destino, &t);
        }
        break;
      }

      /* Regra 3: destinos de controle */
      case CMD_PERFORM:
      case CMD_GOTO: {
        const char *instrucao = c->tipo == CMD_PERFORM ? "PERFORM" : "GO TO";
        if (c->em_linha) break; /* PERFORM ... END-PERFORM: sem destino */
        if (c->alvo[0] == '\0') {
          reportar(SEV_ERRO, c->pos, "%s sem paragrafo ou secao de destino", instrucao);
        } else if (!paragrafo_existe(c->alvo)) {
          reportar(SEV_ERRO, c->pos,
                   "%s '%s': paragrafo ou secao nao declarado na PROCEDURE DIVISION", instrucao,
                   c->alvo);
        }
        if (c->alvo_ate[0] != '\0' && !paragrafo_existe(c->alvo_ate)) {
          reportar(SEV_ERRO, c->pos,
                   "%s ... THRU '%s': paragrafo ou secao nao declarado na PROCEDURE DIVISION",
                   instrucao, c->alvo_ate);
        }
        break;
      }

      case CMD_IF:
        if (c->condicao == NULL) analisar_condicao(c); /* AST montada a mao */
        analisar_comandos(c->entao, tem_stop_run);
        analisar_comandos(c->senao, tem_stop_run);
        break;

      case CMD_STOP_RUN:
        *tem_stop_run = 1;
        break;

      /* Regra 4: associacao de arquivos */
      case CMD_OPEN:
      case CMD_READ:
      case CMD_WRITE:
      case CMD_REWRITE:
      case CMD_CLOSE:
        if (c->arquivo[0] == '\0') {
          reportar(SEV_ERRO, c->pos, "%s sem nome de arquivo", rotulo_comando(c->tipo));
          break;
        }
        if (!select_existe(c->arquivo)) {
          reportar(SEV_ERRO, c->pos,
                   "%s '%s': arquivo nao declarado no FILE-CONTROL (SELECT)",
                   rotulo_comando(c->tipo), c->arquivo);
        }
        if (!fd_existe(c->arquivo)) {
          reportar(SEV_ERRO, c->pos, "%s '%s': arquivo sem FD na DATA DIVISION",
                   rotulo_comando(c->tipo), c->arquivo);
        }
        break;

      case CMD_ADD:
      case CMD_SUBTRACT:
      case CMD_MULTIPLY:
      case CMD_DIVIDE:
      case CMD_COMPUTE:
        analisar_aritmetica(c);
        break;

      case CMD_SET:
        analisar_set(c);
        break;

      default: /* nomes ja conferidos em verificar_extras */
        break;
    }
  }
}

static void analisar_procedure(void) {
  int tem_stop_run = 0;

  if (programa->paragrafos == NULL) {
    reportar(SEV_ERRO, programa->pos_id, "PROCEDURE DIVISION vazia");
    return;
  }

  for (const Paragrafo *p = programa->paragrafos; p != NULL; p = p->proximo) {
    if (p->nome[0] != '\0') {
      for (const Paragrafo *o = programa->paragrafos; o != p; o = o->proximo) {
        if (mesmo_nome(o->nome, p->nome)) {
          reportar(SEV_ERRO, p->pos, "%s '%s' duplicado (ja declarado na linha %d de %s)",
                   p->eh_secao ? "secao" : "paragrafo", p->nome, origem_linha(o->pos.linha),
                   origem_arquivo(o->pos.linha));
          break;
        }
      }
    }
    analisar_comandos(p->comandos, &tem_stop_run);
  }

  if (!tem_stop_run) {
    reportar(SEV_AVISO, programa->pos_id, "programa sem STOP RUN");
  }
}

static void apontar_nao_utilizados(void) {
  for (int i = 0; i < n_simbolos; i++) {
    const ItemDados *it = simbolos[i].item;
    if (!nivel_valido(it->nivel) || it->nivel == 88 || eh_filler(it->nome)) {
      continue;
    }
    if (simbolos[i].usos == 0) {
      reportar(SEV_INFO, it->pos, "'%s' declarado mas nunca utilizado", it->nome);
    }
  }
}

/* ================================================================== */
/* Saida                                                               */
/* ================================================================== */

static void imprimir_tabela_simbolos(void) {
  printf("\n=== Tabela de Simbolos ===\n");
  printf("%3s %-5s %-30s %-4s %-12s %-4s %-4s %-4s %s\n", "Idx", "Nivel", "Nome", "Pai",
         "Categoria", "Tam", "Int", "Dec", "Usos");
  printf("--- ----- ------------------------------ ---- ------------ ---- ---- ---- ----\n");

  for (int i = 0; i < n_simbolos; i++) {
    const Simbolo *s = &simbolos[i];
    const char *categoria = s->eh_grupo ? "grupo" : (s->item->nivel == 88 ? "condicao" : nome_categoria(s->tipo.cat));
    printf("%3d %5d %-30s %4d %-12s %4d %4d %4d %4d\n", i, s->item->nivel,
           s->item->nome[0] ? s->item->nome : "FILLER", s->pai, categoria, s->tipo.tamanho,
           s->tipo.dig_int, s->tipo.dig_dec, s->usos);
  }
}

static int comparar_diagnosticos(const void *a, const void *b) {
  const Diagnostico *x = a, *y = b;
  if (x->pos.linha != y->pos.linha) return x->pos.linha - y->pos.linha;
  if (x->pos.coluna != y->pos.coluna) return x->pos.coluna - y->pos.coluna;
  return x->seq - y->seq;
}

static ResultadoSemantico emitir_diagnosticos(void) {
  static const char *letras = "IWES";
  static const char *rotulos[] = {"Info semantica", "Aviso semantico", "Erro semantico",
                                  "Erro semantico SEVERO"};
  ResultadoSemantico r = {0, 0, 0, 0};

  qsort(diagnosticos, n_diagnosticos, sizeof *diagnosticos, comparar_diagnosticos);

  for (int i = 0; i < n_diagnosticos; i++) {
    const Diagnostico *d = &diagnosticos[i];

    if (d->pos.linha > 0) {
      fprintf(stderr, "[%c] %s em %s, linha %d, coluna %d: %s\n", letras[d->sev], rotulos[d->sev],
              origem_arquivo(d->pos.linha), origem_linha(d->pos.linha), d->pos.coluna, d->msg);
    } else {
      fprintf(stderr, "[%c] %s: %s\n", letras[d->sev], rotulos[d->sev], d->msg);
    }

    switch (d->sev) {
      case SEV_INFO: r.infos++; break;
      case SEV_AVISO: r.avisos++; break;
      case SEV_ERRO: r.erros++; break;
      case SEV_SEVERO: r.severos++; break;
    }
  }
  return r;
}

/* ================================================================== */
/* Interface publica                                                   */
/* ================================================================== */

ResultadoSemantico analisar_semantica(const Programa *prog, int imprimir_tabela) {
  ResultadoSemantico resultado;
  Posicao sem_posicao = {0, 0};

  programa = prog;
  simbolos = NULL;
  n_simbolos = cap_simbolos = 0;
  diagnosticos = NULL;
  n_diagnosticos = cap_diagnosticos = 0;

  if (prog == NULL) {
    reportar(SEV_SEVERO, sem_posicao, "AST vazia: o parser nao produziu um programa");
  } else {
    verificar_identificacao();
    construir_hierarquia();
    verificar_unicidade();
    validar_itens();
    verificar_arquivos_declarados();
    analisar_procedure();
    apontar_nao_utilizados();

    if (imprimir_tabela) {
      imprimir_tabela_simbolos();
    }
  }

  resultado = emitir_diagnosticos();

  printf("\n=== ANALISE SEMANTICA: %d erro(s), %d severo(s), %d aviso(s), %d info(s) ===\n",
         resultado.erros, resultado.severos, resultado.avisos, resultado.infos);

  free(simbolos);
  free(diagnosticos);
  simbolos = NULL;
  diagnosticos = NULL;
  programa = NULL;
  return resultado;
}

int semantico_houve_erros(ResultadoSemantico resultado) {
  return resultado.erros > 0 || resultado.severos > 0;
}
