/* Secao 5: geracao de codigo C a partir da AST validada.
 *
 * Cada item 01/77 vira um vetor de bytes (os registros de um FD
 * compartilham o mesmo vetor; REDEFINES aponta para a mesma memoria).
 * Os itens elementares sao acessados como Campo {ponteiro, tamanho,
 * atributos}; o runtime (runtime/cobol_rt.c) implementa MOVE, aritmetica
 * decimal, edicao, DISPLAY/ACCEPT, arquivos, STRING, UNSTRING e INSPECT.
 *
 * A PROCEDURE DIVISION vira uma unica funcao executar(de, ate): cada
 * paragrafo e um rotulo, GO TO e goto, e PERFORM chama executar() com a
 * faixa de paragrafos e volta ao fim do ultimo (ate).
 */
#define _GNU_SOURCE
#include "gerador.h"
#include "origem.h"

#include <ctype.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* Estado                                                              */
/* ------------------------------------------------------------------ */

typedef struct {
  const ItemDados *item;
  int pai;
  int eh88;
  int area;          /* indice do vetor de armazenamento */
  long desloc;       /* deslocamento absoluto dentro da area */
  long desloc_rel;   /* deslocamento dentro do pai */
  long tam;          /* tamanho de uma ocorrencia */
  int ocorrencias;   /* OCCURS (0 = sem) */
  int elementar;
  char tipo;         /* X A 9 E G */
  int digitos, escala, sinal;
  char *pic;         /* figura expandida (edicao) */
} No;

typedef struct {
  char nome[TAM_NOME + 8];
  long tam;
  int linkage;       /* LINKAGE SECTION: num modulo, aponta para o argumento */
} Area;

typedef struct {
  const Selecao *sel;
  int area;          /* area do registro (-1 sem FD) */
  int no_registro;   /* primeiro registro 01 */
} ArquivoGerado;

static const Programa *prog;
static const char *nome_fonte;
static No *nos;
static int n_nos;
static Area *areas;
static int n_areas;
static ArquivoGerado *arquivos;
static int n_arquivos;

/* Modulo (subprograma chamado por CALL): sem main, com ponto de entrada
   COB_<PROGRAM-ID>; a LINKAGE SECTION aponta para os argumentos. */
int gerador_modulo;
static char (*chamadas)[TAM_NOME];
static int n_chamadas;

int gerador_total_chamadas(void) { return n_chamadas; }
const char *gerador_chamada(int i) { return chamadas[i]; }

/* Nome C do ponto de entrada de um programa: COB_ + letras e digitos. */
static void nome_de_entrada(const char *programa, char *saida, size_t tamanho) {
  size_t n = (size_t)snprintf(saida, tamanho, "COB_");
  for (const char *s = programa; *s && n + 1 < tamanho; s++)
    saida[n++] = isalnum((unsigned char)*s) ? (char)toupper((unsigned char)*s) : '_';
  saida[n] = '\0';
}

static int area_externa(int a) { return gerador_modulo && areas[a].linkage; }
static int erros, avisos;
static FILE *saida;
static int contador;      /* nomes unicos de temporarios e rotulos */
static int paragrafo_atual;
static int *pilha_perform; /* rotulos de saida dos PERFORM em linha */
static int topo_perform, cap_perform;

/* Paragrafos e secoes na ordem do fonte. */
static const Paragrafo **paragrafos;
static int n_paragrafos;

static void diagnostico(int erro, Posicao pos, const char *formato, ...) {
  va_list args;
  fprintf(stderr, "%s:%d:%d: %s de geracao: ", origem_arquivo(pos.linha), origem_linha(pos.linha), pos.coluna,
          erro ? "erro" : "aviso");
  va_start(args, formato);
  vfprintf(stderr, formato, args);
  va_end(args);
  fputc('\n', stderr);
  if (erro) erros++;
  else avisos++;
}

static void *alocar(size_t n) {
  void *p = calloc(1, n ? n : 1);
  if (!p) {
    fprintf(stderr, "memoria insuficiente\n");
    exit(1);
  }
  return p;
}

static char *formatar(const char *formato, ...) {
  va_list args;
  char *s = NULL;
  va_start(args, formato);
  if (vasprintf(&s, formato, args) < 0) s = NULL;
  va_end(args);
  if (!s) {
    fprintf(stderr, "memoria insuficiente\n");
    exit(1);
  }
  return s;
}

static int recuo = 1;

static void linha(const char *formato, ...) {
  va_list args;
  for (int i = 0; i < recuo; i++) fputs("  ", saida);
  va_start(args, formato);
  vfprintf(saida, formato, args);
  va_end(args);
  fputc('\n', saida);
}

/* Literal C para bytes quaisquer. */
static char *literal_c(const char *s, int n) {
  char *r = alocar((size_t)n * 4 + 3);
  int k = 0;
  r[k++] = '"';
  for (int i = 0; i < n; i++) {
    unsigned char c = (unsigned char)s[i];
    if (c == '"' || c == '\\') {
      r[k++] = '\\';
      r[k++] = (char)c;
    } else if (c >= 32 && c < 127 && c != '?') {
      r[k++] = (char)c;
    } else {
      k += sprintf(r + k, "\\%03o", c);
    }
  }
  r[k++] = '"';
  r[k] = '\0';
  return r;
}

/* ------------------------------------------------------------------ */
/* Layout dos dados                                                    */
/* ------------------------------------------------------------------ */

/* Expande 9(3)V99 em 999V99 (CR/DB ficam como dois simbolos). */
static char *expandir_pic(const char *pic) {
  size_t cap = 64, n = 0;
  char *r = alocar(cap);
  char ultimo = 0;
  for (const char *c = pic; *c; c++) {
    if (*c == '(') {
      long rep = strtol(c + 1, NULL, 10);
      const char *f = strchr(c, ')');
      if (!f) break;
      for (long i = 1; i < rep; i++) {
        if (n + 2 >= cap) r = realloc(r, cap *= 2);
        r[n++] = ultimo;
      }
      c = f;
      continue;
    }
    if (n + 2 >= cap) r = realloc(r, cap *= 2);
    ultimo = (char)toupper((unsigned char)*c);
    r[n++] = ultimo;
  }
  r[n] = '\0';
  return r;
}

static void classificar(No *no) {
  const ItemDados *it = no->item;
  const char *pic = it->pic;
  if (!pic) {
    switch (it->uso) {
      case USO_INDICE: pic = "S9(9)"; break;
      case USO_PONTO_FLUTUANTE: pic = "S9(9)V9(9)"; break;
      case USO_PONTEIRO: pic = "X(8)"; break;
      default: pic = "X"; break;
    }
  }
  char *e = expandir_pic(pic);
  no->pic = e;
  int tem_x = strchr(e, 'X') != NULL, tem_a = strchr(e, 'A') != NULL;
  int edicao = strpbrk(e, "Z*.,+-CDB$0/") != NULL;
  if (tem_x) {
    no->tipo = 'X';
  } else if (tem_a) {
    no->tipo = 'A';
  } else if (edicao) {
    no->tipo = 'E';
  } else {
    no->tipo = '9';
  }
  long tam = 0;
  int depois = 0;
  for (char *c = e; *c; c++) {
    if (*c == 'V') {
      depois = 1;
      continue;
    }
    if (*c == 'S') {
      no->sinal = 1;
      continue;
    }
    if (*c == 'P') continue;
    tam++;
    if (*c == '9') {
      no->digitos++;
      if (depois) no->escala++;
    }
  }
  if (no->tipo == '9' && no->sinal && it->sinal_separado) tam++;
  no->tam = tam;
}

static int pai_de(int i) { return nos[i].pai; }

static void calcular_tamanho(int i);

/* Tamanho de um grupo: filhos em sequencia; REDEFINES sobrepoe. */
static void calcular_grupo(int g) {
  long cur = 0, fim = 0;
  for (int i = g + 1; i < n_nos; i++) {
    if (nos[i].pai != g) {
      /* filhos ficam depois do pai, mas nem todo no seguinte e filho */
      int a = nos[i].pai;
      while (a >= 0 && a != g) a = nos[a].pai;
      if (a != g) break;
      continue;
    }
    if (nos[i].eh88) continue;
    calcular_tamanho(i);
    long ocupa = nos[i].tam * (nos[i].ocorrencias ? nos[i].ocorrencias : 1);
    if (nos[i].item->redefine[0]) {
      long base = cur;
      for (int k = g + 1; k < i; k++) {
        if (nos[k].pai == g && !strcasecmp(nos[k].item->nome, nos[i].item->redefine)) {
          base = nos[k].desloc_rel;
          break;
        }
      }
      nos[i].desloc_rel = base;
    } else {
      nos[i].desloc_rel = cur;
      cur += ocupa;
    }
    if (nos[i].desloc_rel + ocupa > fim) fim = nos[i].desloc_rel + ocupa;
  }
  nos[g].tam = cur > fim ? cur : fim;
}

static void calcular_tamanho(int i) {
  if (nos[i].elementar) {
    classificar(&nos[i]);
  } else {
    nos[i].tipo = 'G';
    calcular_grupo(i);
  }
}

static void posicionar(int i) {
  for (int k = i + 1; k < n_nos; k++) {
    if (nos[k].pai == i && !nos[k].eh88) {
      nos[k].area = nos[i].area;
      nos[k].desloc = nos[i].desloc + nos[k].desloc_rel;
      posicionar(k);
    } else if (nos[k].pai == i) {
      nos[k].area = nos[i].area;
      nos[k].desloc = nos[i].desloc;
    }
  }
}

static int nova_area(const char *nome, long tam) {
  areas = realloc(areas, (n_areas + 1) * sizeof *areas);
  snprintf(areas[n_areas].nome, sizeof areas[n_areas].nome, "%s", nome);
  areas[n_areas].tam = tam;
  areas[n_areas].linkage = 0;
  return n_areas++;
}

