/* Runtime dos programas gerados pelo compilador COBOL (secao 5).
 *
 * O codigo C gerado faz #include deste arquivo; tudo e static. Os dados
 * ficam em vetores de bytes no formato do COBOL (USAGE DISPLAY): numeros
 * como digitos ASCII, com o sinal embutido no ultimo digito ('p'..'y' para
 * negativo) ou em um caractere separado (SIGN SEPARATE).
 *
 * Valores numericos intermediarios usam decimal de ponto fixo com
 * mantissa de 128 bits (ate 38 digitos), como pede a aritmetica COBOL.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include <sys/resource.h>
#include <time.h>

/* ------------------------------------------------------------------ */
/* Tipos                                                               */
/* ------------------------------------------------------------------ */

typedef __int128 i128;

typedef struct {
  i128 m; /* mantissa */
  int e;  /* casas decimais: valor = m / 10^e */
} Dec;

/* Categoria do campo:
   'X' alfanumerico   'A' alfabetico   '9' numerico (DISPLAY)
   'E' numerico editado   'G' grupo   'F' figurativa ou ALL (padrao repetido) */
typedef struct {
  char tipo;
  int digitos;      /* '9': digitos (inteiros + decimais)             */
  int escala;       /* '9': digitos depois do V                       */
  int sinal;        /* PIC S                                          */
  int sinal_sep;    /* SIGN SEPARATE                                  */
  int sinal_ini;    /* SIGN LEADING                                   */
  const char *pic;  /* 'E': figura expandida (um simbolo por posicao) */
  int justificado;  /* JUSTIFIED RIGHT                                */
  int branco_zero;  /* BLANK WHEN ZERO                                */
} Atrib;

typedef struct {
  unsigned char *d;
  int tam;
  const Atrib *a;
} Campo;

static const Atrib RT_AX = {'X', 0, 0, 0, 0, 0, NULL, 0, 0};
static const Atrib RT_AF = {'F', 0, 0, 0, 0, 0, NULL, 0, 0};

#define RT_CAMPO(ptr, n, atr) ((Campo){(unsigned char *)(ptr), (n), (atr)})
#define RT_LIT(s, n) ((Campo){(unsigned char *)(s), (n), &RT_AX})
#define RT_FIG(s, n) ((Campo){(unsigned char *)(s), (n), &RT_AF})
#define RT_DEC(m, e) ((Dec){(i128)(m), (e)})

static int rt_virgula;      /* DECIMAL-POINT IS COMMA */
static int rt_erro_calculo; /* divisao por zero etc. (ON SIZE ERROR) */
static const char *rt_programa = "programa";
/* Arquivos de origem (fonte e copybooks): uma linha >= RT_ORIGEM_BASE
   pertence ao arquivo rt_origens[linha / RT_ORIGEM_BASE] (ver origem.h). */
#define RT_ORIGEM_BASE 100000
static const char *const *rt_origens;
static int rt_total_origens;

static void rt_abortar(int linha, const char *formato, ...);

/* Cada PERFORM e uma chamada de executar(); PERFORM recursivo sem fim
   (ex.: menu que se chama de novo) estouraria a pilha do C. Antes disso,
   a 3/4 do limite da pilha (ulimit -s), o programa para com mensagem. */
static char *rt_base_pilha;
static size_t rt_limite_pilha;

static void rt_entrar_perform(void) {
  char marca;
  if (!rt_base_pilha) {
    struct rlimit r;
    size_t limite = 8u << 20;
    if (getrlimit(RLIMIT_STACK, &r) == 0 && r.rlim_cur != RLIM_INFINITY) limite = r.rlim_cur;
    if (limite > (64u << 20)) limite = 64u << 20;
    rt_base_pilha = &marca;
    rt_limite_pilha = limite / 4 * 3;
  }
  if (rt_base_pilha > &marca && (size_t)(rt_base_pilha - &marca) > rt_limite_pilha)
    rt_abortar(0, "PERFORM aninhado demais (pilha esgotada): provavel recursao sem fim, como "
                  "um paragrafo que faz PERFORM de si mesmo");
}

static void rt_abortar(int linha, const char *formato, ...) {
  fflush(stdout);
  fprintf(stderr, "%s: erro em tempo de execucao", rt_programa);
  if (linha >= RT_ORIGEM_BASE && linha / RT_ORIGEM_BASE < rt_total_origens)
    fprintf(stderr, " (linha %d de %s)", linha % RT_ORIGEM_BASE, rt_origens[linha / RT_ORIGEM_BASE]);
  else if (linha > 0)
    fprintf(stderr, " (linha %d do fonte)", linha);
  fputs(": ", stderr);
  va_list args;
  va_start(args, formato);
  vfprintf(stderr, formato, args);
  va_end(args);
  fputc('\n', stderr);
  exit(1);
}

/* ------------------------------------------------------------------ */
/* Aritmetica decimal                                                  */
/* ------------------------------------------------------------------ */

#define RT_MAX_DIGITOS 37
#define RT_ESCALA_DIVISAO 24

static i128 rt_p10(int n) {
  i128 r = 1;
  while (n-- > 0) r *= 10;
  return r;
}

static i128 rt_abs(i128 m) { return m < 0 ? -m : m; }

static int rt_ndig(i128 m) {
  m = rt_abs(m);
  int n = 1;
  while (m >= 10) {
    m /= 10;
    n++;
  }
  return n;
}

static Dec rt_normalizar(Dec a) {
  if (a.m == 0) return RT_DEC(0, 0);
  while (a.e > 0 && a.m % 10 == 0) {
    a.m /= 10;
    a.e--;
  }
  return a;
}

/* Muda a escala truncando (nunca arredonda). */
static Dec rt_reduzir(Dec a, int e) {
  if (e >= a.e) {
    a.m *= rt_p10(e - a.e);
  } else {
    a.m /= rt_p10(a.e - e);
  }
  a.e = e;
  return a;
}

/* Alinha a e b na mesma escala sem estourar a mantissa. */
static void rt_alinhar(Dec *a, Dec *b) {
  int e = a->e > b->e ? a->e : b->e;
  while (e > 0 && (rt_ndig(a->m) + e - a->e > RT_MAX_DIGITOS ||
                   rt_ndig(b->m) + e - b->e > RT_MAX_DIGITOS)) e--;
  *a = rt_reduzir(*a, e);
  *b = rt_reduzir(*b, e);
}

static Dec rt_soma(Dec a, Dec b) {
  rt_alinhar(&a, &b);
  a.m += b.m;
  return rt_normalizar(a);
}

static Dec rt_subtrai(Dec a, Dec b) {
  rt_alinhar(&a, &b);
  a.m -= b.m;
  return rt_normalizar(a);
}