static void montar_dados(void) {
  int n = 0;
  for (const ItemDados *it = prog->itens; it; it = it->proximo) n++;
  nos = alocar(sizeof *nos * (n + 1));
  /* Hierarquia pelos numeros de nivel (como na analise semantica). */
  int pilha[64], topo = 0, ultimo_dado = -1;
  for (const ItemDados *it = prog->itens; it; it = it->proximo) {
    int i = n_nos++;
    nos[i].item = it;
    nos[i].pai = -1;
    nos[i].ocorrencias = it->ocorrencias;
    if (it->nivel == 1 || it->nivel == 77) {
      topo = 0;
      if (it->nivel == 1) pilha[topo++] = i;
      ultimo_dado = i;
    } else if (it->nivel == 88) {
      nos[i].eh88 = 1;
      nos[i].pai = ultimo_dado;
    } else {
      while (topo > 0 && nos[pilha[topo - 1]].item->nivel >= it->nivel) topo--;
      nos[i].pai = topo ? pilha[topo - 1] : -1;
      if (topo < 63) pilha[topo++] = i;
      ultimo_dado = i;
    }
  }
  for (int i = 0; i < n_nos; i++) nos[i].elementar = !nos[i].eh88;
  for (int i = 0; i < n_nos; i++) {
    if (nos[i].pai >= 0 && !nos[i].eh88) nos[nos[i].pai].elementar = 0;
  }
  /* Tamanhos e areas das raizes. */
  for (int i = 0; i < n_nos; i++) {
    if (nos[i].pai >= 0 || nos[i].eh88) continue;
    calcular_tamanho(i);
    const ItemDados *it = nos[i].item;
    long ocupa = nos[i].tam * (nos[i].ocorrencias ? nos[i].ocorrencias : 1);
    int area = -1;
    if (it->arquivo[0]) {
      char nome[TAM_NOME + 8];
      snprintf(nome, sizeof nome, "F:%s", it->arquivo);
      for (int a = 0; a < n_areas; a++) if (!strcasecmp(areas[a].nome, nome)) area = a;
      if (area < 0) area = nova_area(nome, 0);
    } else if (it->redefine[0]) {
      for (int k = i - 1; k >= 0; k--) {
        if (nos[k].pai < 0 && !nos[k].eh88 && !strcasecmp(nos[k].item->nome, it->redefine)) {
          area = nos[k].area;
          break;
        }
      }
    }
    if (area < 0) area = nova_area(it->nome, 0);
    if (it->secao == 2) areas[area].linkage = 1;
    if (ocupa > areas[area].tam) areas[area].tam = ocupa;
    nos[i].area = area;
    nos[i].desloc = 0;
    posicionar(i);
  }
}

/* ------------------------------------------------------------------ */
/* Resolucao de nomes                                                  */
/* ------------------------------------------------------------------ */

static int qualificacao_confere(int i, const Qualificador *q) {
  int a = pai_de(i);
  for (; q; q = q->proximo) {
    while (a >= 0 && strcasecmp(nos[a].item->nome, q->nome)) a = pai_de(a);
    if (a < 0) {
      /* qualificacao pelo nome do arquivo (registro OF arquivo) */
      int raiz = i;
      while (pai_de(raiz) >= 0) raiz = pai_de(raiz);
      if (!q->proximo && !strcasecmp(nos[raiz].item->arquivo, q->nome)) return 1;
      return 0;
    }
    a = pai_de(a);
  }
  return 1;
}

static int resolver(const char *nome, const Qualificador *q) {
  for (int i = 0; i < n_nos; i++) {
    if (!strcasecmp(nos[i].item->nome, nome) && qualificacao_confere(i, q)) return i;
  }
  return -1;
}

static char *campo_do_no(int i, const Expr *e);

/* STOP RUN devolve RETURN-CODE quando o programa usa esse registro. */
static const char *codigo_de_saida(void) {
  static char texto[160];
  int i = resolver("RETURN-CODE", NULL);
  if (i < 0) return "0";
  char *c = campo_do_no(i, NULL);
  snprintf(texto, sizeof texto, "(int)rt_inteiro(rt_valor(%s))", c);
  free(c);
  return texto;
}

static int resolver_expr(const Expr *e) {
  int i = resolver(e->texto, e->qualificadores);
  if (i < 0) diagnostico(1, e->pos, "'%s' nao encontrado nos dados", e->texto);
  return i;
}

static int paragrafo(const char *nome) {
  for (int i = 0; i < n_paragrafos; i++) {
    if (!strcasecmp(paragrafos[i]->nome, nome)) return i;
  }
  return -1;
}

/* Ultimo paragrafo de uma secao (ou o proprio paragrafo). */
static int fim_do_alvo(int i) {
  if (i < 0 || !paragrafos[i]->eh_secao) return i;
  int k = i;
  while (k + 1 < n_paragrafos && !paragrafos[k + 1]->eh_secao) k++;
  return k;
}

static int secao_de(int i) {
  while (i > 0 && !paragrafos[i]->eh_secao) i--;
  return i >= 0 && paragrafos[i]->eh_secao ? i : -1;
}

static int arquivo(const char *nome) {
  for (int i = 0; i < n_arquivos; i++) {
    if (!strcasecmp(arquivos[i].sel->nome, nome)) return i;
  }
  return -1;
}

/* ------------------------------------------------------------------ */
/* Expressoes                                                          */
/* ------------------------------------------------------------------ */

static char *gerar_dec(const Expr *e);
static char *gerar_campo(const Expr *e);

static const char *const funcoes_numericas[] = {
  "ABS", "INTEGER", "INTEGER-PART", "MOD", "REM", "MAX", "MIN", "SUM", "MEAN", "RANGE",
  "SQRT", "RANDOM", "FACTORIAL", "LOG", "LOG10", "EXP", "SIN", "COS", "TAN", "ATAN",
  "LENGTH", "NUMVAL", "NUMVAL-C", "ORD", "INTEGER-OF-DATE", "DATE-OF-INTEGER", "SIGN",
  "PI", "E", "ANNUITY", "BYTE-LENGTH", "EXP10", "ASIN", "ACOS"
};

static int funcao_numerica(const char *nome) {
  for (size_t i = 0; i < sizeof funcoes_numericas / sizeof *funcoes_numericas; i++) {
    if (!strcasecmp(nome, funcoes_numericas[i])) return 1;
  }
  return 0;
}

/* Expressao de valor numerico (nao um campo)? */
static int eh_numerica(const Expr *e) {
  switch (e->tipo) {
    case EX_NUM: case EX_BIN: case EX_NEG: return 1;
    case EX_FUNC: return funcao_numerica(e->texto) && !e->ref_inicio;
    case EX_REF: {
      if (e->tamanho_de) return 1;
      if (e->ref_inicio) return 0;
      int i = resolver(e->texto, e->qualificadores);
      return i >= 0 && nos[i].tipo == '9';
    }
    default: return 0;
  }
}

static int eh_zero(const Expr *e) {
  return e->tipo == EX_FIG && e->figurativa == FIG_ZERO;
}

static int linha_de(const Expr *e) { return e->pos.linha; }

/* Campo de um no com os subscritos de e (podem faltar: vale 1). */
static char *campo_do_no(int i, const Expr *e) {
  int dims[16], nd = 0;
  for (int a = i; a >= 0 && nd < 16; a = pai_de(a)) {
    if (nos[a].ocorrencias) dims[nd++] = a;
  }
  /* dims esta do mais interno ao mais externo; subscritos vem do externo. */
  char *desloc = formatar("%ld", nos[i].desloc);
  const Expr *sub = e ? e->indices : NULL;
  for (int k = nd - 1; k >= 0; k--) {
    int d = dims[k];
    char *valor = sub ? gerar_dec(sub) : formatar("RT_DEC(1, 0)");
    char *novo = formatar("%s + (rt_indice(%s, %d, %d) - 1) * %ld", desloc, valor,
                          nos[d].ocorrencias, e ? linha_de(e) : 0, nos[d].tam);
    free(desloc);
    free(valor);
    desloc = novo;
    if (sub) sub = sub->proximo;
  }
  const char *atr = nos[i].tipo == 'G' ? "AT_G" : NULL;
  char buf[32];
  if (!atr) {
    snprintf(buf, sizeof buf, "AT_%d", i);
    atr = buf;
  }
  char *r = formatar("RT_CAMPO(A_%d + %s, %ld, &%s)", nos[i].area, desloc, nos[i].tam, atr);
  free(desloc);
  return r;
}

static char *parcial(char *campo, const Expr *e) {
  if (!e->ref_inicio) return campo;
  char *ini = gerar_dec(e->ref_inicio);
  char *tam = e->ref_tamanho ? gerar_dec(e->ref_tamanho) : formatar("RT_DEC(0, 0)");
  char *r = formatar("rt_parcial(%s, %s, %d, %s, %d)", campo, ini, e->ref_tamanho != NULL, tam,
                     linha_de(e));
  free(campo);
  free(ini);
  free(tam);
  return r;
}

static char *argumento(const Expr *e, int n) {
  const Expr *a = e->args;
  for (int i = 0; a && i < n; i++) a = a->proximo;
  if (!a) {
    diagnostico(1, e->pos, "FUNCTION %s: faltam argumentos", e->texto);
    return formatar("RT_DEC(0, 0)");
  }
  return gerar_dec(a);
}

static int n_args(const Expr *e) {
  int n = 0;
  for (const Expr *a = e->args; a; a = a->proximo) n++;
  return n;
}

static char *lista_dec(const Expr *e) {
  char *r = formatar("(Dec[]){");
  for (const Expr *a = e->args; a; a = a->proximo) {
    char *v = gerar_dec(a);
    char *novo = formatar("%s%s%s", r, v, a->proximo ? ", " : "");
    free(r);
    free(v);
    r = novo;
  }
  char *fim = formatar("%s}", r);
  free(r);
  return fim;
}