static Dec rt_multiplica(Dec a, Dec b) {
  a = rt_normalizar(a);
  b = rt_normalizar(b);
  while (rt_ndig(a.m) + rt_ndig(b.m) > RT_MAX_DIGITOS && (a.e > 0 || b.e > 0)) {
    if (a.e >= b.e) a = rt_reduzir(a, a.e - 1);
    else b = rt_reduzir(b, b.e - 1);
  }
  Dec r = {a.m * b.m, a.e + b.e};
  return rt_normalizar(r);
}

static Dec rt_divide(Dec a, Dec b) {
  a = rt_normalizar(a);
  b = rt_normalizar(b);
  if (b.m == 0) {
    rt_erro_calculo = 1;
    return RT_DEC(0, 0);
  }
  int escala = RT_ESCALA_DIVISAO;
  int k = escala - a.e + b.e;
  while (k > 0 && rt_ndig(a.m) + k > RT_MAX_DIGITOS) {
    k--;
    escala--;
  }
  Dec r;
  if (k >= 0) r.m = a.m * rt_p10(k) / b.m;
  else r.m = (a.m / rt_p10(-k)) / b.m;
  r.e = escala;
  return rt_normalizar(r);
}

static long double rt_para_ld(Dec a) {
  return (long double)a.m / powl(10.0L, a.e);
}

static Dec rt_de_ld(long double x) {
  if (isnan(x) || isinf(x)) {
    rt_erro_calculo = 1;
    return RT_DEC(0, 0);
  }
  int e = 18;
  long double limite = 1e36L;
  while (e > 0 && fabsl(x) * powl(10.0L, e) >= limite) e--;
  Dec r = {0, e};
  long double escalado = x * powl(10.0L, e);
  r.m = (i128)(escalado < 0 ? escalado - 0.5L : escalado + 0.5L);
  return rt_normalizar(r);
}

static Dec rt_potencia(Dec a, Dec b) {
  b = rt_normalizar(b);
  if (b.e == 0 && rt_abs(b.m) <= 64) {
    long n = (long)rt_abs(b.m);
    Dec r = RT_DEC(1, 0);
    for (long i = 0; i < n; i++) r = rt_multiplica(r, a);
    if (b.m < 0) r = rt_divide(RT_DEC(1, 0), r);
    return r;
  }
  return rt_de_ld(powl(rt_para_ld(a), rt_para_ld(b)));
}

static Dec rt_negativo(Dec a) {
  a.m = -a.m;
  return a;
}

static int rt_compara_num(Dec a, Dec b) {
  rt_alinhar(&a, &b);
  return a.m < b.m ? -1 : a.m > b.m;
}

/* Inteiro truncado (subscritos, TIMES, funcoes). */
static long long rt_inteiro(Dec a) {
  return (long long)rt_reduzir(a, 0).m;
}

/* Arredonda ou trunca para a escala e. */
static Dec rt_escala(Dec a, int e, int arredondar) {
  if (a.e <= e) return rt_reduzir(a, e);
  i128 d = rt_p10(a.e - e);
  i128 q = a.m / d, r = a.m % d;
  if (arredondar && rt_abs(r) * 2 >= d) q += a.m < 0 ? -1 : 1;
  Dec res = {q, e};
  return res;
}

/* Le um numero de um texto: espacos, sinal (+ - CR DB, antes ou depois),
   digitos e ponto decimal (virgula com DECIMAL-POINT IS COMMA). Simbolos
   de edicao ($, separadores de milhar) sao ignorados. */
static Dec rt_dec_texto(const unsigned char *s, int n) {
  Dec r = {0, 0};
  int negativo = 0, depois_ponto = 0;
  char ponto = rt_virgula ? ',' : '.';
  char milhar = rt_virgula ? '.' : ',';
  for (int i = 0; i < n; i++) {
    unsigned char c = s[i];
    if (c >= '0' && c <= '9') {
      if (rt_ndig(r.m) < RT_MAX_DIGITOS - 1) {
        r.m = r.m * 10 + (c - '0');
        if (depois_ponto) r.e++;
      }
    } else if (c >= 'p' && c <= 'y') { /* digito com sinal negativo embutido */
      r.m = r.m * 10 + (c - 'p');
      if (depois_ponto) r.e++;
      negativo = 1;
    } else if (c == '-') {
      negativo = 1;
    } else if (c == ponto) {
      depois_ponto = 1;
    } else if ((c == 'C' || c == 'c') && i + 1 < n && toupper(s[i + 1]) == 'R') {
      negativo = 1;
      i++;
    } else if ((c == 'D' || c == 'd') && i + 1 < n && toupper(s[i + 1]) == 'B') {
      negativo = 1;
      i++;
    } else if (c == milhar || c == ' ' || c == '+' || c == '$' || c == '*' ||
               c == '\t' || c == 0) {
      /* ignorado */
    } else {
      break;
    }
  }
  if (negativo) r.m = -r.m;
  return rt_normalizar(r);
}

static Dec rt_dec_str(const char *s) {
  return rt_dec_texto((const unsigned char *)s, (int)strlen(s));
}

/* Valor numerico de qualquer campo. */
static Dec rt_valor(Campo c) {
  const Atrib *a = c.a;
  if (a->tipo == '9') {
    Dec r = {0, a->escala};
    int negativo = 0;
    int ini = 0, fim = c.tam;
    if (a->sinal && a->sinal_sep) {
      unsigned char s = a->sinal_ini ? c.d[0] : c.d[c.tam - 1];
      negativo = s == '-';
      if (a->sinal_ini) ini = 1;
      else fim = c.tam - 1;
    }
    for (int i = ini; i < fim; i++) {
      unsigned char d = c.d[i];
      int v;
      if (d >= '0' && d <= '9') {
        v = d - '0';
      } else if (d >= 'p' && d <= 'y') {
        v = d - 'p';
        negativo = 1;
      } else if (d == '}') {        /* EBCDIC: -0 */
        v = 0;
        negativo = 1;
      } else if (d >= 'J' && d <= 'R') {
        v = d - 'J' + 1;
        negativo = 1;
      } else if (d == '{') {
        v = 0;
      } else if (d >= 'A' && d <= 'I') {
        v = d - 'A' + 1;
      } else {
        v = 0; /* espacos e lixo valem zero */
      }
      r.m = r.m * 10 + v;
    }
    if (negativo) r.m = -r.m;
    return r;
  }
  if (a->tipo == 'F') {
    /* ZERO vale 0; outras figurativas tambem (nao numericas). */
    return RT_DEC(0, 0);
  }
  return rt_dec_texto(c.d, c.tam);
}

/* ------------------------------------------------------------------ */
/* Armazenamento                                                       */
/* ------------------------------------------------------------------ */

static void rt_preencher(Campo d, Campo padrao) {
  if (padrao.tam <= 0) {
    memset(d.d, ' ', d.tam);
    return;
  }
  for (int i = 0; i < d.tam; i++) d.d[i] = padrao.d[i % padrao.tam];
}

/* Texto alfanumerico em d: alinhado a esquerda (ou a direita, com
   JUSTIFIED), truncado ou completado com espacos. */
static void rt_copiar_texto(Campo d, const unsigned char *s, int n) {
  if (d.a->justificado && n < d.tam) {
    memset(d.d, ' ', d.tam - n);
    memmove(d.d + d.tam - n, s, n);
  } else if (d.a->justificado) {
    memmove(d.d, s + n - d.tam, d.tam);
  } else if (n >= d.tam) {
    memmove(d.d, s, d.tam);
  } else {
    memmove(d.d, s, n);
    memset(d.d + n, ' ', d.tam - n);
  }
}

/* Digitos (sem sinal) de um valor com a escala indicada. */
static int rt_digitos(Dec v, int escala, char *saida, int max) {
  v = rt_escala(v, escala, 0);
  i128 m = rt_abs(v.m);
  char tmp[64];
  int n = 0;
  do {
    tmp[n++] = (char)('0' + (int)(m % 10));
    m /= 10;
  } while (m > 0 && n < 60);
  while (n < escala + 1 && n < 60) tmp[n++] = '0';
  int k = 0;
  while (n > 0 && k < max) saida[k++] = tmp[--n];
  return k;
}

static void rt_editar(Campo d, Dec v);

/* Posicoes de digito antes e depois do ponto numa figura editada; o
   primeiro simbolo de um run flutuante ($$$, +++, ---) nao e digito. */
static void rt_posicoes_edicao(const char *pic, int *inteiros, int *decimais, char *flut,
                               int *primeira_flut) {
  int n = (int)strlen(pic), depois = 0;
  char ponto = rt_virgula ? ',' : '.';
  char f = 0;
  int primeira = -1;
  *inteiros = *decimais = 0;
  for (int i = 0; i < n; i++) {
    char s = pic[i];
    if (s == ponto || s == 'V') {
      depois = 1;
    } else if (s == '9' || s == 'Z' || s == '*') {
      if (depois) (*decimais)++;
      else (*inteiros)++;
    } else if ((s == '$' || s == '+' || s == '-') && !(s == '-' && i == n - 1) &&
               !(s == '+' && i == n - 1)) {
      if (f == s) {
        if (depois) (*decimais)++;
        else (*inteiros)++;
      } else if (!f) {
        int k = i + 1;
        while (k < n && strchr(",.B0/", pic[k])) k++;
        if (k < n && pic[k] == s) {
          f = s;
          primeira = i;
        }
      }
    }
  }
  if (flut) *flut = f;
  if (primeira_flut) *primeira_flut = primeira;
}

/* Guarda v em d. Devolve 1 se a parte inteira nao cabe (SIZE ERROR); com
   "checar", nesse caso, d nao e alterado. */
static int rt_guardar(Campo d, Dec v, int arredondar, int checar) {
  const Atrib *a = d.a;
  if (a->tipo == '9') {
    Dec r = rt_escala(v, a->escala, arredondar);
    i128 limite = rt_p10(a->digitos);
    int estouro = rt_abs(r.m) >= limite;
    if (estouro && checar) return 1;
    i128 m = rt_abs(r.m) % limite;
    int negativo = r.m < 0 && a->sinal && m != 0;
    int ini = 0, fim = d.tam;
    if (a->sinal && a->sinal_sep) {
      if (a->sinal_ini) {
        d.d[0] = negativo ? '-' : '+';
        ini = 1;
      } else {
        d.d[d.tam - 1] = negativo ? '-' : '+';
        fim = d.tam - 1;
      }
    }
    for (int i = fim - 1; i >= ini; i--) {
      d.d[i] = (unsigned char)('0' + (int)(m % 10));
      m /= 10;
    }
    if (negativo && !a->sinal_sep && fim > ini) {
      int i = a->sinal_ini ? ini : fim - 1;
      d.d[i] = (unsigned char)('p' + (d.d[i] - '0'));
    }
    return estouro;
  }
  if (a->tipo == 'E') {
    int inteiros, decimais;
    rt_posicoes_edicao(a->pic, &inteiros, &decimais, NULL, NULL);
    Dec r = rt_escala(v, decimais, arredondar);
    int estouro = rt_abs(r.m) >= rt_p10(inteiros + decimais);
    if (estouro && checar) return 1;
    rt_editar(d, r);
    return estouro;
  }
  if (a->tipo == 'F') return 0;
  /* Alfanumerico, alfabetico ou grupo: os digitos do valor, sem sinal. */
  char buf[64];
  int n = rt_digitos(v, v.e > 0 ? v.e : 0, buf, sizeof buf);
  rt_copiar_texto(d, (const unsigned char *)buf, n);
  return 0;
}