static char *funcao_dec(const Expr *e) {
  const char *f = e->texto;
#define IGUAL(x) (!strcasecmp(f, x))
  if (IGUAL("ABS")) {
    char *a = argumento(e, 0);
    return formatar("({ Dec t_ = %s; t_.m < 0 ? rt_negativo(t_) : t_; })", a);
  }
  if (IGUAL("SIGN")) return formatar("({ Dec t_ = %s; RT_DEC(t_.m < 0 ? -1 : t_.m > 0, 0); })", argumento(e, 0));
  if (IGUAL("INTEGER")) return formatar("rt_f_inteiro(%s)", argumento(e, 0));
  if (IGUAL("INTEGER-PART")) return formatar("rt_reduzir(%s, 0)", argumento(e, 0));
  if (IGUAL("MOD")) return formatar("rt_f_mod(%s, %s)", argumento(e, 0), argumento(e, 1));
  if (IGUAL("REM")) return formatar("rt_f_resto(%s, %s)", argumento(e, 0), argumento(e, 1));
  if (IGUAL("MAX") || IGUAL("MIN"))
    return formatar("rt_f_max(%d, %s, %d)", n_args(e), lista_dec(e), IGUAL("MAX"));
  if (IGUAL("SUM")) return formatar("rt_f_soma(%d, %s)", n_args(e), lista_dec(e));
  if (IGUAL("MEAN"))
    return formatar("rt_divide(rt_f_soma(%d, %s), RT_DEC(%d, 0))", n_args(e), lista_dec(e), n_args(e));
  if (IGUAL("RANGE"))
    return formatar("rt_subtrai(rt_f_max(%d, %s, 1), rt_f_max(%d, %s, 0))", n_args(e),
                    lista_dec(e), n_args(e), lista_dec(e));
  if (IGUAL("RANDOM")) {
    if (e->args) return formatar("rt_f_aleatorio(1, %s)", argumento(e, 0));
    return formatar("rt_f_aleatorio(0, RT_DEC(0, 0))");
  }
  if (IGUAL("FACTORIAL")) return formatar("rt_f_fatorial(%s)", argumento(e, 0));
  static const char *const reais[][2] = {
    {"SQRT", "sqrtl"}, {"LOG", "logl"}, {"LOG10", "log10l"}, {"EXP", "expl"},
    {"SIN", "sinl"}, {"COS", "cosl"}, {"TAN", "tanl"}, {"ATAN", "atanl"},
    {"ASIN", "asinl"}, {"ACOS", "acosl"}
  };
  for (size_t i = 0; i < sizeof reais / sizeof *reais; i++) {
    if (IGUAL(reais[i][0])) return formatar("rt_de_ld(%s(rt_para_ld(%s)))", reais[i][1], argumento(e, 0));
  }
  if (IGUAL("EXP10")) return formatar("rt_potencia(RT_DEC(10, 0), %s)", argumento(e, 0));
  if (IGUAL("PI")) return formatar("rt_dec_str(\"3.1415926535897932384626433832795029\")");
  if (IGUAL("E")) return formatar("rt_dec_str(\"2.7182818284590452353602874713526625\")");
  if (IGUAL("ANNUITY")) {
    char *taxa = argumento(e, 0), *n = argumento(e, 1);
    return formatar("({ Dec i_ = %s; Dec n_ = %s; i_.m == 0 ? rt_divide(RT_DEC(1, 0), n_) : "
                    "rt_divide(i_, rt_subtrai(RT_DEC(1, 0), rt_potencia(rt_soma(RT_DEC(1, 0), i_), "
                    "rt_negativo(n_)))); })", taxa, n);
  }
  if (IGUAL("LENGTH") || IGUAL("BYTE-LENGTH")) {
    if (!e->args) return formatar("RT_DEC(0, 0)");
    char *c = gerar_campo(e->args);
    return formatar("RT_DEC((%s).tam, 0)", c);
  }
  if (IGUAL("NUMVAL") || IGUAL("NUMVAL-C")) {
    if (!e->args) return formatar("RT_DEC(0, 0)");
    char *c = gerar_campo(e->args);
    return formatar("({ Campo c_ = rt_texto_de(%s); rt_dec_texto(c_.d, c_.tam); })", c);
  }
  if (IGUAL("ORD")) {
    if (!e->args) return formatar("RT_DEC(0, 0)");
    char *c = gerar_campo(e->args);
    return formatar("RT_DEC((%s).d[0] + 1, 0)", c);
  }
  if (IGUAL("INTEGER-OF-DATE")) return formatar("rt_f_inteiro_da_data(%s)", argumento(e, 0));
  if (IGUAL("DATE-OF-INTEGER")) return formatar("rt_f_data_do_inteiro(%s)", argumento(e, 0));
  diagnostico(1, e->pos, "FUNCTION %s nao suportada na geracao de codigo", f);
  return formatar("RT_DEC(0, 0)");
#undef IGUAL
}

static char *funcao_campo(const Expr *e) {
  const char *f = e->texto;
#define IGUAL(x) (!strcasecmp(f, x))
  char *r;
  if (IGUAL("UPPER-CASE") || IGUAL("LOWER-CASE")) {
    r = formatar("rt_f_maiusculas(rt_texto_de(%s), %d)", e->args ? gerar_campo(e->args) : "RT_LIT(\"\", 0)",
                 IGUAL("UPPER-CASE"));
  } else if (IGUAL("REVERSE")) {
    r = formatar("rt_f_inverter(rt_texto_de(%s))", e->args ? gerar_campo(e->args) : "RT_LIT(\"\", 0)");
  } else if (IGUAL("TRIM")) {
    int modo = 0;
    if (e->args && e->args->proximo && e->args->proximo->tipo == EX_PALAVRA)
      modo = !strcasecmp(e->args->proximo->texto, "LEADING") ? 1 : 2;
    r = formatar("rt_f_aparar(rt_texto_de(%s), %d)", e->args ? gerar_campo(e->args) : "RT_LIT(\"\", 0)", modo);
  } else if (IGUAL("CURRENT-DATE")) {
    r = formatar("rt_f_data_atual()");
  } else if (IGUAL("WHEN-COMPILED")) {
    time_t agora = time(NULL);
    struct tm *t = localtime(&agora);
    char buf[32];
    strftime(buf, sizeof buf, "%Y%m%d%H%M%S00+0000", t);
    r = formatar("RT_LIT(\"%s\", 21)", buf);
  } else if (IGUAL("CHAR")) {
    r = formatar("rt_f_caractere(%s)", argumento(e, 0));
  } else if (IGUAL("CONCATENATE")) {
    char *lista = formatar("(Campo[]){");
    int n = 0;
    for (const Expr *a = e->args; a; a = a->proximo, n++) {
      char *c = gerar_campo(a);
      char *novo = formatar("%srt_texto_de(%s)%s", lista, c, a->proximo ? ", " : "");
      free(lista);
      lista = novo;
    }
    r = formatar("rt_f_concatenar(%d, %s})", n, lista);
  } else if (funcao_numerica(f)) {
    /* numero usado como texto: formatado em um temporario */
    r = formatar("({ Dec v_ = %s; unsigned char *t_ = rt_temporario(48); char b_[48]; "
                 "int n_ = rt_digitos(v_, v_.e, b_, 47); memcpy(t_, b_, n_); RT_LIT(t_, n_); })",
                 funcao_dec(e));
  } else {
    diagnostico(1, e->pos, "FUNCTION %s nao suportada na geracao de codigo", f);
    r = formatar("RT_LIT(\" \", 1)");
  }
  return parcial(r, e);
#undef IGUAL
}

static char *figurativa(const Expr *e) {
  switch (e->figurativa) {
    case FIG_ZERO: return formatar("RT_FIG(\"0\", 1)");
    case FIG_ESPACO: return formatar("RT_FIG(\" \", 1)");
    case FIG_ALTO: return formatar("RT_FIG(\"\\377\", 1)");
    case FIG_BAIXO: case FIG_NULO: return formatar("RT_FIG(\"\\000\", 1)");
    case FIG_ASPAS: return formatar("RT_FIG(\"\\\"\", 1)");
  }
  return formatar("RT_FIG(\" \", 1)");
}

/* Valor como Campo (contexto alfanumerico). */
static char *gerar_campo(const Expr *e) {
  switch (e->tipo) {
    case EX_STR: {
      char *l = literal_c(e->texto, e->tamanho);
      char *r = e->todos ? formatar("RT_FIG(%s, %d)", l, e->tamanho)
                         : formatar("RT_LIT(%s, %d)", l, e->tamanho);
      free(l);
      return r;
    }
    case EX_FIG:
      return figurativa(e);
    case EX_NUM: {
      const char *t = e->texto[0] == '+' ? e->texto + 1 : e->texto;
      char *l = literal_c(t, (int)strlen(t));
      char *r = formatar("RT_LIT(%s, %d)", l, (int)strlen(t));
      free(l);
      return r;
    }
    case EX_REF: {
      if (e->tamanho_de) {
        char *v = gerar_dec(e);
        char *r = formatar("({ Dec v_ = %s; unsigned char *t_ = rt_temporario(48); char b_[48]; "
                           "int n_ = rt_digitos(v_, 0, b_, 47); memcpy(t_, b_, n_); RT_LIT(t_, n_); })", v);
        free(v);
        return r;
      }
      int i = resolver_expr(e);
      if (i < 0) return formatar("RT_LIT(\" \", 1)");
      if (nos[i].eh88) {
        diagnostico(1, e->pos, "'%s' e um nome de condicao, nao um dado", e->texto);
        return formatar("RT_LIT(\" \", 1)");
      }
      return parcial(campo_do_no(i, e), e);
    }
    case EX_FUNC:
      return funcao_campo(e);
    default: {
      char *v = gerar_dec(e);
      char *r = formatar("({ Dec v_ = %s; unsigned char *t_ = rt_temporario(48); char b_[48]; "
                         "int n_ = rt_digitos(v_, v_.e, b_, 47); memcpy(t_, b_, n_); RT_LIT(t_, n_); })", v);
      free(v);
      return r;
    }
  }
}

/* Constante decimal a partir do texto normalizado ("-12.50"). */
static char *constante_dec(const char *texto) {
  int negativo = texto[0] == '-';
  const char *s = texto + (texto[0] == '-' || texto[0] == '+');
  char digitos[64];
  int n = 0, escala = 0, depois = 0;
  for (; *s && n < 60; s++) {
    if (*s == '.' || *s == ',') depois = 1;
    else if (isdigit((unsigned char)*s)) {
      digitos[n++] = *s;
      if (depois) escala++;
    }
  }
  digitos[n] = '\0';
  while (n > 1 && digitos[0] == '0') memmove(digitos, digitos + 1, n--);
  if (n <= 18) return formatar("RT_DEC(%s%sLL, %d)", negativo ? "-" : "", digitos, escala);
  return formatar("rt_dec_str(\"%s\")", texto);
}

static char *gerar_dec(const Expr *e) {
  switch (e->tipo) {
    case EX_NUM:
      return constante_dec(e->texto);
    case EX_FIG:
      return formatar("RT_DEC(0, 0)");
    case EX_STR: {
      char *c = gerar_campo(e);
      char *r = formatar("rt_valor(%s)", c);
      free(c);
      return r;
    }
    case EX_BIN: {
      char *a = gerar_dec(e->esq), *b = gerar_dec(e->dir);
      const char *f = e->op == '+' ? "rt_soma" : e->op == '-' ? "rt_subtrai"
                    : e->op == '*' ? "rt_multiplica" : e->op == '/' ? "rt_divide" : "rt_potencia";
      char *r = formatar("%s(%s, %s)", f, a, b);
      free(a);
      free(b);
      return r;
    }
    case EX_NEG: {
      char *a = gerar_dec(e->esq);
      char *r = formatar("rt_negativo(%s)", a);
      free(a);
      return r;
    }
    case EX_FUNC:
      if (funcao_numerica(e->texto) && !e->ref_inicio) return funcao_dec(e);
      else {
        char *c = funcao_campo(e);
        char *r = formatar("rt_valor(%s)", c);
        free(c);
        return r;
      }
    case EX_REF: {
      if (e->tamanho_de) {
        int i = resolver_expr(e);
        return formatar("RT_DEC(%ld, 0)", i >= 0 ? nos[i].tam : 0L);
      }
      char *c = gerar_campo(e);
      char *r = formatar("rt_valor(%s)", c);
      free(c);
      return r;
    }
    case EX_PALAVRA:
      diagnostico(1, e->pos, "'%s' nao e um valor numerico", e->texto);
      return formatar("RT_DEC(0, 0)");
  }
  return formatar("RT_DEC(0, 0)");
}

/* ------------------------------------------------------------------ */
/* Condicoes                                                           */
/* ------------------------------------------------------------------ */

static const char *operador_c(const char *rel) {
  if (!strcmp(rel, "=")) return "==";
  if (!strcmp(rel, "<>")) return "!=";
  return rel;
}