/* Edicao (secao 3.3): Z * 9 . , B 0 / + - CR DB $, com insercao flutuante. */
static void rt_editar(Campo d, Dec v) {
  const Atrib *a = d.a;
  const char *pic = a->pic;
  int n = (int)strlen(pic);
  char ponto = rt_virgula ? ',' : '.';
  char virgula = rt_virgula ? '.' : ',';
  int negativo = v.m < 0;

  int inteiros, decimais, depois = 0, primeira_flut;
  char flut;
  rt_posicoes_edicao(pic, &inteiros, &decimais, &flut, &primeira_flut);
  char digitos[80];
  Dec r = rt_escala(v, decimais, 0);
  i128 m = rt_abs(r.m) % rt_p10(inteiros + decimais);
  int total = inteiros + decimais;
  for (int i = total - 1; i >= 0; i--) {
    digitos[i] = (char)('0' + (int)(m % 10));
    m /= 10;
  }
  int zero = 1;
  for (int i = 0; i < total; i++) if (digitos[i] != '0') zero = 0;
  if (zero) negativo = 0;

  if (a->branco_zero && zero) {
    memset(d.d, ' ', d.tam);
    return;
  }

  char out[256];
  int k = 0, di = 0, iniciado = 0, ultimo_suprimido = -1, flut_colocado = 0;
  int asterisco = strchr(pic, '*') != NULL;
  int so_z = 1; /* todas as posicoes de digito sao Z ou * (ou flutuantes) */
  for (int i = 0; i < n; i++) if (pic[i] == '9') so_z = 0;
  if (so_z && zero && !asterisco) {
    memset(d.d, ' ', d.tam);
    return;
  }
  char preenche = asterisco ? '*' : ' ';
  depois = 0;
  for (int i = 0; i < n && k < (int)sizeof out - 2; i++) {
    char s = pic[i];
    if (s == 'V') {
      depois = 1;
      continue;
    }
    if (s == ponto) {
      depois = 1;
      if (!iniciado && flut && !flut_colocado && ultimo_suprimido >= 0) {
        out[ultimo_suprimido] = flut == '$' ? '$' : flut == '+' ? (negativo ? '-' : '+')
                                                                : (negativo ? '-' : ' ');
        flut_colocado = 1;
      }
      if (!iniciado && so_z && zero) out[k++] = preenche;
      else out[k++] = ponto;
      iniciado = 1;
      continue;
    }
    if (s == '9') {
      out[k++] = digitos[di++];
      iniciado = 1;
    } else if (s == 'Z' || s == '*') {
      char c = digitos[di++];
      if (!iniciado && c == '0' && !depois) {
        out[k++] = s == '*' ? '*' : ' ';
      } else {
        out[k++] = c;
        iniciado = 1;
      }
    } else if (flut && s == flut && i == primeira_flut) {
      ultimo_suprimido = k;
      out[k++] = ' ';
    } else if (flut && s == flut && i > primeira_flut && !flut_colocado) {
      char c = digitos[di++];
      if (!iniciado && c == '0' && !depois) {
        ultimo_suprimido = k;
        out[k++] = ' ';
      } else {
        if (!iniciado) {
          out[ultimo_suprimido] = flut == '$' ? '$' : flut == '+' ? (negativo ? '-' : '+')
                                                                  : (negativo ? '-' : ' ');
          flut_colocado = 1;
        }
        out[k++] = c;
        iniciado = 1;
      }
    } else if (flut && s == flut) {
      out[k++] = digitos[di++];
    } else if (s == virgula || s == 'B' || s == '0' || s == '/') {
      char c = s == 'B' ? ' ' : s;
      if (!iniciado && s != '0' && s != '/') {
        if (flut) ultimo_suprimido = k;
        out[k++] = flut ? ' ' : preenche;
      } else {
        out[k++] = c;
      }
    } else if (s == '+') {
      out[k++] = negativo ? '-' : '+';
    } else if (s == '-') {
      out[k++] = negativo ? '-' : ' ';
    } else if (s == 'C' && pic[i + 1] == 'R') {
      out[k++] = negativo ? 'C' : ' ';
      out[k++] = negativo ? 'R' : ' ';
      i++;
    } else if (s == 'D' && pic[i + 1] == 'B') {
      out[k++] = negativo ? 'D' : ' ';
      out[k++] = negativo ? 'B' : ' ';
      i++;
    } else if (s == '$') {
      out[k++] = '$';
    } else if (s == 'P') {
      /* escala: sem posicao */
    } else {
      out[k++] = s;
    }
  }
  if (flut && !flut_colocado && ultimo_suprimido >= 0 && !iniciado) {
    out[ultimo_suprimido] = flut == '$' ? '$' : flut == '+' ? (negativo ? '-' : '+')
                                                            : (negativo ? '-' : ' ');
  }
  rt_copiar_texto((Campo){d.d, d.tam, &RT_AX}, (unsigned char *)out, k);
}

/* Digitos de um campo numerico DISPLAY, sem sinal (MOVE para alfanumerico). */
static int rt_digitos_campo(Campo c, unsigned char *saida) {
  int n = 0;
  for (int i = 0; i < c.tam; i++) {
    unsigned char d = c.d[i];
    if (d >= 'p' && d <= 'y') saida[n++] = (unsigned char)('0' + d - 'p');
    else if (d != '+' && d != '-') saida[n++] = d;
  }
  return n;
}

/* MOVE (secao 5): conversao conforme as categorias de origem e destino. */
static void rt_mover(Campo d, Campo s) {
  char td = d.a->tipo, ts = s.a->tipo;
  if (ts == 'F') {
    if (td == 'E' || (td == '9' && s.tam == 1 && s.d[0] == '0')) {
      rt_guardar(d, RT_DEC(0, 0), 0, 0);
    } else {
      rt_preencher(d, s);
    }
    return;
  }
  if (td == 'G' || ts == 'G') {
    unsigned char *tmp = malloc(s.tam ? s.tam : 1);
    memcpy(tmp, s.d, s.tam);
    rt_copiar_texto((Campo){d.d, d.tam, &RT_AX}, tmp, s.tam);
    free(tmp);
    return;
  }
  if (td == '9' || td == 'E') {
    rt_guardar(d, rt_valor(s), 0, 0);
    return;
  }
  if (ts == '9') {
    unsigned char buf[128];
    int n = rt_digitos_campo(s, buf);
    rt_copiar_texto(d, buf, n);
    return;
  }
  unsigned char *tmp = malloc(s.tam ? s.tam : 1);
  memcpy(tmp, s.d, s.tam);
  rt_copiar_texto(d, tmp, s.tam);
  free(tmp);
}

/* Inicializacao padrao (VALUE ausente, INITIALIZE): numeros com zero,
   o resto com espacos. */
static void rt_limpar(Campo d) {
  if (d.a->tipo == '9' || d.a->tipo == 'E') rt_guardar(d, RT_DEC(0, 0), 0, 0);
  else memset(d.d, ' ', d.tam);
}

/* ------------------------------------------------------------------ */
/* Subscritos e referencia parcial                                     */
/* ------------------------------------------------------------------ */

static long rt_indice(Dec v, long maximo, int linha) {
  long long i = rt_inteiro(v);
  if (i < 1 || i > maximo)
    rt_abortar(linha, "subscrito %lld fora dos limites (1 a %ld)", i, maximo);
  return (long)i;
}

static Campo rt_parcial(Campo c, Dec inicio, int com_tamanho, Dec tamanho, int linha) {
  long long ini = rt_inteiro(inicio);
  long long tam = com_tamanho ? rt_inteiro(tamanho) : c.tam - ini + 1;
  if (ini < 1 || ini > c.tam || tam < 1 || ini + tam - 1 > c.tam)
    rt_abortar(linha, "referencia parcial (%lld:%lld) fora do campo de %d posicoes", ini, tam,
               c.tam);
  return (Campo){c.d + ini - 1, (int)tam, &RT_AX};
}

/* ------------------------------------------------------------------ */
/* Comparacoes e testes de classe                                      */
/* ------------------------------------------------------------------ */

static int rt_compara_alfa(Campo a, Campo b) {
  int n = a.tam > b.tam ? a.tam : b.tam;
  for (int i = 0; i < n; i++) {
    unsigned char x, y;
    if (a.a->tipo == 'F') x = a.tam ? a.d[i % a.tam] : ' ';
    else x = i < a.tam ? a.d[i] : ' ';
    if (b.a->tipo == 'F') y = b.tam ? b.d[i % b.tam] : ' ';
    else y = i < b.tam ? b.d[i] : ' ';
    if (x != y) return x < y ? -1 : 1;
  }
  return 0;
}

static int rt_classe(Campo c, const char *classe) {
  if (!strcmp(classe, "POSITIVE")) return rt_valor(c).m > 0;
  if (!strcmp(classe, "NEGATIVE")) return rt_valor(c).m < 0;
  if (!strcmp(classe, "ZERO")) return rt_valor(c).m == 0;
  if (!strcmp(classe, "NUMERIC")) {
    if (c.tam == 0) return 0;
    for (int i = 0; i < c.tam; i++) {
      unsigned char d = c.d[i];
      int ultimo = i == c.tam - 1, primeiro = i == 0;
      if (d >= '0' && d <= '9') continue;
      if (c.a->tipo == '9' && c.a->sinal) {
        if (c.a->sinal_sep && (d == '+' || d == '-') &&
            ((c.a->sinal_ini && primeiro) || (!c.a->sinal_ini && ultimo))) continue;
        if (!c.a->sinal_sep && d >= 'p' && d <= 'y' &&
            ((c.a->sinal_ini && primeiro) || (!c.a->sinal_ini && ultimo))) continue;
      }
      return 0;
    }
    return 1;
  }
  for (int i = 0; i < c.tam; i++) {
    unsigned char d = c.d[i];
    if (d == ' ') continue;
    if (!strcmp(classe, "ALPHABETIC") && isalpha(d)) continue;
    if (!strcmp(classe, "ALPHABETIC-UPPER") && isupper(d)) continue;
    if (!strcmp(classe, "ALPHABETIC-LOWER") && islower(d)) continue;
    return 0;
  }
  return 1;
}

/* ------------------------------------------------------------------ */
/* DISPLAY e ACCEPT                                                    */
/* ------------------------------------------------------------------ */

static void rt_exibir(Campo c) {
  if (c.a->tipo == '9') {
    /* Como o GnuCOBOL: sinal explicito e ponto decimal. */
    Dec v = rt_valor(c);
    char buf[64];
    int n = rt_digitos(v, c.a->escala, buf, sizeof buf);
    /* rt_digitos nao preenche zeros a esquerda alem do necessario */
    int largura = c.a->digitos;
    if (c.a->sinal) putchar(v.m < 0 ? '-' : '+');
    for (int i = n; i < largura; i++) putchar('0');
    int inteiros = (n > largura ? n : largura) - c.a->escala;
    for (int i = 0; i < n; i++) {
      int pos = i + (largura > n ? largura - n : 0);
      if (c.a->escala > 0 && pos == inteiros) putchar(rt_virgula ? ',' : '.');
      putchar(buf[i]);
    }
    return;
  }
  fwrite(c.d, 1, c.tam, stdout);
}

static void rt_exibir_dec(Dec v) {
  v = rt_normalizar(v);
  if (v.m < 0) putchar('-');
  char buf[64];
  int n = rt_digitos(v, v.e, buf, sizeof buf);
  for (int i = 0; i < n; i++) {
    if (v.e > 0 && i == n - v.e) putchar(rt_virgula ? ',' : '.');
    putchar(buf[i]);
  }
}

static void rt_fim_linha(void) {
  putchar('\n');
  fflush(stdout);
}

/* ACCEPT depois do fim da entrada padrao devolve vazio. Se o programa
   insistir (menu em laco ou recursivo esperando uma resposta que nao vira),
   encerra com mensagem em vez de ficar preso. */
#define RT_MAX_ACCEPT_SEM_ENTRADA 10
static int rt_accept_sem_entrada;

static void rt_aceitar(Campo c) {
  fflush(stdout);
  char linha[4096];
  if (!fgets(linha, sizeof linha, stdin)) {
    linha[0] = '\0';
    if (++rt_accept_sem_entrada > RT_MAX_ACCEPT_SEM_ENTRADA)
      rt_abortar(0, "ACCEPT sem dados: a entrada padrao terminou e o programa continua pedindo "
                    "entrada (%d tentativas)", RT_MAX_ACCEPT_SEM_ENTRADA);
  }
  size_t n = strcspn(linha, "\r\n");
  linha[n] = '\0';
  if (c.a->tipo == '9' || c.a->tipo == 'E') {
    rt_guardar(c, rt_dec_texto((unsigned char *)linha, (int)n), 0, 0);
  } else {
    rt_copiar_texto(c, (unsigned char *)linha, (int)n);
  }
}

enum { RT_DATA, RT_DATA_LONGA, RT_DIA, RT_DIA_LONGO, RT_HORA, RT_DIA_SEMANA };

static void rt_aceitar_data(Campo c, int tipo) {
  time_t agora = time(NULL);
  struct tm *t = localtime(&agora);
  char buf[32];
  switch (tipo) {
    case RT_DATA: strftime(buf, sizeof buf, "%y%m%d", t); break;
    case RT_DATA_LONGA: strftime(buf, sizeof buf, "%Y%m%d", t); break;
    case RT_DIA: snprintf(buf, sizeof buf, "%02d%03d", t->tm_year % 100, t->tm_yday + 1); break;
    case RT_DIA_LONGO: snprintf(buf, sizeof buf, "%04d%03d", t->tm_year + 1900, t->tm_yday + 1); break;
    case RT_HORA: strftime(buf, sizeof buf, "%H%M%S00", t); break;
    default: snprintf(buf, sizeof buf, "%d", t->tm_wday == 0 ? 7 : t->tm_wday); break;
  }
  rt_mover(c, RT_LIT(buf, (int)strlen(buf)));
}

/* ------------------------------------------------------------------ */
/* Funcoes intrinsecas                                                 */
/* ------------------------------------------------------------------ */

/* Resultados alfanumericos ficam num anel de buffers temporarios. */
static unsigned char *rt_temporario(int n) {
  static unsigned char *anel[16];
  static int prox;
  prox = (prox + 1) % 16;
  free(anel[prox]);
  anel[prox] = malloc(n + 1);
  return anel[prox];
}

static Campo rt_f_maiusculas(Campo c, int maiusculas) {
  unsigned char *t = rt_temporario(c.tam);
  for (int i = 0; i < c.tam; i++) t[i] = (unsigned char)(maiusculas ? toupper(c.d[i]) : tolower(c.d[i]));
  return RT_LIT(t, c.tam);
}

static Campo rt_texto_de(Campo c) {
  /* numerico DISPLAY usado como texto: seus digitos */
  if (c.a->tipo == '9') {
    unsigned char *t = rt_temporario(c.tam);
    int n = rt_digitos_campo(c, t);
    return RT_LIT(t, n);
  }
  return c;
}