static char *gerar_relacao(const Expr *a, const char *rel, const Expr *b) {
  const char *op = operador_c(rel);
  int na = eh_numerica(a), nb = eh_numerica(b);
  char *r;
  if ((na && (nb || eh_zero(b))) || (nb && eh_zero(a)) ||
      (na && a->tipo != EX_REF && a->tipo != EX_NUM) ||
      (nb && b->tipo != EX_REF && b->tipo != EX_NUM)) {
    char *x = gerar_dec(a), *y = gerar_dec(b);
    r = formatar("(rt_compara_num(%s, %s) %s 0)", x, y, op);
    free(x);
    free(y);
  } else {
    char *x = gerar_campo(a), *y = gerar_campo(b);
    r = formatar("(rt_compara_alfa(%s, %s) %s 0)", x, y, op);
    free(x);
    free(y);
  }
  return r;
}

/* Teste de um nome de condicao (88): o pai com os subscritos da referencia. */
static char *gerar_88(int i, const Expr *e) {
  int pai = nos[i].pai;
  if (pai < 0) return formatar("0");
  char *c = campo_do_no(pai, e);
  char *r = formatar("C88_%d(%s)", i, c);
  free(c);
  return r;
}

static char *gerar_cond(const Cond *c) {
  switch (c->tipo) {
    case CD_E:
    case CD_OU: {
      char *a = gerar_cond(c->a), *b = gerar_cond(c->b);
      char *r = formatar("(%s %s %s)", a, c->tipo == CD_E ? "&&" : "||", b);
      free(a);
      free(b);
      return r;
    }
    case CD_NAO: {
      char *a = gerar_cond(c->a);
      char *r = formatar("(!%s)", a);
      free(a);
      return r;
    }
    case CD_REL:
      return gerar_relacao(c->esq, c->rel, c->dir);
    case CD_CLASSE: {
      char *x = gerar_campo(c->esq);
      char *r = formatar("rt_classe(%s, \"%s\")", x, c->classe);
      free(x);
      return r;
    }
    case CD_NOME: {
      if (c->esq->tipo == EX_REF) {
        int i = resolver_expr(c->esq);
        if (i >= 0 && nos[i].eh88) return gerar_88(i, c->esq);
      }
      diagnostico(1, c->pos, "condicao invalida: esperado nome de condicao (88)");
      return formatar("0");
    }
  }
  return formatar("0");
}

/* ------------------------------------------------------------------ */
/* Comandos                                                            */
/* ------------------------------------------------------------------ */

static void gerar_comandos(const Comando *c, int topo);

static void mover(const Expr *destino, const Expr *origem) {
  char *d = gerar_campo(destino);
  if (eh_numerica(origem) && origem->tipo != EX_REF) {
    char *v = gerar_dec(origem);
    linha("rt_guardar(%s, %s, 0, 0);", d, v);
    free(v);
  } else if (origem->tipo == EX_REF && origem->tamanho_de) {
    char *v = gerar_dec(origem);
    linha("rt_guardar(%s, %s, 0, 0);", d, v);
    free(v);
  } else {
    char *s = gerar_campo(origem);
    linha("rt_mover(%s, %s);", d, s);
    free(s);
  }
  free(d);
}

static void bloco(const Comando *c) {
  recuo++;
  gerar_comandos(c, 0);
  recuo--;
}

/* Corpo de um PERFORM: comandos em linha ou chamada da faixa. */
static void corpo_perform(const Comando *c) {
  if (c->em_linha) {
    gerar_comandos(c->corpo, 0);
    return;
  }
  int de = paragrafo(c->alvo);
  int ate = c->alvo_ate[0] ? fim_do_alvo(paragrafo(c->alvo_ate)) : fim_do_alvo(de);
  if (de < 0 || ate < 0) {
    diagnostico(1, c->pos, "PERFORM: paragrafo '%s' nao encontrado", c->alvo);
    return;
  }
  linha("executar(%d, %d);", de, ate);
}

static void somar_variacao(const Variacao *v) {
  char *c = gerar_campo(v->var), *a = gerar_dec(v->var), *p = gerar_dec(v->passo);
  linha("rt_guardar(%s, rt_soma(%s, %s), 0, 0);", c, a, p);
  free(c);
  free(a);
  free(p);
}

static void laco_variacao(const Comando *c, const Variacao *v) {
  mover(v->var, v->de);
  char *cond = gerar_cond(v->ate);
  if (c->teste_depois && !v->proximo) {
    linha("do {");
  } else {
    linha("while (!%s) {", cond);
  }
  recuo++;
  if (v->proximo) laco_variacao(c, v->proximo);
  else corpo_perform(c);
  somar_variacao(v);
  recuo--;
  if (c->teste_depois && !v->proximo) linha("} while (!%s);", cond);
  else linha("}");
  free(cond);
}

static void perform(const Comando *c) {
  int saida_id = ++contador;
  if (c->em_linha) {
    if (topo_perform == cap_perform) {
      cap_perform = cap_perform ? cap_perform * 2 : 16;
      pilha_perform = realloc(pilha_perform, cap_perform * sizeof *pilha_perform);
    }
    pilha_perform[topo_perform++] = saida_id;
  }
  linha("{");
  recuo++;
  if (c->variacoes) {
    laco_variacao(c, c->variacoes);
  } else if (c->condicao) {
    char *cond = gerar_cond(c->condicao);
    linha(c->teste_depois ? "do {" : "while (!%s) {", cond);
    recuo++;
    corpo_perform(c);
    recuo--;
    if (c->teste_depois) linha("} while (!%s);", cond);
    else linha("}");
    free(cond);
  } else if (c->expr) {
    char *n = gerar_dec(c->expr);
    linha("long long n%d_ = rt_inteiro(%s);", saida_id, n);
    linha("for (long long i%d_ = 0; i%d_ < n%d_; i%d_++) {", saida_id, saida_id, saida_id, saida_id);
    recuo++;
    corpo_perform(c);
    recuo--;
    linha("}");
    free(n);
  } else {
    corpo_perform(c);
  }
  recuo--;
  linha("}");
  if (c->em_linha) {
    topo_perform--;
    linha("XP%d: ;", saida_id);
  }
}

/* Destino aritmetico: guarda e acumula SIZE ERROR em e_. */
static void guardar(const Expr *alvo, const char *valor, int checar) {
  char *c = gerar_campo(alvo);
  linha("if (!rt_erro_calculo) e_ |= rt_guardar(%s, %s, %d, %d);", c, valor, alvo->arredondar,
        checar);
  free(c);
}

static char *soma_lista(const Expr *e) {
  char *r = NULL;
  for (; e; e = e->proximo) {
    char *v = gerar_dec(e);
    if (!r) {
      r = v;
    } else {
      char *novo = formatar("rt_soma(%s, %s)", r, v);
      free(r);
      free(v);
      r = novo;
    }
  }
  return r ? r : formatar("RT_DEC(0, 0)");
}

static void tamanho_erro(const Comando *c) {
  if (c->corpo || c->corpo_nao) {
    linha("if (e_ || rt_erro_calculo) {");
    bloco(c->corpo);
    linha("} else {");
    bloco(c->corpo_nao);
    linha("}");
  }
}

static void aritmetica(const Comando *c) {
  int checar = c->corpo || c->corpo_nao;
  linha("{");
  recuo++;
  linha("int e_ = 0;");
  linha("(void)e_;");
  linha("rt_erro_calculo = 0;");
  if (c->tipo == CMD_COMPUTE) {
    char *v = gerar_dec(c->expr);
    linha("Dec r_ = %s;", v);
    free(v);
    for (const Expr *a = c->alvos; a; a = a->proximo) guardar(a, "r_", checar);
  } else if (c->tipo == CMD_ADD || c->tipo == CMD_SUBTRACT) {
    char *s = soma_lista(c->lidos);
    linha("Dec s_ = %s;", s);
    free(s);
    if (c->com_giving) {
      char *o = soma_lista(c->expr);
      if (c->tipo == CMD_ADD) linha("Dec r_ = rt_soma(s_, %s);", o);
      else linha("Dec r_ = rt_subtrai(%s, s_);", o);
      free(o);
      for (const Expr *a = c->alvos; a; a = a->proximo) guardar(a, "r_", checar);
    } else {
      for (const Expr *a = c->alvos; a; a = a->proximo) {
        char *v = gerar_dec(a);
        char *r = formatar("%s(%s, s_)", c->tipo == CMD_ADD ? "rt_soma" : "rt_subtrai", v);
        guardar(a, r, checar);
        free(v);
        free(r);
      }
    }
  } else {
    char *a = gerar_dec(c->lidos);
    linha("Dec a_ = %s;", a);
    free(a);
    if (c->com_giving) {
      char *b = c->expr ? gerar_dec(c->expr) : formatar("RT_DEC(1, 0)");
      linha("Dec b_ = %s;", b);
      free(b);
      if (c->tipo == CMD_MULTIPLY) linha("Dec r_ = rt_multiplica(a_, b_);");
      else if (c->opcao == 1) linha("Dec r_ = rt_divide(b_, a_);");   /* a INTO b GIVING */
      else linha("Dec r_ = rt_divide(a_, b_);");                       /* a BY b GIVING   */
      for (const Expr *x = c->alvos; x; x = x->proximo) guardar(x, "r_", checar);
      if (c->resto && c->alvos) {
        int alvo = resolver(c->alvos->texto, c->alvos->qualificadores);
        int escala = alvo >= 0 && nos[alvo].tipo == '9' ? nos[alvo].escala : 0;
        const char *dividendo = c->opcao == 1 ? "b_" : "a_";
        const char *divisor = c->opcao == 1 ? "a_" : "b_";
        char *v = formatar("rt_subtrai(%s, rt_multiplica(rt_escala(r_, %d, %d), %s))", dividendo,
                           escala, c->alvos->arredondar, divisor);
        guardar(c->resto, v, checar);
        free(v);
      }
    } else {
      for (const Expr *x = c->alvos; x; x = x->proximo) {
        char *v = gerar_dec(x);
        char *r = c->tipo == CMD_MULTIPLY ? formatar("rt_multiplica(a_, %s)", v)
                                          : formatar("rt_divide(%s, a_)", v);
        guardar(x, r, checar);
        free(v);
        free(r);
      }
    }
  }
  tamanho_erro(c);
  recuo--;
  linha("}");
}

/* Filhos diretos (sem 88) do grupo i. */
static int proximo_filho(int g, int depois_de) {
  for (int k = depois_de + 1; k < n_nos; k++) {
    if (nos[k].pai == g && !nos[k].eh88) return k;
  }
  return -1;
}

/* MOVE/ADD/SUBTRACT CORRESPONDING (sem subscritos). */
static void correspondentes(int origem, int destino, int operacao, const Comando *c) {
  for (int s = proximo_filho(origem, origem); s >= 0; s = proximo_filho(origem, s)) {
    const char *nome = nos[s].item->nome;
    if (!nome[0] || !strcasecmp(nome, "FILLER") || nos[s].item->redefine[0] || nos[s].ocorrencias)
      continue;
    for (int d = proximo_filho(destino, destino); d >= 0; d = proximo_filho(destino, d)) {
      if (strcasecmp(nos[d].item->nome, nome) || nos[d].item->redefine[0] || nos[d].ocorrencias)
        continue;
      if (!nos[s].elementar && !nos[d].elementar) {
        correspondentes(s, d, operacao, c);
      } else if (nos[s].elementar && nos[d].elementar) {
        char *cs = campo_do_no(s, NULL), *cd = campo_do_no(d, NULL);
        if (operacao == 0) linha("rt_mover(%s, %s);", cd, cs);
        else linha("rt_guardar(%s, %s(rt_valor(%s), rt_valor(%s)), 0, 0);", cd,
                   operacao == 1 ? "rt_soma" : "rt_subtrai", cd, cs);
        free(cs);
        free(cd);
      }
      break;
    }
  }
}

/* INITIALIZE: lacos sobre as ocorrencias e um comando por item elementar. */
static int n_laco;

static void inicializar_no(int i, const char *desloc, const Comando *c, int raiz) {
  const ItemDados *it = nos[i].item;
  if (nos[i].eh88) return;
  if (i != raiz && (it->redefine[0] || !strcasecmp(it->nome, "FILLER") || !it->nome[0])) return;
  int lacos = 0;
  char *base = formatar("%s", desloc);
  if (nos[i].ocorrencias && i != raiz) {
    int id = ++n_laco;
    linha("for (long k%d_ = 0; k%d_ < %d; k%d_++) {", id, id, nos[i].ocorrencias, id);
    recuo++;
    lacos = 1;
    char *novo = formatar("%s + k%d_ * %ld", base, id, nos[i].tam);
    free(base);
    base = novo;
  }
  if (nos[i].elementar) {
    char atr[32];
    snprintf(atr, sizeof atr, "AT_%d", i);
    char *campo = formatar("RT_CAMPO(A_%d + %s, %ld, &%s)", nos[i].area, base, nos[i].tam, atr);
    const char *categoria = nos[i].tipo == '9' ? "NUMERIC" : nos[i].tipo == 'E' ? "NUMERIC-EDITED"
                          : nos[i].tipo == 'A' ? "ALPHABETIC" : "ALPHANUMERIC";
    if (c->substituicoes) {
      for (const Expr *s = c->substituicoes; s; s = s->proximo) {
        if (!strcasecmp(s->texto, categoria)) {
          if (eh_numerica(s->esq)) {
            char *v = gerar_dec(s->esq);
            linha("rt_guardar(%s, %s, 0, 0);", campo, v);
            free(v);
          } else {
            char *v = gerar_campo(s->esq);
            linha("rt_mover(%s, %s);", campo, v);
            free(v);
          }
        }
      }
    } else {
      linha("rt_limpar(%s);", campo);
    }
    free(campo);
  } else {
    for (int k = proximo_filho(i, i); k >= 0; k = proximo_filho(i, k)) {
      char *d = formatar("%s + %ld", base, nos[k].desloc - nos[i].desloc);
      inicializar_no(k, d, c, raiz);
      free(d);
    }
  }
  free(base);
  if (lacos) {
    recuo--;
    linha("}");
  }
}

static void initialize(const Comando *c) {
  for (const Expr *a = c->alvos; a; a = a->proximo) {
    int i = resolver_expr(a);
    if (i < 0) continue;
    /* Deslocamento da referencia (com subscritos) menos o do no. */
    char *campo = gerar_campo(a);
    linha("{");
    recuo++;
    linha("Campo b_ = %s;", campo);
    free(campo);
    char *desloc = formatar("(b_.d - A_%d) - %ld", nos[i].area, nos[i].desloc);
    char *base = formatar("%s + %ld", desloc, nos[i].desloc);
    inicializar_no(i, base, c, i);
    free(desloc);
    free(base);
    recuo--;
    linha("}");
  }
}

static void set(const Comando *c) {
  for (const Expr *a = c->alvos; a; a = a->proximo) {
    if (c->opcao == SET_VERDADEIRO) {
      int i = resolver_expr(a);
      if (i < 0) continue;
      if (!nos[i].eh88 || !nos[i].item->valores) {
        diagnostico(1, a->pos, "SET %s TO TRUE: '%s' nao e um nome de condicao", a->texto, a->texto);
        continue;
      }
      char *pai = campo_do_no(nos[i].pai, a);
      const Expr *v = nos[i].item->valores->de;
      if (eh_numerica(v)) {
        char *x = gerar_dec(v);
        linha("rt_guardar(%s, %s, 0, 0);", pai, x);
        free(x);
      } else {
        char *x = gerar_campo(v);
        linha("rt_mover(%s, %s);", pai, x);
        free(x);
      }
      free(pai);
    } else if (c->opcao == SET_PARA) {
      if (c->expr->tipo == EX_PALAVRA) {
        diagnostico(0, c->pos, "SET ... TO %s ignorado", c->expr->texto);
        continue;
      }
      mover(a, c->expr);
    } else {
      char *x = gerar_campo(a), *v = gerar_dec(a), *p = gerar_dec(c->expr);
      linha("rt_guardar(%s, %s(%s, %s), 0, 0);", x, c->opcao == SET_SOMAR ? "rt_soma" : "rt_subtrai",
            v, p);
      free(x);
      free(v);
      free(p);
    }
  }
}

/* Condicao de um par sujeito/objeto do EVALUATE. */
static char *objeto_evaluate(const Objeto *s, const Objeto *o) {
  char *r;
  if (!o || o->tipo == OBJ_QUALQUER) return formatar("1");
  if (s->tipo == OBJ_VERDADE || s->tipo == OBJ_FALSO) {
    if (o->tipo == OBJ_COND) {
      r = gerar_cond(o->cond);
    } else if (o->tipo == OBJ_VERDADE) {
      r = formatar("1");
    } else if (o->tipo == OBJ_FALSO) {
      r = formatar("0");
    } else {
      /* WHEN nome-de-condicao */
      int i = o->de->tipo == EX_REF ? resolver(o->de->texto, o->de->qualificadores) : -1;
      if (i >= 0 && nos[i].eh88) {
        r = gerar_88(i, o->de);
      } else {
        diagnostico(1, o->de->pos, "EVALUATE TRUE: WHEN espera uma condicao");
        r = formatar("0");
      }
    }
    if (s->tipo == OBJ_FALSO) {
      char *n = formatar("(!%s)", r);
      free(r);
      r = n;
    }
  } else if (s->tipo == OBJ_COND) {
    char *cs = gerar_cond(s->cond);
    if (o->tipo == OBJ_VERDADE) r = cs;
    else if (o->tipo == OBJ_FALSO) r = formatar("(!%s)", cs);
    else {
      diagnostico(1, s->cond->pos, "EVALUATE: objeto incompativel com o sujeito (condicao)");
      r = formatar("0");
    }
  } else {
    /* sujeito valor */
    if (o->tipo == OBJ_VALOR && o->ate) {
      char *a = gerar_relacao(s->de, ">=", o->de), *b = gerar_relacao(s->de, "<=", o->ate);
      r = formatar("(%s && %s)", a, b);
      free(a);
      free(b);
    } else if (o->tipo == OBJ_VALOR) {
      r = gerar_relacao(s->de, "=", o->de);
    } else if (o->tipo == OBJ_COND) {
      r = gerar_cond(o->cond);
    } else {
      diagnostico(1, (Posicao){0, 0}, "EVALUATE: TRUE/FALSE com sujeito que nao e condicao");
      r = formatar("0");
    }
  }
  if (o->negado) {
    char *n = formatar("(!%s)", r);
    free(r);
    r = n;
  }
  return r;
}

static void evaluate(const Comando *c) {
  int primeiro = 1;
  char *acumulada = NULL;
  for (const Quando *q = c->quandos; q; q = q->proximo) {
    char *cond;
    if (q->outro) {
      cond = formatar("1");
    } else {
      cond = formatar("1");
      const Objeto *o = q->objetos;
      for (const Objeto *s = c->sujeitos; s; s = s->proximo) {
        char *par = objeto_evaluate(s, o);
        char *novo = formatar("%s && %s", cond, par);
        free(cond);
        free(par);
        cond = novo;
        if (o) o = o->proximo;
      }
    }
    if (acumulada) {
      char *novo = formatar("(%s) || (%s)", acumulada, cond);
      free(acumulada);
      free(cond);
      cond = novo;
      acumulada = NULL;
    }
    if (!q->comandos && q->proximo) { /* WHEN sem comandos: junta com o seguinte */
      acumulada = cond;
      continue;
    }
    if (q->outro) linha(primeiro ? "{" : "} else {");
    else linha(primeiro ? "if (%s) {" : "} else if (%s) {", cond);
    free(cond);
    bloco(q->comandos);
    primeiro = 0;
  }
  if (!primeiro) linha("}");
}

static void search(const Comando *c) {
  int tabela = resolver_expr(c->expr);
  if (tabela < 0) return;
  int indice = -1;
  if (nos[tabela].item->indexado_por[0]) indice = resolver(nos[tabela].item->indexado_por, NULL);
  if (indice < 0 && c->ponteiro) indice = resolver_expr(c->ponteiro);
  if (indice < 0) {
    diagnostico(1, c->pos, "SEARCH: a tabela '%s' nao tem INDEXED BY nem VARYING", c->expr->texto);
    return;
  }
  char *idx = campo_do_no(indice, NULL);
  int id = ++contador;
  linha("{");
  recuo++;
  if (c->opcao == 1) linha("rt_guardar(%s, RT_DEC(1, 0), 0, 0);", idx); /* SEARCH ALL */
  linha("for (;;) {");
  recuo++;
  linha("long long i%d_ = rt_inteiro(rt_valor(%s));", id, idx);
  linha("if (i%d_ < 1 || i%d_ > %d) {", id, id, nos[tabela].ocorrencias);
  bloco(c->corpo);
  linha("  break;");
  linha("}");
  int primeiro = 1;
  for (const Quando *q = c->quandos; q; q = q->proximo) {
    char *cond = gerar_cond(q->objetos->cond);
    linha(primeiro ? "if (%s) {" : "} else if (%s) {", cond);
    free(cond);
    bloco(q->comandos);
    linha("  break;");
    primeiro = 0;
  }
  if (!primeiro) linha("}");
  if (c->ponteiro && resolver_expr(c->ponteiro) != indice) {
    char *v = gerar_campo(c->ponteiro), *vv = gerar_dec(c->ponteiro);
    linha("rt_guardar(%s, rt_soma(%s, RT_DEC(1, 0)), 0, 0);", v, vv);
    free(v);
    free(vv);
  }
  linha("rt_guardar(%s, RT_DEC(i%d_ + 1, 0), 0, 0);", idx, id);
  recuo--;
  linha("}");
  recuo--;
  linha("}");
  free(idx);
}