static Campo rt_f_inverter(Campo c) {
  unsigned char *t = rt_temporario(c.tam);
  for (int i = 0; i < c.tam; i++) t[i] = c.d[c.tam - 1 - i];
  return RT_LIT(t, c.tam);
}

/* modo: 0 ambos, 1 LEADING, 2 TRAILING */
static Campo rt_f_aparar(Campo c, int modo) {
  int ini = 0, fim = c.tam;
  if (modo != 2) while (ini < fim && c.d[ini] == ' ') ini++;
  if (modo != 1) while (fim > ini && c.d[fim - 1] == ' ') fim--;
  if (fim == ini) return RT_LIT(" ", 1); /* GnuCOBOL devolve um espaco */
  return RT_LIT(c.d + ini, fim - ini);
}

static Campo rt_f_concatenar(int n, Campo *partes) {
  int total = 0;
  for (int i = 0; i < n; i++) total += partes[i].tam;
  unsigned char *t = rt_temporario(total);
  int k = 0;
  for (int i = 0; i < n; i++) {
    memcpy(t + k, partes[i].d, partes[i].tam);
    k += partes[i].tam;
  }
  return RT_LIT(t, total);
}

static Campo rt_f_data_atual(void) {
  unsigned char *t = rt_temporario(21);
  time_t agora = time(NULL);
  struct tm *tm = localtime(&agora);
  long fuso = tm->tm_gmtoff / 60;
  char buf[32];
  snprintf(buf, sizeof buf, "%04d%02d%02d%02d%02d%02d00%c%02ld%02ld", tm->tm_year + 1900,
           tm->tm_mon + 1, tm->tm_mday, tm->tm_hour, tm->tm_min, tm->tm_sec,
           fuso < 0 ? '-' : '+', labs(fuso) / 60, labs(fuso) % 60);
  memcpy(t, buf, 21);
  return RT_LIT(t, 21);
}

static Campo rt_f_caractere(Dec n) {
  unsigned char *t = rt_temporario(1);
  t[0] = (unsigned char)(rt_inteiro(n) - 1);
  return RT_LIT(t, 1);
}

static Dec rt_f_max(int n, Dec *v, int maximo) {
  Dec r = v[0];
  for (int i = 1; i < n; i++) {
    int c = rt_compara_num(v[i], r);
    if (maximo ? c > 0 : c < 0) r = v[i];
  }
  return r;
}

static Dec rt_f_soma(int n, Dec *v) {
  Dec r = RT_DEC(0, 0);
  for (int i = 0; i < n; i++) r = rt_soma(r, v[i]);
  return r;
}

static Dec rt_f_inteiro(Dec v) { /* maior inteiro <= v */
  Dec r = rt_reduzir(v, 0);
  if (rt_compara_num(r, v) > 0) r.m -= 1;
  return r;
}

static Dec rt_f_mod(Dec a, Dec b) {
  /* MOD(a, b) = a - b * INTEGER(a / b) */
  Dec q = rt_divide(a, b);
  return rt_subtrai(a, rt_multiplica(b, rt_f_inteiro(q)));
}

static Dec rt_f_resto(Dec a, Dec b) {
  /* REM(a, b) = a - b * INTEGER-PART(a / b) */
  Dec q = rt_divide(a, b);
  return rt_subtrai(a, rt_multiplica(b, rt_reduzir(q, 0)));
}

static Dec rt_f_fatorial(Dec a) {
  Dec r = RT_DEC(1, 0);
  for (long long i = 2; i <= rt_inteiro(a); i++) r = rt_multiplica(r, RT_DEC(i, 0));
  return r;
}

static Dec rt_f_aleatorio(int com_semente, Dec semente) {
  static int iniciado;
  if (com_semente) {
    srand((unsigned)rt_inteiro(semente));
    iniciado = 1;
  } else if (!iniciado) {
    srand((unsigned)time(NULL));
    iniciado = 1;
  }
  return rt_divide(RT_DEC(rand(), 0), RT_DEC((long long)RAND_MAX + 1, 0));
}

/* Dias desde 31/12/1600 (INTEGER-OF-DATE). */
static int rt_bissexto(int a) { return (a % 4 == 0 && a % 100 != 0) || a % 400 == 0; }