static void string(const Comando *c) {
  int n = 0;
  char *valores = formatar(""), *delims = formatar("");
  for (const ParteString *p = c->partes; p; p = p->proximo, n++) {
    char *v = gerar_campo(p->valor);
    char *d = p->delimitador ? gerar_campo(p->delimitador) : formatar("RT_LIT(\"\", 0)");
    char *nv = formatar("%s%s%s", valores, n ? ", " : "", v);
    char *nd = formatar("%s%s%s", delims, n ? ", " : "", d);
    free(valores);
    free(delims);
    free(v);
    free(d);
    valores = nv;
    delims = nd;
  }
  char *alvo = gerar_campo(c->alvos);
  linha("{");
  recuo++;
  linha("Campo v_[] = {%s};", valores);
  linha("Campo d_[] = {%s};", delims);
  if (c->ponteiro) {
    char *p = gerar_campo(c->ponteiro);
    linha("Campo p_ = %s;", p);
    free(p);
  }
  linha("int e_ = rt_string(%s, %s, %d, v_, d_, %d);", alvo, c->ponteiro ? "&p_" : "NULL", n,
        c->pos.linha);
  linha("(void)e_;");
  free(alvo);
  free(valores);
  free(delims);
  if (c->corpo || c->corpo_nao) {
    linha("if (e_) {");
    bloco(c->corpo);
    linha("} else {");
    bloco(c->corpo_nao);
    linha("}");
  }
  recuo--;
  linha("}");
}

static void unstring(const Comando *c) {
  linha("{");
  recuo++;
  int nd = 0, na = 0;
  char *delims = formatar(""), *todos = formatar("");
  for (const Expr *d = c->delimitadores; d; d = d->proximo, nd++) {
    char *v;
    if (d->tipo == EX_STR || d->tipo == EX_FIG) {
      Expr copia = *d;
      copia.todos = 0;
      v = gerar_campo(&copia);
    } else {
      v = gerar_campo(d);
    }
    char *n1 = formatar("%s%s%s", delims, nd ? ", " : "", v);
    char *n2 = formatar("%s%s%d", todos, nd ? ", " : "", d->todos);
    free(delims);
    free(todos);
    free(v);
    delims = n1;
    todos = n2;
  }
  char *alvos = formatar(""), *dem = formatar(""), *cont = formatar("");
  for (const AlvoUnstring *a = c->alvos_unstring; a; a = a->proximo, na++) {
    char *v = gerar_campo(a->alvo);
    char *na1 = formatar("%s%s%s", alvos, na ? ", " : "", v);
    free(alvos);
    free(v);
    alvos = na1;
    if (a->delimitador_em) {
      char *x = gerar_campo(a->delimitador_em);
      linha("Campo de%d_ = %s;", na, x);
      free(x);
    }
    if (a->contador) {
      char *x = gerar_campo(a->contador);
      linha("Campo co%d_ = %s;", na, x);
      free(x);
    }
    char *nd1 = a->delimitador_em ? formatar("%s%s&de%d_", dem, na ? ", " : "", na)
                                  : formatar("%s%sNULL", dem, na ? ", " : "");
    char *nc1 = a->contador ? formatar("%s%s&co%d_", cont, na ? ", " : "", na)
                            : formatar("%s%sNULL", cont, na ? ", " : "");
    free(dem);
    free(cont);
    dem = nd1;
    cont = nc1;
  }
  linha("Campo d_[] = {%s RT_LIT(\"\", 0)};", nd ? formatar("%s,", delims) : "");
  linha("int t_[] = {%s 0};", nd ? formatar("%s,", todos) : "");
  linha("Campo a_[] = {%s};", alvos);
  linha("Campo *de_[] = {%s};", dem);
  linha("Campo *co_[] = {%s};", cont);
  if (c->ponteiro) {
    char *p = gerar_campo(c->ponteiro);
    linha("Campo p_ = %s;", p);
    free(p);
  }
  if (c->contador) {
    char *p = gerar_campo(c->contador);
    linha("Campo n_ = %s;", p);
    free(p);
  }
  char *origem = gerar_campo(c->expr);
  linha("int e_ = rt_unstring(%s, %d, d_, t_, %d, a_, de_, co_, %s, %s);", origem, nd, na,
        c->ponteiro ? "&p_" : "NULL", c->contador ? "&n_" : "NULL");
  linha("(void)e_;");
  free(origem);
  if (c->corpo || c->corpo_nao) {
    linha("if (e_) {");
    bloco(c->corpo);
    linha("} else {");
    bloco(c->corpo_nao);
    linha("}");
  }
  recuo--;
  linha("}");
}

static const char *const tipos_inspecao[] = {"RT_CARACTERES", "RT_TODOS", "RT_INICIAIS", "RT_PRIMEIRO"};

static void inspecoes(const Comando *c, const char *alvo, int contar) {
  int n = 0;
  for (const ItemInspect *it = c->inspecoes; it; it = it->proximo) {
    if ((it->contador != NULL) != contar) continue;
    if (contar) {
      char *x = gerar_campo(it->contador);
      linha("Campo c%d_ = %s;", n, x);
      free(x);
    }
    char *v = it->valor ? gerar_campo(it->valor) : formatar("RT_LIT(\"\", 0)");
    char *p = it->por ? gerar_campo(it->por) : formatar("RT_LIT(\"\", 0)");
    char *l = it->limite_valor ? gerar_campo(it->limite_valor) : formatar("RT_LIT(\"\", 0)");
    char *cont = contar ? formatar("&c%d_", n) : formatar("NULL");
    linha("RtInspecao i%d_ = {%s, %s, %d, %s, %d, %s, %d, %s};", n, tipos_inspecao[it->tipo],
          cont, it->valor != NULL, v, it->por != NULL, p, it->limite, l);
    free(v);
    free(p);
    free(l);
    free(cont);
    n++;
  }
  if (!n) return;
  char *lista = formatar("");
  for (int i = 0; i < n; i++) {
    char *novo = formatar("%s%si%d_", lista, i ? ", " : "", i);
    free(lista);
    lista = novo;
  }
  linha("{ RtInspecao l_[] = {%s}; rt_inspect(%s, %d, l_); }", lista, alvo, n);
  free(lista);
}

static void inspect(const Comando *c) {
  char *alvo = gerar_campo(c->expr);
  linha("{");
  recuo++;
  linha("Campo a_ = %s;", alvo);
  free(alvo);
  if (c->conversao_de) {
    char *de = gerar_campo(c->conversao_de), *para = gerar_campo(c->conversao_para);
    char *l = c->conversao_limite_valor ? gerar_campo(c->conversao_limite_valor)
                                        : formatar("RT_LIT(\"\", 0)");
    linha("rt_converter(a_, %s, %s, %d, %s);", de, para, c->conversao_limite, l);
    free(de);
    free(para);
    free(l);
  } else {
    linha("{");
    recuo++;
    inspecoes(c, "a_", 1);
    recuo--;
    linha("}");
    linha("{");
    recuo++;
    inspecoes(c, "a_", 0);
    recuo--;
    linha("}");
  }
  recuo--;
  linha("}");
}

static void arquivo_comando(const Comando *c) {
  int a = arquivo(c->arquivo);
  if (a < 0) {
    diagnostico(1, c->pos, "arquivo '%s' sem SELECT", c->arquivo);
    return;
  }
  int l = c->pos.linha;
  switch (c->tipo) {
    case CMD_OPEN:
      linha("rt_abrir(&ARQ_%d, %d, %d);", a, c->opcao, l);
      break;
    case CMD_CLOSE:
      linha("rt_fechar(&ARQ_%d, %d);", a, l);
      break;
    case CMD_READ:
      linha("{");
      recuo++;
      linha("int r_ = rt_ler(&ARQ_%d, %d);", a, l);
      linha("if (r_ == 0) {");
      recuo++;
      if (c->expr) {
        char *d = gerar_campo(c->expr);
        int reg = arquivos[a].no_registro;
        char *o = reg >= 0 ? campo_do_no(reg, NULL) : formatar("RT_LIT(\"\", 0)");
        linha("rt_mover(%s, %s);", d, o);
        free(d);
        free(o);
      }
      gerar_comandos(c->corpo_nao, 0);
      recuo--;
      linha("} else if (r_ == 1) {");
      bloco(c->corpo);
      linha("}");
      recuo--;
      linha("}");
      break;
    case CMD_WRITE:
    case CMD_REWRITE: {
      char *reg = gerar_campo(c->alvos);
      if (c->expr) {
        char *o = gerar_campo(c->expr);
        linha("rt_mover(%s, %s);", reg, o);
        free(o);
      }
      if (c->tipo == CMD_WRITE) {
        char *n = c->avanco ? gerar_dec(c->avanco) : formatar("RT_DEC(1, 0)");
        linha("rt_escrever(&ARQ_%d, %s, %d, (long)rt_inteiro(%s), %d, %d);", a, reg, c->opcao, n,
              c->pagina, l);
        free(n);
      } else {
        linha("rt_regravar(&ARQ_%d, %s, %d);", a, reg, l);
      }
      free(reg);
      break;
    }
    default:
      break;
  }
}

static void gerar_comandos(const Comando *c, int topo);

/* CALL 'NOME' USING a b: chama COB_NOME com os enderecos dos argumentos
   (BY REFERENCE; literais vao numa copia). O modulo e ligado pelo
   compilador; se nao for (programa nao encontrado), o simbolo fraco fica
   nulo e o CALL executa o ON EXCEPTION, ou nada. */
static void chamar(const Comando *c) {
  if (!c->expr || c->expr->tipo != EX_STR) {
    diagnostico(0, c->pos, "CALL com nome em variavel nao e suportado: instrucao ignorada");
    if (c->corpo) gerar_comandos(c->corpo, 0);
    return;
  }
  char nome[TAM_NOME], entrada[TAM_NOME + 8];
  snprintf(nome, sizeof nome, "%.*s", c->expr->tamanho, c->expr->texto);
  for (char *s = nome; *s; s++) *s = (char)toupper((unsigned char)*s);
  nome_de_entrada(nome, entrada, sizeof entrada);
  int nova = 1;
  for (int i = 0; i < n_chamadas; i++) nova &= strcmp(chamadas[i], nome) != 0;
  if (nova) {
    chamadas = realloc(chamadas, (size_t)(n_chamadas + 1) * sizeof *chamadas);
    snprintf(chamadas[n_chamadas++], TAM_NOME, "%s", nome);
  }
  linha("{ /* CALL %s */", nome);
  recuo++;
  linha("extern int %s(unsigned char **, int) __attribute__((weak));", entrada);
  int n = 0;
  for (const Expr *a = c->lidos; a; a = a->proximo, n++) {
    char *campo = gerar_campo(a);
    linha("Campo c%d_ = %s;", n, campo);
    free(campo);
    if (a->tipo != EX_REF) {
      linha("unsigned char b%d_[c%d_.tam + 1];", n, n);
      linha("memcpy(b%d_, c%d_.d, c%d_.tam);", n, n, n);
      linha("c%d_.d = b%d_;", n, n);
    }
  }
  char *lista = formatar("%s", n ? "" : "NULL");
  for (int k = 0; k < n; k++) {
    char *mais = formatar("%s%sc%d_.d", lista, k ? ", " : "", k);
    free(lista);
    lista = mais;
  }
  linha("unsigned char *a_[] = {%s};", lista);
  free(lista);
  linha("if (%s) {", entrada);
  recuo++;
  linha("int r_ = %s(a_, %d);", entrada, n);
  int rc = resolver("RETURN-CODE", NULL);
  if (rc >= 0) {
    char *campo = campo_do_no(rc, NULL);
    linha("rt_guardar(%s, RT_DEC(r_, 0), 0, 0);", campo);
    free(campo);
  } else {
    linha("(void)r_;");
  }
  if (c->corpo_nao) gerar_comandos(c->corpo_nao, 0);
  recuo--;
  if (c->corpo) {
    linha("} else {");
    recuo++;
    gerar_comandos(c->corpo, 0);
    recuo--;
  }
  linha("}");
  recuo--;
  linha("}");
}

static void comando(const Comando *c) {
  switch (c->tipo) {
    case CMD_MOVE:
      for (const Expr *d = c->alvos; d; d = d->proximo) mover(d, c->expr);
      break;
    case CMD_DISPLAY:
      for (const Expr *e = c->lidos; e; e = e->proximo) {
        if (e->tipo == EX_FUNC && funcao_numerica(e->texto) && !e->ref_inicio) {
          char *v = gerar_dec(e);
          linha("rt_exibir_dec(%s);", v);
          free(v);
        } else {
          char *x = gerar_campo(e);
          linha("rt_exibir(%s);", x);
          free(x);
        }
      }
      linha(c->opcao == 1 ? "fflush(stdout);" : "rt_fim_linha();");
      break;
    case CMD_ACCEPT: {
      char *x = gerar_campo(c->expr);
      if (c->opcao == ACEITAR_TECLADO) linha("rt_aceitar(%s);", x);
      else linha("rt_aceitar_data(%s, %d);", x, c->opcao - 1);
      free(x);
      break;
    }
    case CMD_PERFORM:
      perform(c);
      break;
    case CMD_GOTO: {
      int p = paragrafo(c->alvo);
      if (p < 0) diagnostico(1, c->pos, "GO TO: paragrafo '%s' nao encontrado", c->alvo);
      else linha("goto P%d;", p);
      break;
    }
    case CMD_IF: {
      char *cond = gerar_cond(c->condicao);
      linha("if (%s) {", cond);
      free(cond);
      bloco(c->entao);
      if (c->senao) {
        linha("} else {");
        bloco(c->senao);
      }
      linha("}");
      break;
    }
    case CMD_STOP_RUN:
      if (gerador_modulo && c->opcao == 1) linha("longjmp(RETORNO, 1); /* GOBACK */");
      else linha("rt_parar(%s);", codigo_de_saida());
      break;
    case CMD_CALL:
      chamar(c);
      break;
    case CMD_OPEN: case CMD_CLOSE: case CMD_READ: case CMD_WRITE: case CMD_REWRITE:
      arquivo_comando(c);
      break;
    case CMD_ADD: case CMD_SUBTRACT: case CMD_MULTIPLY: case CMD_DIVIDE: case CMD_COMPUTE:
      aritmetica(c);
      break;
    case CMD_EVALUATE:
      evaluate(c);
      break;
    case CMD_CONTINUE:
      linha(";");
      break;
    case CMD_EXIT:
      if (c->opcao == SAIR_PARAGRAFO) {
        linha("goto F%d;", paragrafo_atual);
      } else if (c->opcao == SAIR_SECAO) {
        int s = secao_de(paragrafo_atual);
        linha("goto F%d;", s >= 0 ? fim_do_alvo(s) : paragrafo_atual);
      } else if (c->opcao == SAIR_PERFORM) {
        if (topo_perform) linha("goto XP%d;", pilha_perform[topo_perform - 1]);
        else diagnostico(0, c->pos, "EXIT PERFORM fora de PERFORM em linha: ignorado");
      } else if (c->opcao == SAIR_PROGRAMA) {
        if (gerador_modulo) linha("longjmp(RETORNO, 1); /* EXIT PROGRAM */");
        else linha("rt_parar(%s);", codigo_de_saida());
      } else {
        linha(";");
      }
      break;
    case CMD_PROXIMA_SENTENCA:
      linha("goto S%d;", c->sentenca);
      break;
    case CMD_SET:
      set(c);
      break;
    case CMD_INITIALIZE:
      initialize(c);
      break;
    case CMD_STRING:
      string(c);
      break;
    case CMD_UNSTRING:
      unstring(c);
      break;
    case CMD_INSPECT:
      inspect(c);
      break;
    case CMD_SEARCH:
      search(c);
      break;
    case CMD_NAO_SUPORTADO: {
      int operacao = !strncmp(c->texto, "MOVE", 4) ? 0 : !strncmp(c->texto, "ADD", 3) ? 1
                   : !strncmp(c->texto, "SUBTRACT", 8) ? 2 : -1;
      if (operacao >= 0 && strstr(c->texto, "CORRESPONDING")) {
        const Expr *origem = operacao == 0 ? c->expr : c->lidos;
        int o = origem ? resolver_expr(origem) : -1;
        for (const Expr *d = c->alvos; d && o >= 0; d = d->proximo) {
          int k = resolver_expr(d);
          if (k >= 0) correspondentes(o, k, operacao, c);
        }
        break;
      }
      diagnostico(0, c->pos, "%s nao e suportado na geracao de codigo: instrucao ignorada", c->texto);
      linha("/* %s ignorado */", c->texto);
      if (!strncmp(c->texto, "CALL", 4) && c->corpo) {
        /* CALL ... ON EXCEPTION: o programa chamado nao existe */
        gerar_comandos(c->corpo, 0);
      }
      break;
    }
  }
}

static void gerar_comandos(const Comando *c, int topo) {
  for (; c; c = c->proximo) {
    comando(c);
    if (topo && (!c->proximo || c->proximo->sentenca != c->sentenca)) {
      linha("S%d: ;", c->sentenca);
    }
  }
}

/* ------------------------------------------------------------------ */
/* Dados: declaracoes e VALUE                                          */
/* ------------------------------------------------------------------ */

static void emitir_atributos(void) {
  fprintf(saida, "static const Atrib AT_G = {'G', 0, 0, 0, 0, 0, NULL, 0, 0};\n");
  for (int i = 0; i < n_nos; i++) {
    if (!nos[i].elementar) continue;
    const ItemDados *it = nos[i].item;
    char *pic = nos[i].tipo == 'E' ? literal_c(nos[i].pic, (int)strlen(nos[i].pic)) : NULL;
    fprintf(saida, "static const Atrib AT_%d = {'%c', %d, %d, %d, %d, %d, %s, %d, %d}; /* %s */\n", i,
            nos[i].tipo, nos[i].digitos, nos[i].escala, nos[i].sinal, it->sinal_separado,
            it->sinal_inicial, pic ? pic : "NULL", it->justificado, it->branco_se_zero,
            it->nome[0] ? it->nome : "FILLER");
    free(pic);
  }
}

static int sob_redefines(int i) {
  for (int a = i; a >= 0; a = pai_de(a)) {
    if (nos[a].item->redefine[0]) return 1;
  }
  return 0;
}

/* Abre lacos para todas as ocorrencias de i (e de seus grupos). */
static char *abrir_ocorrencias(int i, int *lacos) {
  int dims[16], nd = 0;
  for (int a = i; a >= 0 && nd < 16; a = pai_de(a)) {
    if (nos[a].ocorrencias) dims[nd++] = a;
  }
  char *desloc = formatar("%ld", nos[i].desloc);
  for (int k = nd - 1; k >= 0; k--) {
    int id = ++n_laco;
    linha("for (long k%d_ = 0; k%d_ < %d; k%d_++) {", id, id, nos[dims[k]].ocorrencias, id);
    recuo++;
    char *novo = formatar("%s + k%d_ * %ld", desloc, id, nos[dims[k]].tam);
    free(desloc);
    desloc = novo;
  }
  *lacos = nd;
  return desloc;
}

static void fechar_lacos(int lacos) {
  while (lacos-- > 0) {
    recuo--;
    linha("}");
  }
}

static char *campo_absoluto(int i, const char *desloc) {
  if (nos[i].tipo == 'G') return formatar("RT_CAMPO(A_%d + %s, %ld, &AT_G)", nos[i].area, desloc, nos[i].tam);
  return formatar("RT_CAMPO(A_%d + %s, %ld, &AT_%d)", nos[i].area, desloc, nos[i].tam, i);
}

static void emitir_inicializacao(void) {
  fprintf(saida, "\nstatic void inicializar(void) {\n");
  recuo = 1;
  for (int a = 0; a < n_areas; a++) {
    if (!area_externa(a)) linha("memset(A_%d, ' ', sizeof A_%d);", a, a);
  }
  /* 1) valores padrao dos itens elementares (WORKING-STORAGE e LINKAGE) */
  for (int i = 0; i < n_nos; i++) {
    if (!nos[i].elementar || sob_redefines(i) || nos[i].item->secao == 1) continue;
    if (area_externa(nos[i].area)) continue;
    if (nos[i].tipo != '9' && nos[i].tipo != 'E') continue; /* espacos ja estao la */
    int lacos;
    char *d = abrir_ocorrencias(i, &lacos);
    char *c = campo_absoluto(i, d);
    linha("rt_limpar(%s);", c);
    free(c);
    free(d);
    fechar_lacos(lacos);
  }
  /* 2) VALUE, na ordem das declaracoes */
  for (int i = 0; i < n_nos; i++) {
    const ItemDados *it = nos[i].item;
    if (nos[i].eh88 || !it->valores || it->secao == 1) continue;
    if (area_externa(nos[i].area)) continue;
    const Expr *v = it->valores->de;
    int lacos;
    char *d = abrir_ocorrencias(i, &lacos);
    char *c = campo_absoluto(i, d);
    if (eh_numerica(v) && nos[i].tipo != 'G') {
      char *x = gerar_dec(v);
      linha("rt_guardar(%s, %s, 0, 0);", c, x);
      free(x);
    } else {
      char *x = gerar_campo(v);
      linha("rt_mover(%s, %s);", c, x);
      free(x);
    }
    free(c);
    free(d);
    fechar_lacos(lacos);
  }
  /* 3) arquivos */
  for (int a = 0; a < n_arquivos; a++) {
    const Selecao *s = arquivos[a].sel;
    if (s->status) {
      char *c = gerar_campo(s->status);
      linha("ARQ_%d.tem_status = 1;", a);
      linha("ARQ_%d.status = %s;", a, c);
      free(c);
    }
    if (!s->destino_literal) {
      int i = resolver(s->destino, NULL);
      if (i >= 0 && !nos[i].eh88) {
        char *c = campo_do_no(i, NULL);
        linha("ARQ_%d.destino_variavel = 1;", a);
        linha("ARQ_%d.destino_campo = %s;", a, c);
        free(c);
      }
    }
    linha("rt_registrar(&ARQ_%d);", a);
  }
  fprintf(saida, "}\n");
}