static Dec rt_f_inteiro_da_data(Dec data) {
  long long d = rt_inteiro(data);
  int ano = (int)(d / 10000), mes = (int)(d / 100 % 100), dia = (int)(d % 100);
  static const int acum[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
  long long dias = 0;
  for (int a = 1601; a < ano; a++) dias += rt_bissexto(a) ? 366 : 365;
  if (mes < 1 || mes > 12) return RT_DEC(0, 0);
  dias += acum[mes - 1] + dia + (mes > 2 && rt_bissexto(ano));
  return RT_DEC(dias, 0);
}

static Dec rt_f_data_do_inteiro(Dec n) {
  long long dias = rt_inteiro(n);
  int ano = 1601;
  while (dias > (rt_bissexto(ano) ? 366 : 365)) {
    dias -= rt_bissexto(ano) ? 366 : 365;
    ano++;
  }
  static const int dm[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  int mes = 0;
  while (mes < 12) {
    int d = dm[mes] + (mes == 1 && rt_bissexto(ano));
    if (dias <= d) break;
    dias -= d;
    mes++;
  }
  return RT_DEC((long long)ano * 10000 + (mes + 1) * 100 + dias, 0);
}

/* ------------------------------------------------------------------ */
/* STRING, UNSTRING e INSPECT                                          */
/* ------------------------------------------------------------------ */

static int rt_procurar(const unsigned char *s, int n, Campo padrao, int de) {
  if (padrao.tam <= 0) return -1;
  for (int i = de; i + padrao.tam <= n; i++) {
    if (!memcmp(s + i, padrao.d, padrao.tam)) return i;
  }
  return -1;
}

/* delimitadores[i].tam == 0: DELIMITED BY SIZE. Devolve 1 em OVERFLOW. */
static int rt_string(Campo alvo, Campo *ponteiro, int n, Campo *valores, Campo *delimitadores,
                     int linha) {
  (void)linha;
  long pos = ponteiro ? (long)rt_inteiro(rt_valor(*ponteiro)) : 1;
  if (pos < 1 || pos > alvo.tam) return 1;
  int estouro = 0;
  for (int i = 0; i < n && !estouro; i++) {
    Campo v = rt_texto_de(valores[i]);
    int tam = v.tam;
    if (delimitadores[i].tam > 0) {
      Campo d = delimitadores[i];
      int achado = rt_procurar(v.d, v.tam, d, 0);
      if (achado >= 0) tam = achado;
    }
    for (int k = 0; k < tam; k++) {
      if (pos > alvo.tam) {
        estouro = 1;
        break;
      }
      alvo.d[pos - 1] = v.d[k];
      pos++;
    }
  }
  if (ponteiro) rt_guardar(*ponteiro, RT_DEC(pos, 0), 0, 0);
  return estouro;
}

static int rt_unstring(Campo origem, int nd, Campo *delims, int *todos, int na, Campo *alvos,
                       Campo **delim_em, Campo **contadores, Campo *ponteiro, Campo *contagem) {
  Campo o = rt_texto_de(origem);
  long pos = ponteiro ? (long)rt_inteiro(rt_valor(*ponteiro)) - 1 : 0;
  if (pos < 0 || pos >= o.tam) return 1;
  long preenchidos = 0;
  for (int t = 0; t < na && pos < o.tam; t++) {
    int ini = (int)pos, fim, prox, qual = -1;
    if (nd == 0) {
      fim = ini + alvos[t].tam;
      if (fim > o.tam) fim = o.tam;
      prox = fim;
    } else {
      fim = o.tam;
      for (int d = 0; d < nd; d++) {
        int achado = rt_procurar(o.d, o.tam, delims[d], ini);
        if (achado >= 0 && achado < fim) {
          fim = achado;
          qual = d;
        }
      }
      prox = fim;
      if (qual >= 0) {
        prox = fim + delims[qual].tam;
        if (todos[qual]) {
          while (prox + delims[qual].tam <= o.tam &&
                 !memcmp(o.d + prox, delims[qual].d, delims[qual].tam)) prox += delims[qual].tam;
        }
      }
    }
    rt_mover(alvos[t], RT_LIT(o.d + ini, fim - ini));
    if (delim_em[t]) {
      if (qual >= 0) rt_mover(*delim_em[t], RT_LIT(delims[qual].d, delims[qual].tam));
      else rt_mover(*delim_em[t], RT_FIG(" ", 1));
    }
    if (contadores[t]) rt_guardar(*contadores[t], RT_DEC(fim - ini, 0), 0, 0);
    preenchidos++;
    pos = prox;
  }
  if (ponteiro) rt_guardar(*ponteiro, RT_DEC(pos + 1, 0), 0, 0);
  if (contagem) rt_guardar(*contagem, rt_soma(rt_valor(*contagem), RT_DEC(preenchidos, 0)), 0, 0);
  return pos < o.tam;
}

enum { RT_CARACTERES, RT_TODOS, RT_INICIAIS, RT_PRIMEIRO };

typedef struct {
  int tipo;
  Campo *contador;  /* TALLYING */
  int tem_valor;
  Campo valor;
  int tem_por;
  Campo por;        /* REPLACING */
  int limite;       /* 0, 1 BEFORE, 2 AFTER */
  Campo limite_valor;
} RtInspecao;

static void rt_regiao(Campo alvo, int limite, Campo valor, int *ini, int *fim) {
  *ini = 0;
  *fim = alvo.tam;
  if (limite == 0) return;
  int achado = rt_procurar(alvo.d, alvo.tam, valor, 0);
  if (limite == 1) {
    if (achado >= 0) *fim = achado;
  } else {
    *ini = achado >= 0 ? achado + valor.tam : alvo.tam;
  }
}

static void rt_inspect(Campo alvo, int n, RtInspecao *cl) {
  int ini[32], fim[32], proximo_inicial[32], usado[32];
  if (n > 32) n = 32;
  for (int i = 0; i < n; i++) {
    rt_regiao(alvo, cl[i].limite, cl[i].limite_valor, &ini[i], &fim[i]);
    proximo_inicial[i] = ini[i];
    usado[i] = 0;
    if (cl[i].tem_valor && cl[i].valor.a->tipo == 'F' && cl[i].valor.tam == 0)
      cl[i].valor = RT_FIG(" ", 1);
  }
  int pos = 0;
  while (pos < alvo.tam) {
    int avancou = 0;
    for (int i = 0; i < n; i++) {
      if (pos < ini[i] || pos >= fim[i]) continue;
      int tam = cl[i].tipo == RT_CARACTERES ? 1 : cl[i].valor.tam;
      if (pos + tam > fim[i]) continue;
      if (cl[i].tipo == RT_INICIAIS && pos != proximo_inicial[i]) continue;
      if (cl[i].tipo == RT_PRIMEIRO && usado[i]) continue;
      if (cl[i].tipo != RT_CARACTERES) {
        int igual = 1;
        for (int k = 0; k < tam; k++) {
          if (alvo.d[pos + k] != cl[i].valor.d[k]) {
            igual = 0;
            break;
          }
        }
        if (!igual) {
          if (cl[i].tipo == RT_INICIAIS) proximo_inicial[i] = -1;
          continue;
        }
      }
      if (cl[i].contador) {
        rt_guardar(*cl[i].contador, rt_soma(rt_valor(*cl[i].contador), RT_DEC(1, 0)), 0, 0);
      }
      if (cl[i].tem_por) {
        for (int k = 0; k < tam; k++) {
          alvo.d[pos + k] = cl[i].por.tam ? cl[i].por.d[k % cl[i].por.tam] : ' ';
        }
      }
      usado[i] = 1;
      if (cl[i].tipo == RT_INICIAIS) proximo_inicial[i] = pos + tam;
      pos += tam;
      avancou = 1;
      break;
    }
    if (!avancou) pos++;
  }
}

static void rt_converter(Campo alvo, Campo de, Campo para, int limite, Campo valor) {
  int ini, fim;
  rt_regiao(alvo, limite, valor, &ini, &fim);
  for (int i = ini; i < fim; i++) {
    for (int k = 0; k < de.tam; k++) {
      if (alvo.d[i] == de.d[k]) {
        alvo.d[i] = para.tam ? para.d[para.a->tipo == 'F' ? k % para.tam : (k < para.tam ? k : para.tam - 1)] : ' ';
        break;
      }
    }
  }
}

/* ------------------------------------------------------------------ */
/* Arquivos                                                            */
/* ------------------------------------------------------------------ */

enum { RT_SEQUENCIAL, RT_LINHA, RT_INDEXADO, RT_RELATIVO };
enum { RT_ENTRADA, RT_SAIDA, RT_ES, RT_EXTENSAO };

typedef struct Arquivo {
  const char *nome;      /* nome no programa (SELECT) */
  const char *destino;   /* ASSIGN TO */
  int destino_variavel;  /* ASSIGN TO item de dados */
  Campo destino_campo;
  int organizacao;
  int opcional;
  unsigned char *registro;
  int tam_registro;
  int tem_status;
  Campo status;
  FILE *f;
  int aberto, modo, fim, ausente;
  long ultima_pos;
  int ultimo_tam;
  struct Arquivo *proximo;
} Arquivo;

static Arquivo *rt_arquivos;

static void rt_status(Arquivo *a, const char *codigo, int linha, const char *mensagem) {
  if (a->tem_status) rt_mover(a->status, RT_LIT(codigo, 2));
  if (codigo[0] >= '3' && !a->tem_status) {
    rt_abortar(linha, "arquivo %s (%s): %s (status %s)", a->nome, a->destino, mensagem, codigo);
  }
}

static void rt_abrir(Arquivo *a, int modo, int linha) {
  if (a->aberto) {
    rt_status(a, "41", linha, "arquivo ja aberto");
    return;
  }
  static char caminho[1024];
  const char *nome = a->destino;
  if (a->destino_variavel) {
    int n = a->destino_campo.tam;
    while (n > 0 && a->destino_campo.d[n - 1] == ' ') n--;
    snprintf(caminho, sizeof caminho, "%.*s", n, a->destino_campo.d);
    nome = caminho;
  } else {
    char var[300];
    snprintf(var, sizeof var, "DD_%s", nome);
    if (getenv(var)) nome = getenv(var);
    else if (getenv(a->destino) && strchr(a->destino, '.') == NULL) nome = getenv(a->destino);
  }
  const char *m = modo == RT_ENTRADA ? "rb" : modo == RT_SAIDA ? "wb" : modo == RT_ES ? "r+b" : "ab";
  a->f = fopen(nome, m);
  a->ausente = 0;
  if (!a->f && (modo == RT_ENTRADA || modo == RT_ES) && a->opcional) {
    a->ausente = 1;
    a->aberto = 1;
    a->modo = modo;
    a->fim = 1;
    rt_status(a, "05", linha, "");
    return;
  }
  if (!a->f && modo == RT_EXTENSAO) a->f = fopen(nome, "wb");
  if (!a->f) {
    rt_status(a, modo == RT_ENTRADA || modo == RT_ES ? "35" : "37", linha,
              modo == RT_ENTRADA || modo == RT_ES ? "arquivo nao encontrado"
                                                  : "nao foi possivel abrir");
    return;
  }
  a->aberto = 1;
  a->modo = modo;
  a->fim = 0;
  rt_status(a, "00", linha, "");
}

static void rt_fechar(Arquivo *a, int linha) {
  if (!a->aberto) {
    rt_status(a, "42", linha, "arquivo nao esta aberto");
    return;
  }
  if (a->f) fclose(a->f);
  a->f = NULL;
  a->aberto = 0;
  rt_status(a, "00", linha, "");
}

/* Devolve 0 se leu, 1 no fim do arquivo, 2 em erro. */
static int rt_ler(Arquivo *a, int linha) {
  if (!a->aberto || (a->modo != RT_ENTRADA && a->modo != RT_ES)) {
    rt_status(a, "47", linha, "READ sem OPEN INPUT ou I-O");
    return 2;
  }
  if (a->fim || a->ausente || !a->f) {
    a->fim = 1;
    rt_status(a, "10", linha, "");
    return 1;
  }
  a->ultima_pos = ftell(a->f);
  if (a->organizacao == RT_LINHA) {
    int c, n = 0, leu = 0;
    while ((c = fgetc(a->f)) != EOF) {
      leu = 1;
      if (c == '\n') break;
      if (c == '\r') continue;
      if (n < a->tam_registro) a->registro[n++] = (unsigned char)c;
    }
    if (!leu) {
      a->fim = 1;
      rt_status(a, "10", linha, "");
      return 1;
    }
    memset(a->registro + n, ' ', a->tam_registro - n);
    a->ultimo_tam = n;
  } else {
    size_t n = fread(a->registro, 1, a->tam_registro, a->f);
    if (n == 0) {
      a->fim = 1;
      rt_status(a, "10", linha, "");
      return 1;
    }
    if ((int)n < a->tam_registro) memset(a->registro + n, ' ', a->tam_registro - n);
    a->ultimo_tam = (int)n;
  }
  rt_status(a, "00", linha, "");
  return 0;
}

/* avanco: 0 normal; 1 BEFORE n; 2 AFTER n. */
static int rt_escrever(Arquivo *a, Campo registro, int avanco, long linhas, int pagina, int linha) {
  if (!a->aberto || a->modo == RT_ENTRADA) {
    rt_status(a, "48", linha, "WRITE sem OPEN OUTPUT, I-O ou EXTEND");
    return 2;
  }
  if (a->organizacao == RT_LINHA) {
    int n = registro.tam;
    while (n > 0 && registro.d[n - 1] == ' ') n--;
    if (avanco == 2) {
      if (pagina) fputc('\f', a->f);
      else for (long i = 1; i < linhas; i++) fputc('\n', a->f);
    }
    fwrite(registro.d, 1, n, a->f);
    if (avanco == 1) {
      if (pagina) fputs("\n\f", a->f);
      else for (long i = 0; i < (linhas > 0 ? linhas : 1); i++) fputc('\n', a->f);
    } else {
      fputc('\n', a->f);
    }
  } else {
    fwrite(registro.d, 1, registro.tam, a->f);
  }
  rt_status(a, "00", linha, "");
  return 0;
}

static int rt_regravar(Arquivo *a, Campo registro, int linha) {
  if (!a->aberto || a->modo != RT_ES || a->ultima_pos < 0) {
    rt_status(a, "43", linha, "REWRITE sem READ anterior em arquivo I-O");
    return 2;
  }
  long volta = ftell(a->f);
  fseek(a->f, a->ultima_pos, SEEK_SET);
  if (a->organizacao == RT_LINHA) {
    /* Mantem o tamanho da linha lida. */
    int n = a->ultimo_tam;
    for (int i = 0; i < n; i++) fputc(i < registro.tam ? registro.d[i] : ' ', a->f);
  } else {
    fwrite(registro.d, 1, registro.tam, a->f);
  }
  fflush(a->f);
  fseek(a->f, volta, SEEK_SET);
  rt_status(a, "00", linha, "");
  return 0;
}

static void rt_registrar(Arquivo *a) {
  a->ultima_pos = -1;
  a->proximo = rt_arquivos;
  rt_arquivos = a;
}

/* ------------------------------------------------------------------ */
/* Inicio e fim                                                        */
/* ------------------------------------------------------------------ */

static void rt_parar(int codigo) {
  fflush(stdout);
  for (Arquivo *a = rt_arquivos; a; a = a->proximo) {
    if (a->f) fclose(a->f);
    a->f = NULL;
  }
  exit(codigo);
}

static void rt_iniciar(const char *programa, int virgula) {
  rt_programa = programa;
  rt_virgula = virgula;
}