static void emitir_condicoes(void) {
  for (int i = 0; i < n_nos; i++) {
    if (!nos[i].eh88 || nos[i].pai < 0) continue;
    int pai = nos[i].pai;
    int numerico = nos[pai].tipo == '9';
    fprintf(saida, "\nstatic int C88_%d(Campo c) { /* %s */\n  return 0", i, nos[i].item->nome);
    for (const ValorFaixa *v = nos[i].item->valores; v; v = v->proximo) {
      const Expr *de = v->de;
      if (numerico && (de->tipo == EX_NUM || eh_zero(de))) {
        char *x = gerar_dec(de);
        if (v->ate) {
          char *y = gerar_dec(v->ate);
          fprintf(saida, "\n    || (rt_compara_num(rt_valor(c), %s) >= 0 && rt_compara_num(rt_valor(c), %s) <= 0)", x, y);
          free(y);
        } else {
          fprintf(saida, "\n    || rt_compara_num(rt_valor(c), %s) == 0", x);
        }
        free(x);
      } else {
        char *x = gerar_campo(de);
        if (v->ate) {
          char *y = gerar_campo(v->ate);
          fprintf(saida, "\n    || (rt_compara_alfa(c, %s) >= 0 && rt_compara_alfa(c, %s) <= 0)", x, y);
          free(y);
        } else {
          fprintf(saida, "\n    || rt_compara_alfa(c, %s) == 0", x);
        }
        free(x);
      }
    }
    fprintf(saida, ";\n}\n");
  }
}

static const char *const organizacoes[] = {"RT_SEQUENCIAL", "RT_LINHA", "RT_INDEXADO", "RT_RELATIVO"};

static void montar_arquivos(void) {
  int n = 0;
  for (const Selecao *s = prog->selects; s; s = s->proximo) n++;
  arquivos = alocar(sizeof *arquivos * (n + 1));
  for (const Selecao *s = prog->selects; s; s = s->proximo) {
    ArquivoGerado *a = &arquivos[n_arquivos++];
    a->sel = s;
    a->area = -1;
    a->no_registro = -1;
    for (int i = 0; i < n_nos; i++) {
      if (nos[i].pai < 0 && !nos[i].eh88 && !strcasecmp(nos[i].item->arquivo, s->nome)) {
        a->area = nos[i].area;
        a->no_registro = i;
        break;
      }
    }
    if (s->organizacao == ORG_INDEXADA || s->organizacao == ORG_RELATIVA) {
      diagnostico(0, s->pos, "arquivo '%s': organizacao %s tratada como sequencial", s->nome,
                  s->organizacao == ORG_INDEXADA ? "INDEXED" : "RELATIVE");
    }
  }
}

static void emitir_arquivos(void) {
  for (int a = 0; a < n_arquivos; a++) {
    const Selecao *s = arquivos[a].sel;
    int area = arquivos[a].area;
    char *nome = literal_c(s->nome, (int)strlen(s->nome));
    const char *d = s->destino ? s->destino : s->nome;
    char *destino;
    if (s->destino_literal && strlen(d) >= 2) destino = literal_c(d + 1, (int)strlen(d) - 2);
    else destino = literal_c(d, (int)strlen(d));
    int org = s->organizacao == ORG_LINHA_SEQUENCIAL ? 1 : s->organizacao == ORG_INDEXADA ? 2
            : s->organizacao == ORG_RELATIVA ? 3 : 0;
    fprintf(saida, "static Arquivo ARQ_%d = {.nome = %s, .destino = %s, .organizacao = %s, "
                   ".opcional = %d, .registro = A_%d, .tam_registro = sizeof A_%d};\n",
            a, nome, destino, organizacoes[org], s->opcional, area, area);
    free(nome);
    free(destino);
  }
}

/* ------------------------------------------------------------------ */
/* Programa                                                            */
/* ------------------------------------------------------------------ */

static void emitir_procedimentos(void) {
  fprintf(saida, "\nstatic void executar(int de, int ate) {\n");
  recuo = 1;
  linha("rt_entrar_perform();");
  linha("switch (de) {");
  for (int i = 0; i < n_paragrafos; i++) linha("  case %d: goto P%d;", i, i);
  linha("  default: return;");
  linha("}");
  for (int i = 0; i < n_paragrafos; i++) {
    const Paragrafo *p = paragrafos[i];
    paragrafo_atual = i;
    fprintf(saida, "\n  /* %s %s (linha %d) */\n", p->eh_secao ? "SECTION" : "PARAGRAFO",
            p->nome[0] ? p->nome : "(inicial)", p->pos.linha);
    linha("P%d: ;", i);
    gerar_comandos(p->comandos, 1);
    linha("F%d: ;", i);
    linha("if (ate == %d) return;", i);
  }
  fprintf(saida, "}\n");
}

/* Compila o C do programa principal e os modulos chamados por CALL. */
int gerador_compilar(const char *const *arquivos_c, int total, const char *executavel) {
  char *comando = formatar("gcc -O1 -w -o '%s'", executavel);
  for (int i = 0; i < total; i++) {
    char *mais = formatar("%s '%s'", comando, arquivos_c[i]);
    free(comando);
    comando = mais;
  }
  char *final = formatar("%s -lm", comando);
  free(comando);
  fflush(stdout);
  int r = system(final);
  free(final);
  return r;
}

static int compilar(const char *arquivo_c, const char *executavel) {
  return gerador_compilar(&arquivo_c, 1, executavel);
}

int gerar_codigo(const Programa *programa, const char *fonte, const char *arquivo_c,
                 const char *executavel, const char *runtime) {
  prog = programa;
  nome_fonte = fonte;
  erros = avisos = 0;
  n_nos = n_areas = n_arquivos = n_paragrafos = 0;
  contador = n_laco = topo_perform = 0;
  n_chamadas = 0;

  montar_dados();
  montar_arquivos();
  int n = 0;
  for (const Paragrafo *p = programa->paragrafos; p; p = p->proximo) n++;
  paragrafos = alocar(sizeof *paragrafos * (n + 1));
  for (const Paragrafo *p = programa->paragrafos; p; p = p->proximo) paragrafos[n_paragrafos++] = p;

  saida = fopen(arquivo_c, "w");
  if (!saida) {
    perror(arquivo_c);
    return 1;
  }
  fprintf(saida, "/* Gerado pelo compilador COBOL a partir de %s (PROGRAM-ID %s). */\n", fonte,
          programa->nome);
  char *inc = literal_c(runtime, (int)strlen(runtime));
  fprintf(saida, "#include %s\n\n", inc);
  free(inc);
  fprintf(saida, "#pragma GCC diagnostic ignored \"-Wunused-label\"\n\n");

  /* Arquivo sem FD (ja apontado pela semantica): area minima. */
  for (int a = 0; a < n_arquivos; a++) {
    if (arquivos[a].area < 0) arquivos[a].area = nova_area(arquivos[a].sel->nome, 1);
  }
  for (int a = 0; a < n_areas; a++) {
    if (area_externa(a))
      fprintf(saida, "static unsigned char *A_%d; /* %s (LINKAGE, %ld bytes) */\n", a,
              areas[a].nome, areas[a].tam);
    else
      fprintf(saida, "static unsigned char A_%d[%ld]; /* %s */\n", a,
              areas[a].tam > 0 ? areas[a].tam : 1L, areas[a].nome);
  }
  if (gerador_modulo) fprintf(saida, "static jmp_buf RETORNO; /* GOBACK */\n");
  emitir_atributos();
  emitir_arquivos();
  emitir_condicoes();
  emitir_inicializacao();
  emitir_procedimentos();
  if (origem_total() > 1) {
    /* Linhas vindas de copybooks: nomes para as mensagens de erro em tempo
       de execucao. */
    fprintf(saida, "\nstatic const char *const ORIGENS[] = {");
    for (int i = 0; i < origem_total(); i++) {
      char *s = literal_c(origem_nome(i), (int)strlen(origem_nome(i)));
      fprintf(saida, "%s%s", i ? ", " : "", s);
      free(s);
    }
    fprintf(saida, "};\n");
  }
  char *nome = literal_c(programa->nome, (int)strlen(programa->nome));
  if (gerador_modulo) {
    /* Subprograma: WORKING-STORAGE inicializada na primeira chamada e
       preservada entre chamadas; LINKAGE aponta para os argumentos. */
    char entrada[TAM_NOME + 8];
    nome_de_entrada(programa->nome, entrada, sizeof entrada);
    fprintf(saida, "\nint %s(unsigned char **args, int n) {\n", entrada);
    fprintf(saida, "  static int iniciado;\n  (void)args;\n  (void)n;\n");
    fprintf(saida, "  if (!iniciado) {\n");
    if (origem_total() > 1)
      fprintf(saida, "    rt_origens = ORIGENS;\n    rt_total_origens = %d;\n", origem_total());
    fprintf(saida, "    rt_iniciar(%s, %d);\n    inicializar();\n    iniciado = 1;\n  }\n", nome,
            programa->virgula_decimal);
    int k = 0;
    for (const Expr *u = programa->usando; u; u = u->proximo, k++) {
      int i = resolver(u->texto, u->qualificadores);
      if (i < 0 || nos[i].item->secao != 2) {
        diagnostico(1, u->pos, "PROCEDURE DIVISION USING: '%s' deve ser um item da LINKAGE SECTION",
                    u->texto);
        continue;
      }
      if (nos[i].pai >= 0 || nos[i].desloc != 0) {
        diagnostico(1, u->pos, "PROCEDURE DIVISION USING: '%s' deve ser nivel 01 ou 77", u->texto);
        continue;
      }
      fprintf(saida, "  if (n > %d) A_%d = args[%d];\n", k, nos[i].area, k);
    }
    int rc = resolver("RETURN-CODE", NULL);
    if (rc >= 0) {
      char *campo = campo_do_no(rc, NULL);
      fprintf(saida, "  rt_guardar(%s, RT_DEC(0, 0), 0, 0);\n", campo);
      free(campo);
    }
    fprintf(saida, "  if (!setjmp(RETORNO)) executar(0, -1);\n");
    fprintf(saida, "  return %s;\n}\n", codigo_de_saida());
  } else {
    fprintf(saida, "\nint main(void) {\n");
    if (origem_total() > 1)
      fprintf(saida, "  rt_origens = ORIGENS;\n  rt_total_origens = %d;\n", origem_total());
    fprintf(saida, "  rt_iniciar(%s, %d);\n", nome, programa->virgula_decimal);
    fprintf(saida, "  inicializar();\n  executar(0, -1);\n  rt_parar(%s);\n  return 0;\n}\n",
            codigo_de_saida());
  }
  free(nome);
  fclose(saida);

  printf("Codigo C gerado: %s (%d aviso(s), %d erro(s) de geracao)\n", arquivo_c, avisos, erros);
  if (erros) return 1;
  if (!executavel) return 0;
  fflush(stdout);
  if (compilar(arquivo_c, executavel) != 0) {
    fprintf(stderr, "%s: erro de geracao: o GCC nao compilou %s\n", fonte, arquivo_c);
    return 1;
  }
  printf("Executavel gerado: %s\n", executavel);
  return 0;
}
