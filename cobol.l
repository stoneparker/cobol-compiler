%{
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "parser.h"
#include "semantico.h"
#include "gerador.h"
#include "origem.h"
#include <ctype.h>
#include <stdarg.h>
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <sys/wait.h>

static const char *fonte = "<stdin>";

/* Layout de colunas do formato fixo (especificacao, secao 2.1):
  1-6   area de sequencia
  7     indicador
  8-11  Area A
  12-72 Area B
  73-80 area de identificacao (ignorada) */
#define COLUNA_INDICADOR 7
#define COLUNA_INICIO_AREA_A 8
#define COLUNA_FIM_AREA_A 11
#define COLUNA_INICIO_AREA_B 12
#define COLUNA_FIM_AREA_B 72
#define COLUNA_FIM_LINHA 80

#define TAMANHO_MAXIMO_TEXTO 1000000

int quantidade_de_erros = 0;

char texto_normalizado[TAMANHO_MAXIMO_TEXTO + 1];
int linha_de_origem[TAMANHO_MAXIMO_TEXTO];
int coluna_de_origem[TAMANHO_MAXIMO_TEXTO];
int tamanho_texto = 0;

int caracteres_consumidos = 0;
int linha_do_token = 0;
int coluna_do_token = 0;

void registrar_posicao_do_token(int tamanho_do_lexema) {
  linha_do_token = linha_de_origem[caracteres_consumidos];
  coluna_do_token = coluna_de_origem[caracteres_consumidos];
  caracteres_consumidos = caracteres_consumidos + tamanho_do_lexema;
}

#define YY_USER_ACTION registrar_posicao_do_token(yyleng);

const char *nomes_dos_tokens[] = {
  "IDENTIFICATION",
  "ENVIRONMENT",
  "DATA",
  "PROCEDURE",
  "DIVISION",
  "SECTION",
  "DISPLAY",
  "ACCEPT",
  "PERFORM",
  "STOP",
  "RUN",
  "IF",
  "ELSE",
  "MOVE",
  "NUMERICO",
  "STRING",
  "IDENTIFICADOR",
  "PONTO",
  "VIRGULA",
  "PONTO_VIRGULA",
  "ABRE_PARENTESES",
  "FECHA_PARENTESES",
  "IGUAL",
  "MULTIPLICACAO",
  "MAIS",
  "MENOS",
  "DIVISAO",
  "MENOR_QUE",
  "MAIOR_QUE",
  "POTENCIA",
  "RESERVADA",
  "FIGURA",
  "DOIS_PONTOS"
};

const char *nome_token(int token) {
  return nomes_dos_tokens[token - IDENTIFICATION];
}

%}

%option noyywrap
%option nounput
%option noinput
%option case-insensitive

/* Depois de PIC/PICTURE a cadeia da figura e um unico token (FIGURA):
   ela pode conter caracteres como - + . , $ que fora dela teriam outro
   significado. O ponto final que encerra a declaracao fica de fora. */
%x FIGURA_PIC

DIGITO [0-9]

%%

<FIGURA_PIC>[ \t\r\n]+
<FIGURA_PIC>IS { return RESERVADA; }
<FIGURA_PIC>[^ \t\r\n]*[^ \t\r\n.,;] { BEGIN(INITIAL); return FIGURA; }
<FIGURA_PIC>"." { BEGIN(INITIAL); return PONTO; }
<FIGURA_PIC>"," { BEGIN(INITIAL); return VIRGULA; }
<FIGURA_PIC>";" { BEGIN(INITIAL); return PONTO_VIRGULA; }

[ \t\r\n]+

"*>"[^\n]*

IDENTIFICATION { return IDENTIFICATION; }
ENVIRONMENT { return ENVIRONMENT; }
DATA { return DATA; }
PROCEDURE { return PROCEDURE; }
DIVISION { return DIVISION; }
SECTION { return SECTION; }
DISPLAY { return DISPLAY; }
ACCEPT { return ACCEPT; }
PERFORM { return PERFORM; }
STOP { return STOP; }
RUN { return RUN; }
IF { return IF; }
ELSE { return ELSE; }
MOVE { return MOVE; }

[+-]?{DIGITO}+("."{DIGITO}+)? { return NUMERICO; }
\"[^\"\n]*\" { return STRING; }
\'[^\'\n]*\' { return STRING; }

\"[^\"\n]* {
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: literal iniciado com aspas duplas e nao encerrado: '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, yytext);
  quantidade_de_erros++;
}

\'[^\'\n]* {
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: literal iniciado com aspa simples e nao encerrado: '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, yytext);
  quantidade_de_erros++;
}

[A-Z0-9]([A-Z0-9-]*[A-Z0-9])? {
  if (yyleng > 30) {
    fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador com mais de 30 caracteres: '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, yytext);
    quantidade_de_erros++;
  } else {
    if (!strcasecmp(yytext, "PIC") || !strcasecmp(yytext, "PICTURE")) BEGIN(FIGURA_PIC);
    return palavra_sintatica(yytext);
  }
}

-+[A-Z0-9]([A-Z0-9-]*[A-Z0-9])?-*|[A-Z0-9]([A-Z0-9-]*[A-Z0-9])?-+ {
  int inicia_com_hifen = yytext[0] == '-';
  int termina_com_hifen = yytext[yyleng - 1] == '-';
  const char *problema = "terminando com hifen";

  if (inicia_com_hifen && termina_com_hifen) {
    problema = "iniciando e terminando com hifen";
  } else if (inicia_com_hifen) {
    problema = "iniciando com hifen";
  }

  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador %s: '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, problema, yytext);
  quantidade_de_erros++;

  if (yyleng > 30) {
    fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador com mais de 30 caracteres: '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, yytext);
    quantidade_de_erros++;
  }
}

"." { return PONTO; }
"," { return VIRGULA; }
";" { return PONTO_VIRGULA; }
"(" { return ABRE_PARENTESES; }
":" { return DOIS_PONTOS; }
")" { return FECHA_PARENTESES; }
"=" { return IGUAL; }
"*" { return MULTIPLICACAO; }
"+" { return MAIS; }
"-" { return MENOS; }
"/" { return DIVISAO; }
"<" { return MENOR_QUE; }
">" { return MAIOR_QUE; }
"**" { return POTENCIA; }

. {
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: caractere invalido '%s'\n", origem_arquivo(linha_do_token), origem_linha(linha_do_token), coluna_do_token, yytext);
  quantidade_de_erros++;
}

%%
int dentro_literal = 0;
char aspa_literal = ' ';

void adicionar_caractere(char caractere, int numero_linha, int coluna) {
  if (tamanho_texto >= TAMANHO_MAXIMO_TEXTO) {
    fprintf(stderr, "Erro: arquivo grande demais (limite de %d caracteres)\n", TAMANHO_MAXIMO_TEXTO);
    exit(1);
  }

  texto_normalizado[tamanho_texto] = caractere;
  linha_de_origem[tamanho_texto] = numero_linha;
  coluna_de_origem[tamanho_texto] = coluna;
  tamanho_texto++;
  texto_normalizado[tamanho_texto] = '\0';
}

void adicionar_trecho_codigo(const char linha[], int inicio, int fim, int numero_linha) {
  for (int coluna = inicio; coluna <= fim; coluna++) {
    char caractere = linha[coluna - 1];

    adicionar_caractere(caractere, numero_linha, coluna);

    if (dentro_literal) {
      if (caractere == aspa_literal) {
          dentro_literal = 0;
      }
    } else if (caractere == '"' || caractere == '\'') {
      dentro_literal = 1;
      aspa_literal = caractere;
    }
  }
}

void completar_ate_area_b(int ultima_coluna_lida, int numero_linha) {
    int coluna = ultima_coluna_lida + 1;

    if (coluna < COLUNA_INICIO_AREA_A) {
      coluna = COLUNA_INICIO_AREA_A;
    }

    while (coluna <= COLUNA_FIM_AREA_B) {
      adicionar_caractere(' ', numero_linha, coluna);
      coluna++;
    }
}

// LEITURA DO ARQUIVO
int ler_linha(FILE *arquivo, char linha[]) {
  int caractere = fgetc(arquivo);
  int colunas_lidas = 0;
  int leu = 0;

  while (caractere != EOF && caractere != '\n') {
    leu = 1;

    if (caractere == '\t') {
      do {
        if (colunas_lidas < COLUNA_FIM_LINHA) {
          linha[colunas_lidas] = ' ';
        }
        colunas_lidas++;
      } while (colunas_lidas % 8 != 0);
    } else if (caractere != '\r') {
      if (colunas_lidas < COLUNA_FIM_LINHA) {
        linha[colunas_lidas] = caractere;
      }
      colunas_lidas++;
    }

    caractere = fgetc(arquivo);
  }

  if (colunas_lidas > COLUNA_FIM_LINHA) {
    colunas_lidas = COLUNA_FIM_LINHA;
  }

  linha[colunas_lidas] = '\0';

  if (caractere == EOF && !leu) {
    return 0;
  }

  return 1;
}

// EXIBE SEPARAÇÃO DE COLUNAS
void copiar_colunas(const char linha[], int inicio, int fim, char destino[]) {
  int tamanho_linha = strlen(linha);
  int posicao = 0;

  for (int coluna = inicio; coluna <= fim; coluna++) {
    if (coluna <= tamanho_linha) {
      destino[posicao] = linha[coluna - 1];
    } else {
      destino[posicao] = ' ';
    }

    posicao++;
  }

  destino[posicao] = '\0';
}

void mostrar_cabecalho_colunas(void) {
    printf("=== SEPARACAO DE COLUNAS (formato fixo) ===\n");
    printf("%4s | %-6s | %s | %-4s | %-61s | %-8s | %s\n",
           "Lin", "1-6", "7", "8-11", "12-72", "73-80", "Tipo");
    printf("%4s | %-6s | %s | %-4s | %-61s | %-8s |\n",
           "", "Seq", "I", "A", "B", "Ident");
    printf("-----+--------+---+------+"
           "---------------------------------------------------------------"
           "+----------+------------\n");
}

void mostrar_linha(int numero_linha, const char linha[], const char *tipo) {
  char sequencia[7];
  char indicador[2];
  char area_a[5];
  char area_b[62];
  char identificacao[9];

  copiar_colunas(linha, 1, 6, sequencia);
  copiar_colunas(linha, COLUNA_INDICADOR, COLUNA_INDICADOR, indicador);
  copiar_colunas(linha, COLUNA_INICIO_AREA_A, COLUNA_FIM_AREA_A, area_a);
  copiar_colunas(linha, COLUNA_INICIO_AREA_B, COLUNA_FIM_AREA_B, area_b);
  copiar_colunas(linha, COLUNA_FIM_AREA_B + 1, COLUNA_FIM_LINHA, identificacao);

  if (numero_linha >= ORIGEM_BASE) {
    /* Linha de copybook: numero local e nome do arquivo de origem. */
    char *copia = strdup(origem_arquivo(numero_linha));
    printf("%4d | %s | %s | %s | %s | %s | %s [%s]\n", origem_linha(numero_linha), sequencia,
           indicador, area_a, area_b, identificacao, tipo, copia ? basename(copia) : "?");
    free(copia);
    return;
  }
  printf("%4d | %s | %s | %s | %s | %s | %s\n", numero_linha, sequencia, indicador, area_a, area_b, identificacao, tipo);
}

int area_vazia(const char linha[], int ultima_coluna) {
  for (int coluna = COLUNA_INICIO_AREA_A; coluna <= ultima_coluna; coluna++) {
    if (linha[coluna - 1] != ' ') {
      return 0;
    }
  }

  return 1;
}

/* ===================== COPY (secao 6) =====================
   "COPY nome [OF|IN biblioteca] [SUPPRESS] [REPLACING a BY b ...]."
   interrompe a leitura do arquivo atual e inclui o copybook no texto,
   linha a linha, pelo mesmo pre-processamento de formato fixo. Cada linha
   incluida guarda sua origem (origem.h), entao tokens e diagnosticos
   apontam o arquivo e a linha do copybook. */
#define MAX_DIRETORIOS_COPY 32
#define PROFUNDIDADE_MAXIMA_COPY 16
#define TAMANHO_MAXIMO_COPY 8192

static const char *diretorios_copy[MAX_DIRETORIOS_COPY]; /* -I */
static int total_diretorios_copy;
static char diretorio_atual[PATH_MAX] = ".";  /* pasta do arquivo sendo lido */
static char abertos_copy[PROFUNDIDADE_MAXIMA_COPY + 1][PATH_MAX]; /* pilha */
static int profundidade_copy;

static int copy_ativo;                      /* COPY lido, sem o ponto final */
static char copy_texto[TAMANHO_MAXIMO_COPY];
static int copy_tamanho, copy_linha, copy_coluna;
static int copy_literal;                    /* aspa do literal aberto, ou 0 */
static int copy_pseudo;                     /* dentro de ==...== */

void classificar_linha(const char linha[], int numero_linha);

static void erro_copy(int linha, int coluna, const char *formato, ...) {
  va_list args;
  fprintf(stderr, "%s:%d:%d: erro de COPY: ", origem_arquivo(linha), origem_linha(linha), coluna);
  va_start(args, formato);
  vfprintf(stderr, formato, args);
  va_end(args);
  fputc('\n', stderr);
  quantidade_de_erros++;
}

static int caractere_de_palavra(int c) {
  return isalnum((unsigned char)c) || c == '-' || c == '_';
}

/* Coluna da palavra COPY fora de literais (0 se nao houver). */
static int achar_copy(const char linha[], int inicio, int ultima) {
  int aspa = 0;
  for (int coluna = inicio; coluna <= ultima; coluna++) {
    char c = linha[coluna - 1];
    if (aspa) {
      if (c == aspa) aspa = 0;
      continue;
    }
    if (c == '"' || c == '\'') {
      aspa = c;
      continue;
    }
    if (c == '*' && coluna < ultima && linha[coluna] == '>') return 0;
    if (coluna + 3 <= ultima && !strncasecmp(linha + coluna - 1, "COPY", 4) &&
        (coluna == inicio || !caractere_de_palavra(linha[coluna - 2])) &&
        (coluna + 4 > ultima || !caractere_de_palavra(linha[coluna + 3])))
      return coluna;
  }
  return 0;
}

/* Le a proxima palavra do comando COPY: literal, pseudo-texto ==...== (sem
   os delimitadores, com espacos normalizados) ou palavra. Devolve 0 no fim,
   'L' literal, 'P' pseudo-texto, 'W' palavra. */
static int proxima_parte_copy(const char **cursor, char *saida, size_t tamanho) {
  const char *p = *cursor;
  size_t n = 0;
  while (isspace((unsigned char)*p) || *p == ',' || *p == ';') p++;
  if (!*p) return 0;
  int tipo;
  if (p[0] == '=' && p[1] == '=') {
    tipo = 'P';
    p += 2;
    int espaco = 0;
    while (*p && !(p[0] == '=' && p[1] == '=')) {
      if (isspace((unsigned char)*p)) {
        espaco = n > 0;
      } else {
        if (espaco && n + 1 < tamanho) saida[n++] = ' ';
        espaco = 0;
        if (n + 1 < tamanho) saida[n++] = *p;
      }
      p++;
    }
    if (*p) p += 2;
  } else if (*p == '"' || *p == '\'') {
    tipo = 'L';
    char aspa = *p;
    if (n + 1 < tamanho) saida[n++] = *p;
    p++;
    while (*p && *p != aspa) {
      if (n + 1 < tamanho) saida[n++] = *p;
      p++;
    }
    if (*p) {
      if (n + 1 < tamanho) saida[n++] = *p;
      p++;
    }
  } else {
    tipo = 'W';
    while (*p && !isspace((unsigned char)*p) && *p != ',' && *p != ';') {
      if (n + 1 < tamanho) saida[n++] = *p;
      p++;
    }
  }
  saida[n] = '\0';
  *cursor = p;
  return tipo;
}

typedef struct {
  char de[512], para[512];
} SubstituicaoCopy;

/* Compara o padrao com o texto normalizado a partir de i; um espaco no
   padrao aceita qualquer sequencia de brancos. Devolve o tamanho casado. */
static int casar_padrao(int i, int fim, const char *padrao) {
  int inicio = i;
  int exato = padrao[0] == '"' || padrao[0] == '\'';
  for (int k = 0; padrao[k]; k++) {
    if (padrao[k] == ' ') {
      if (i >= fim || !isspace((unsigned char)texto_normalizado[i])) return 0;
      while (i < fim && isspace((unsigned char)texto_normalizado[i])) i++;
      continue;
    }
    if (i >= fim) return 0;
    char a = texto_normalizado[i], b = padrao[k];
    if (exato ? a != b : toupper((unsigned char)a) != toupper((unsigned char)b)) return 0;
    i++;
  }
  size_t n = strlen(padrao);
  if (n == 0) return 0;
  if (caractere_de_palavra(padrao[0]) && inicio > 0 &&
      caractere_de_palavra(texto_normalizado[inicio - 1]))
    return 0;
  if (caractere_de_palavra(padrao[n - 1]) && i < tamanho_texto &&
      caractere_de_palavra(texto_normalizado[i]))
    return 0;
  return i - inicio;
}

/* REPLACING: substitui no trecho [inicio, tamanho_texto) do texto ja
   normalizado. O texto novo herda a posicao do trecho substituido. */
static void aplicar_substituicoes(int inicio, const SubstituicaoCopy *subs, int total) {
  int fim = tamanho_texto;
  int capacidade = 2 * (fim - inicio) + 1024;
  char *texto = malloc((size_t)capacidade);
  int *linhas = malloc((size_t)capacidade * sizeof *linhas);
  int *colunas = malloc((size_t)capacidade * sizeof *colunas);
  if (!texto || !linhas || !colunas) {
    erro_copy(copy_linha, copy_coluna, "memoria insuficiente para REPLACING");
    free(texto);
    free(linhas);
    free(colunas);
    return;
  }
  int n = 0, aspa = 0;
  for (int i = inicio; i < fim;) {
    char c = texto_normalizado[i];
    int casou = 0;
    if (!aspa || c == aspa) {
      for (int s = 0; s < total && !casou; s++) {
        int tam = casar_padrao(i, fim, subs[s].de);
        if (!tam) continue;
        int extra = (int)strlen(subs[s].para);
        if (n + extra + 1 >= capacidade) break;
        for (int k = 0; k < extra; k++) {
          texto[n] = subs[s].para[k];
          linhas[n] = linha_de_origem[i];
          colunas[n] = coluna_de_origem[i];
          n++;
        }
        i += tam;
        casou = 1;
      }
    }
    if (casou) continue;
    if (c == '\n') aspa = 0;
    else if (aspa) {
      if (c == aspa) aspa = 0;
    } else if (c == '"' || c == '\'') aspa = c;
    if (n + 1 >= capacidade) break;
    texto[n] = c;
    linhas[n] = linha_de_origem[i];
    colunas[n] = coluna_de_origem[i];
    n++;
    i++;
  }
  if (inicio + n > TAMANHO_MAXIMO_TEXTO) {
    fprintf(stderr, "Erro: arquivo grande demais (limite de %d caracteres)\n", TAMANHO_MAXIMO_TEXTO);
    exit(1);
  }
  memcpy(texto_normalizado + inicio, texto, (size_t)n);
  memcpy(linha_de_origem + inicio, linhas, (size_t)n * sizeof *linhas);
  memcpy(coluna_de_origem + inicio, colunas, (size_t)n * sizeof *colunas);
  tamanho_texto = inicio + n;
  texto_normalizado[tamanho_texto] = '\0';
  free(texto);
  free(linhas);
  free(colunas);
}

static int arquivo_existe(const char *caminho) {
  struct stat info;
  return stat(caminho, &info) == 0 && S_ISREG(info.st_mode);
}

/* Procura o copybook: pasta do arquivo que tem o COPY, pasta irma com o nome
   do copybook (../NOME/, como em saida/NOME/NOME.cpy), pastas de -I, pastas
   da variavel COBCPY (separadas por ':') e a pasta atual; em cada uma tenta
   o nome puro e as extensoes usuais. */
static int localizar_copybook(const char *nome, const char *biblioteca, char *caminho) {
  static const char *extensoes[] = {"", ".cpy", ".CPY", ".cbl", ".CBL", ".cob", ".COB", ".copy",
                                    ".COPY"};
  const char *pastas[MAX_DIRETORIOS_COPY + 40];
  int total = 0;
  char cobcpy[PATH_MAX], irma[PATH_MAX];
  pastas[total++] = diretorio_atual;
  snprintf(irma, sizeof irma, "%.3800s/../%s", diretorio_atual, nome);
  if (nome[0] != '/') pastas[total++] = irma;
  for (int i = 0; i < total_diretorios_copy; i++) pastas[total++] = diretorios_copy[i];
  const char *ambiente = getenv("COBCPY");
  if (ambiente && *ambiente) {
    snprintf(cobcpy, sizeof cobcpy, "%s", ambiente);
    for (char *parte = strtok(cobcpy, ":"); parte && total < MAX_DIRETORIOS_COPY + 38;
         parte = strtok(NULL, ":"))
      pastas[total++] = parte;
  }
  pastas[total++] = ".";

  if (nome[0] == '/') {
    for (size_t e = 0; e < sizeof extensoes / sizeof *extensoes; e++) {
      snprintf(caminho, PATH_MAX, "%s%s", nome, extensoes[e]);
      if (arquivo_existe(caminho)) return 1;
    }
    return 0;
  }
  for (int i = 0; i < total; i++) {
    for (int com_biblioteca = biblioteca ? 1 : 0; com_biblioteca >= 0; com_biblioteca--) {
      for (size_t e = 0; e < sizeof extensoes / sizeof *extensoes; e++) {
        int n;
        if (com_biblioteca)
          n = snprintf(caminho, PATH_MAX, "%s/%s/%s%s", pastas[i], biblioteca, nome, extensoes[e]);
        else
          n = snprintf(caminho, PATH_MAX, "%s/%s%s", pastas[i], nome, extensoes[e]);
        if (n > 0 && n < PATH_MAX && arquivo_existe(caminho)) {
          if (!strncmp(caminho, "./", 2)) memmove(caminho, caminho + 2, strlen(caminho) - 1);
          return 1;
        }
      }
    }
  }
  return 0;
}

static void incluir_copybook(const char *caminho, const SubstituicaoCopy *subs, int total_subs) {
  int linha = copy_linha, coluna = copy_coluna;
  char real[PATH_MAX];
  if (!realpath(caminho, real)) snprintf(real, sizeof real, "%s", caminho);
  for (int i = 0; i < profundidade_copy; i++) {
    if (!strcmp(abertos_copy[i], real)) {
      erro_copy(linha, coluna, "inclusao recursiva do copybook '%s'", caminho);
      return;
    }
  }
  if (profundidade_copy >= PROFUNDIDADE_MAXIMA_COPY) {
    erro_copy(linha, coluna, "COPY aninhado em mais de %d niveis", PROFUNDIDADE_MAXIMA_COPY);
    return;
  }
  FILE *arquivo = fopen(caminho, "r");
  if (!arquivo) {
    erro_copy(linha, coluna, "nao foi possivel abrir o copybook '%s': %s", caminho,
              strerror(errno));
    return;
  }
  int indice = origem_registrar(caminho);
  if ((long)indice * ORIGEM_BASE > INT_MAX - ORIGEM_BASE) {
    erro_copy(linha, coluna, "copybooks demais");
    fclose(arquivo);
    return;
  }
  snprintf(abertos_copy[profundidade_copy++], PATH_MAX, "%s", real);
  char pasta_anterior[PATH_MAX];
  snprintf(pasta_anterior, sizeof pasta_anterior, "%s", diretorio_atual);
  char copia[PATH_MAX];
  snprintf(copia, sizeof copia, "%s", caminho);
  snprintf(diretorio_atual, sizeof diretorio_atual, "%s", dirname(copia));

  printf("---- COPY: inicio de %s (linha %d de %s) ----\n", caminho, origem_linha(linha),
         origem_arquivo(linha));
  int inicio = tamanho_texto;
  char texto[COLUNA_FIM_LINHA + 1];
  int numero = 0;
  while (ler_linha(arquivo, texto)) {
    numero++;
    if (numero >= ORIGEM_BASE) {
      erro_copy(linha, coluna, "copybook '%s' com linhas demais", caminho);
      break;
    }
    classificar_linha(texto, indice * ORIGEM_BASE + numero);
  }
  fclose(arquivo);
  if (copy_ativo) {
    erro_copy(copy_linha, copy_coluna, "COPY sem ponto final antes do fim do copybook");
    copy_ativo = 0;
  }
  dentro_literal = 0;
  if (total_subs) aplicar_substituicoes(inicio, subs, total_subs);
  printf("---- COPY: fim de %s ----\n", caminho);

  snprintf(diretorio_atual, sizeof diretorio_atual, "%s", pasta_anterior);
  profundidade_copy--;
}

/* Interpreta o texto acumulado do comando COPY e inclui o copybook. */
static void executar_copy(void) {
  char nome[PATH_MAX], biblioteca[PATH_MAX], parte[512];
  const char *cursor = copy_texto;
  int tem_biblioteca = 0;
  SubstituicaoCopy *subs = NULL;
  int total_subs = 0;

  int tipo = proxima_parte_copy(&cursor, nome, sizeof nome);
  if (tipo != 'W' && tipo != 'L') {
    erro_copy(copy_linha, copy_coluna, "esperado o nome do copybook depois de COPY");
    return;
  }
  if (tipo == 'L') {
    size_t n = strlen(nome);
    memmove(nome, nome + 1, n);
    if (n >= 2) nome[n - 2] = '\0';
  }
  const char *antes = cursor;
  tipo = proxima_parte_copy(&cursor, parte, sizeof parte);
  if (tipo == 'W' && (!strcasecmp(parte, "OF") || !strcasecmp(parte, "IN"))) {
    tipo = proxima_parte_copy(&cursor, biblioteca, sizeof biblioteca);
    if (tipo != 'W' && tipo != 'L') {
      erro_copy(copy_linha, copy_coluna, "esperado o nome da biblioteca depois de %s", parte);
      return;
    }
    if (tipo == 'L') {
      size_t n = strlen(biblioteca);
      memmove(biblioteca, biblioteca + 1, n);
      if (n >= 2) biblioteca[n - 2] = '\0';
    }
    tem_biblioteca = 1;
    antes = cursor;
    tipo = proxima_parte_copy(&cursor, parte, sizeof parte);
  }
  if (tipo == 'W' && !strcasecmp(parte, "SUPPRESS")) {
    antes = cursor;
    tipo = proxima_parte_copy(&cursor, parte, sizeof parte);
    if (tipo == 'W' && !strcasecmp(parte, "PRINTING")) {
      antes = cursor;
      tipo = proxima_parte_copy(&cursor, parte, sizeof parte);
    }
  }
  if (tipo == 'W' && !strcasecmp(parte, "REPLACING")) {
    for (;;) {
      SubstituicaoCopy s;
      antes = cursor;
      tipo = proxima_parte_copy(&cursor, s.de, sizeof s.de);
      if (!tipo) break;
      if (tipo == 'W' && (!strcasecmp(s.de, "LEADING") || !strcasecmp(s.de, "TRAILING"))) {
        erro_copy(copy_linha, copy_coluna, "REPLACING %s nao suportado", s.de);
        free(subs);
        return;
      }
      if (tipo == 'P' && !s.de[0]) {
        erro_copy(copy_linha, copy_coluna, "pseudo-texto vazio antes de BY no REPLACING");
        free(subs);
        return;
      }
      tipo = proxima_parte_copy(&cursor, parte, sizeof parte);
      if (tipo != 'W' || strcasecmp(parte, "BY")) {
        erro_copy(copy_linha, copy_coluna, "esperado BY depois de '%s' no REPLACING", s.de);
        free(subs);
        return;
      }
      tipo = proxima_parte_copy(&cursor, s.para, sizeof s.para);
      if (!tipo) {
        erro_copy(copy_linha, copy_coluna, "esperado o texto novo depois de BY no REPLACING");
        free(subs);
        return;
      }
      SubstituicaoCopy *mais = realloc(subs, (size_t)(total_subs + 1) * sizeof *mais);
      if (!mais) break;
      subs = mais;
      subs[total_subs++] = s;
    }
    if (!total_subs) {
      erro_copy(copy_linha, copy_coluna, "REPLACING sem pares 'texto BY texto'");
      return;
    }
  } else if (tipo) {
    while (isspace((unsigned char)*antes)) antes++;
    erro_copy(copy_linha, copy_coluna, "texto inesperado no comando COPY: '%.40s'", antes);
    return;
  }

  char caminho[PATH_MAX];
  if (!localizar_copybook(nome, tem_biblioteca ? biblioteca : NULL, caminho)) {
    erro_copy(copy_linha, copy_coluna,
              "copybook '%s' nao encontrado (procurado em %s, nas pastas de -I e COBCPY e na "
              "pasta atual, com as extensoes .cpy, .cbl, .cob)",
              nome, diretorio_atual);
  } else {
    incluir_copybook(caminho, subs, total_subs);
  }
  free(subs);
}

/* Acumula o comando COPY ate o ponto final (fora de literal e de ==...==,
   seguido de branco ou do fim da linha). Devolve a coluna seguinte. */
static int continuar_copy(const char linha[], int coluna, int ultima) {
  for (; coluna <= ultima; coluna++) {
    char c = linha[coluna - 1];
    if (copy_literal) {
      if (c == copy_literal) copy_literal = 0;
    } else if (copy_pseudo) {
      if (c == '=' && coluna < ultima && linha[coluna] == '=') {
        copy_pseudo = 0;
        if (copy_tamanho + 2 < TAMANHO_MAXIMO_COPY) {
          copy_texto[copy_tamanho++] = '=';
          copy_texto[copy_tamanho++] = '=';
        }
        coluna++;
        continue;
      }
    } else if (c == '"' || c == '\'') {
      copy_literal = c;
    } else if (c == '=' && coluna < ultima && linha[coluna] == '=') {
      copy_pseudo = 1;
      if (copy_tamanho + 2 < TAMANHO_MAXIMO_COPY) {
        copy_texto[copy_tamanho++] = '=';
        copy_texto[copy_tamanho++] = '=';
      }
      coluna++;
      continue;
    } else if (c == '.' && (coluna == ultima || isspace((unsigned char)linha[coluna]))) {
      copy_texto[copy_tamanho] = '\0';
      copy_ativo = 0;
      executar_copy();
      return coluna + 1;
    }
    if (copy_tamanho + 1 < TAMANHO_MAXIMO_COPY) copy_texto[copy_tamanho++] = c;
  }
  if (copy_tamanho + 1 < TAMANHO_MAXIMO_COPY) copy_texto[copy_tamanho++] = ' ';
  return coluna;
}

void adicionar_linha_de_codigo(const char linha[], int ultima_coluna, int numero_linha) {
  dentro_literal = 0;

  adicionar_caractere('\n', numero_linha, 0);
  int coluna = COLUNA_INICIO_AREA_A;
  while (coluna <= ultima_coluna) {
    if (copy_ativo) {
      coluna = continuar_copy(linha, coluna, ultima_coluna);
      if (coluna <= ultima_coluna) adicionar_caractere(' ', numero_linha, coluna);
      continue;
    }
    int inicio_copy = achar_copy(linha, coluna, ultima_coluna);
    if (!inicio_copy) {
      adicionar_trecho_codigo(linha, coluna, ultima_coluna, numero_linha);
      break;
    }
    adicionar_trecho_codigo(linha, coluna, inicio_copy - 1, numero_linha);
    copy_ativo = 1;
    copy_tamanho = 0;
    copy_literal = 0;
    copy_pseudo = 0;
    copy_linha = numero_linha;
    copy_coluna = inicio_copy;
    coluna = inicio_copy + 4;
  }

  if (dentro_literal) {
    completar_ate_area_b(ultima_coluna, numero_linha);
  }
}

void processar_linha(const char linha[], int ultima_coluna, int numero_linha) {
  if (area_vazia(linha, ultima_coluna)) {
    mostrar_linha(numero_linha, linha, "vazia");
  } else {
    mostrar_linha(numero_linha, linha, "codigo");
  }

  adicionar_linha_de_codigo(linha, ultima_coluna, numero_linha);
}

void processar_continuacao(const char linha[], int ultima_coluna, int numero_linha) {
  mostrar_linha(numero_linha, linha, "continuacao");

  if (tamanho_texto == 0) {
    fprintf(stderr, "%s: Erro lexico linha %d: continuacao sem linha anterior\n", origem_arquivo(numero_linha), origem_linha(numero_linha));
    quantidade_de_erros++;
    return;
  }

  int coluna = COLUNA_INICIO_AREA_A;

  while (coluna <= ultima_coluna && linha[coluna - 1] == ' ') {
    coluna++;
  }

  if (dentro_literal) {
    if (coluna <= ultima_coluna && linha[coluna - 1] == aspa_literal) {
      coluna++;
    } else {
      fprintf(stderr, "%s: Erro lexico linha %d: continuacao de literal sem aspas\n", origem_arquivo(numero_linha), origem_linha(numero_linha));
      quantidade_de_erros++;
    }
  } else {
    adicionar_caractere(' ', numero_linha, coluna);
  }

  adicionar_trecho_codigo(linha, coluna, ultima_coluna, numero_linha);

  if (dentro_literal) {
    completar_ate_area_b(ultima_coluna, numero_linha);
  }
}

int ultima_coluna_de_codigo(const char linha[]) {
  int tamanho = strlen(linha);

  if (tamanho > COLUNA_FIM_AREA_B) {
    return COLUNA_FIM_AREA_B;
  }

  return tamanho;
}

char indicador_da_linha(const char linha[]) {
  if (strlen(linha) < COLUNA_INDICADOR) {
    return ' ';
  }

  return linha[COLUNA_INDICADOR - 1];
}

void processar_indicador_invalido(const char linha[], char indicador, int ultima_coluna, int numero_linha) {
  mostrar_linha(numero_linha, linha, "INDICADOR INVALIDO");
  fprintf(stderr, "%s: Erro lexico linha %d: indicador invalido '%c' na coluna 7\n", origem_arquivo(numero_linha), origem_linha(numero_linha), indicador);
  quantidade_de_erros++;

  adicionar_linha_de_codigo(linha, ultima_coluna, numero_linha);
}

void classificar_linha(const char linha[], int numero_linha) {
  int ultima_coluna = ultima_coluna_de_codigo(linha);
  char indicador = indicador_da_linha(linha);

  switch (indicador) {
    case ' ':
      processar_linha(linha, ultima_coluna, numero_linha);
      break;
    case '-':
      processar_continuacao(linha, ultima_coluna, numero_linha);
      break;
    case '*':
    case '/':
      mostrar_linha(numero_linha, linha, "comentario");
      break;
    case 'D':
    case 'd':
      mostrar_linha(numero_linha, linha, "depuracao");
      break;
    default:
      processar_indicador_invalido(linha, indicador, ultima_coluna, numero_linha);
      break;
  }
}

void verificar_literal_no_fim(void) {
  dentro_literal = 0;
}

void preprocessar(FILE *arquivo) {
  char linha[COLUNA_FIM_LINHA + 1];
  int numero_linha = 0;

  mostrar_cabecalho_colunas();

  /* O fonte principal e a origem 0; seus copybooks sao procurados primeiro
     na mesma pasta. */
  origem_registrar(fonte);
  if (strcmp(fonte, "<stdin>")) {
    char copia[PATH_MAX];
    snprintf(copia, sizeof copia, "%s", fonte);
    snprintf(diretorio_atual, sizeof diretorio_atual, "%s", dirname(copia));
  }
  if (!realpath(fonte, abertos_copy[0])) snprintf(abertos_copy[0], PATH_MAX, "%s", fonte);
  profundidade_copy = 1;

  while (ler_linha(arquivo, linha)) {
    numero_linha++;
    if (numero_linha >= ORIGEM_BASE) {
      fprintf(stderr, "Erro: fonte com mais de %d linhas\n", ORIGEM_BASE - 1);
      exit(1);
    }
    classificar_linha(linha, numero_linha);
  }
  if (copy_ativo) {
    erro_copy(copy_linha, copy_coluna, "COPY sem ponto final antes do fim do fonte");
    copy_ativo = 0;
  }

  verificar_literal_no_fim();
}

/* Opcoes da linha de comando (secao 5: geracao de codigo). */
static const char *opcao_saida = NULL;  /* -o executavel */
static const char *opcao_pasta = NULL;  /* -d pasta dos programas gerados */
static int opcao_so_c = 0;              /* -C: gera o C e nao chama o GCC */
static int opcao_executar = 0;          /* -x: executa o programa gerado */
static int opcao_silencioso = 0;        /* -q: sem tabelas de analise */
static int opcao_modulo = 0;            /* -m: subprograma (CALL), so o C */
static char caminho_executavel[PATH_MAX];
static char caminho_c[PATH_MAX + 2];

/* runtime/cobol_rt.c: ao lado do compilador (build/../runtime) ou em
   COBOL_RUNTIME. */
static const char *localizar_runtime(void) {
  static char caminho[PATH_MAX];
  const char *ambiente = getenv("COBOL_RUNTIME");
  if (ambiente && access(ambiente, R_OK) == 0) return realpath(ambiente, caminho) ? caminho : ambiente;
  char exe[PATH_MAX];
  ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
  if (n > 0) {
    exe[n] = '\0';
    char *dir = dirname(exe);
    const char *candidatos[] = {"%s/runtime/cobol_rt.c", "%s/../runtime/cobol_rt.c"};
    for (int i = 0; i < 2; i++) {
      char tentativa[PATH_MAX];
      snprintf(tentativa, sizeof tentativa, candidatos[i], dir);
      if (realpath(tentativa, caminho) && access(caminho, R_OK) == 0) return caminho;
    }
  }
  if (realpath("runtime/cobol_rt.c", caminho)) return caminho;
  return NULL;
}

/* Nome do executavel: -o, ou o nome do fonte sem extensao (diretorio atual). */
/* Cria a pasta (e as intermediarias), como mkdir -p. */
static int criar_pasta(const char *pasta) {
  char caminho[PATH_MAX];
  snprintf(caminho, sizeof caminho, "%s", pasta);
  for (char *p = caminho + 1; *p; p++) {
    if (*p != '/') continue;
    *p = '\0';
    if (mkdir(caminho, 0755) != 0 && errno != EEXIST) return -1;
    *p = '/';
  }
  if (mkdir(caminho, 0755) != 0 && errno != EEXIST) return -1;
  return 0;
}

/* Programas gerados ficam em opcao_pasta (-d). Sem -d, ficam na pasta do
   fonte: dir/prog.cbl gera dir/prog e dir/prog.c. Um -o com '/' indica o
   caminho completo e dispensa a pasta. */
static int nomes_de_saida(void) {
  char base[256];
  if (opcao_saida) {
    snprintf(base, sizeof base, "%s", opcao_saida);
  } else {
    char copia[PATH_MAX];
    snprintf(copia, sizeof copia, "%s", strcmp(fonte, "<stdin>") ? fonte : "programa");
    snprintf(base, sizeof base, "%s", basename(copia));
    char *ponto = strrchr(base, '.');
    if (ponto && ponto != base) *ponto = '\0';
  }
  if (opcao_saida && strchr(opcao_saida, '/'))
    snprintf(caminho_executavel, sizeof caminho_executavel, "%s", opcao_saida);
  else if (opcao_pasta)
    snprintf(caminho_executavel, sizeof caminho_executavel, "%s/%s", opcao_pasta, base);
  else {
    char copia[PATH_MAX];
    snprintf(copia, sizeof copia, "%s", strcmp(fonte, "<stdin>") ? fonte : "./programa");
    snprintf(caminho_executavel, sizeof caminho_executavel, "%.*s/%s", 3800, dirname(copia), base);
  }
  snprintf(caminho_c, sizeof caminho_c, "%s.c", caminho_executavel);
  /* Cria a pasta de destino do executavel. */
  char pasta[PATH_MAX];
  snprintf(pasta, sizeof pasta, "%s", caminho_executavel);
  char *barra = strrchr(pasta, '/');
  if (!barra || barra == pasta) return 0;
  *barra = '\0';
  if (criar_pasta(pasta) != 0) {
    fprintf(stderr, "%s: erro de geracao: nao foi possivel criar a pasta %s\n", fonte, pasta);
    return 1;
  }
  return 0;
}

/* ===================== CALL estatico =====================
   Cada CALL 'NOME' e ligado ao subprograma NOME: o compilador procura o
   fonte (NOME.cbl, NOME.cob...) na pasta do fonte principal, na pasta irma
   com o nome do subprograma (../NOME/, como em saida/NOME/NOME.cbl), nas
   pastas de -I e na pasta atual, gera o C dele como modulo (-m, em outro processo) e
   liga tudo num executavel. Os modulos podem chamar outros (busca em
   largura, cada programa uma vez). */
#define MAX_MODULOS 64

static int localizar_programa(const char *nome, char *caminho) {
  static const char *extensoes[] = {".cbl", ".cob", ".CBL", ".COB", ".cobol", ""};
  char pasta_fonte[PATH_MAX], copia[PATH_MAX], minusculo[TAM_NOME];
  snprintf(copia, sizeof copia, "%s", strcmp(fonte, "<stdin>") ? fonte : "./x");
  snprintf(pasta_fonte, sizeof pasta_fonte, "%s", dirname(copia));
  size_t k = 0;
  for (; nome[k] && k + 1 < sizeof minusculo; k++)
    minusculo[k] = (char)tolower((unsigned char)nome[k]);
  minusculo[k] = '\0';
  const char *pastas[MAX_DIRETORIOS_COPY + 4];
  char irma[PATH_MAX], irma_minusculo[PATH_MAX];
  snprintf(irma, sizeof irma, "%.3800s/../%.200s", pasta_fonte, nome);
  snprintf(irma_minusculo, sizeof irma_minusculo, "%.3800s/../%s", pasta_fonte, minusculo);
  int total = 0;
  pastas[total++] = pasta_fonte;
  pastas[total++] = irma;
  pastas[total++] = irma_minusculo;
  for (int i = 0; i < total_diretorios_copy; i++) pastas[total++] = diretorios_copy[i];
  pastas[total++] = ".";
  const char *nomes[] = {nome, minusculo};
  for (int p = 0; p < total; p++)
    for (int n = 0; n < 2; n++)
      for (size_t e = 0; e < sizeof extensoes / sizeof *extensoes; e++) {
        int r = snprintf(caminho, PATH_MAX, "%s/%s%s", pastas[p], nomes[n], extensoes[e]);
        if (r > 0 && r < PATH_MAX && arquivo_existe(caminho)) return 1;
      }
  return 0;
}

/* Gera o C de um subprograma chamando o proprio compilador com -m. */
static int compilar_modulo(const char *fonte_modulo, const char *pasta) {
  char eu[PATH_MAX];
  ssize_t n = readlink("/proc/self/exe", eu, sizeof eu - 1);
  if (n <= 0) return 1;
  eu[n] = '\0';
  const char *args[8 + 2 * MAX_DIRETORIOS_COPY];
  int k = 0;
  args[k++] = eu;
  args[k++] = "-m";
  args[k++] = "-q";
  args[k++] = "-d";
  args[k++] = pasta;
  for (int i = 0; i < total_diretorios_copy; i++) {
    args[k++] = "-I";
    args[k++] = diretorios_copy[i];
  }
  args[k++] = fonte_modulo;
  args[k] = NULL;
  fflush(stdout);
  fflush(stderr);
  pid_t filho = fork();
  if (filho < 0) return 1;
  if (filho == 0) {
    execv(eu, (char *const *)args);
    _exit(127);
  }
  int estado;
  if (waitpid(filho, &estado, 0) < 0) return 1;
  return WIFEXITED(estado) ? WEXITSTATUS(estado) : 1;
}

static void sem_extensao(const char *caminho, char *saida) {
  char copia[PATH_MAX];
  snprintf(copia, sizeof copia, "%s", caminho);
  char *base = basename(copia);
  char *ponto = strrchr(base, '.');
  if (ponto && ponto != base) *ponto = '\0';
  snprintf(saida, PATH_MAX, "%s", base);
}

/* Liga os programas chamados; acrescenta seus .c em arquivos[]. */
static int ligar_chamadas(char (*arquivos)[2 * PATH_MAX + 8], int *total_arquivos) {
  char fila[MAX_MODULOS][TAM_NOME];
  int total_fila = 0;
  for (int i = 0; i < gerador_total_chamadas() && total_fila < MAX_MODULOS; i++)
    snprintf(fila[total_fila++], TAM_NOME, "%s", gerador_chamada(i));
  char pasta[PATH_MAX];
  snprintf(pasta, sizeof pasta, "%s", caminho_executavel);
  char *barra = strrchr(pasta, '/');
  if (barra) *barra = '\0';
  else snprintf(pasta, sizeof pasta, ".");

  for (int q = 0; q < total_fila; q++) {
    const char *nome = fila[q];
    int repetido = 0;
    for (int r = 0; r < q; r++) repetido |= !strcasecmp(fila[r], nome);
    if (repetido) continue;
    char fonte_modulo[PATH_MAX];
    if (!localizar_programa(nome, fonte_modulo)) {
      fprintf(stderr, "%s: aviso de geracao: programa '%s' chamado por CALL nao encontrado "
              "(procurado como %s.cbl/.cob na pasta do fonte, nas pastas de -I e na pasta "
              "atual): o CALL executara o ON EXCEPTION, se houver, ou nada\n", fonte, nome, nome);
      continue;
    }
    printf("CALL %s: compilando o subprograma %s\n", nome, fonte_modulo);
    if (compilar_modulo(fonte_modulo, pasta) != 0) {
      fprintf(stderr, "%s: erro de geracao: o subprograma %s (CALL '%s') tem erros\n", fonte,
              fonte_modulo, nome);
      return 1;
    }
    char base[PATH_MAX];
    sem_extensao(fonte_modulo, base);
    if (*total_arquivos >= MAX_MODULOS) {
      fprintf(stderr, "%s: erro de geracao: subprogramas demais (maximo %d)\n", fonte, MAX_MODULOS);
      return 1;
    }
    snprintf(arquivos[(*total_arquivos)++], 2 * PATH_MAX + 8, "%s/%s.c", pasta, base);
    /* Programas que o subprograma chama (gravados pelo processo -m). */
    char lista[2 * PATH_MAX + 16];
    snprintf(lista, sizeof lista, "%s/%s.chamadas", pasta, base);
    FILE *f = fopen(lista, "r");
    if (!f) continue;
    char linha[TAM_NOME + 2];
    while (fgets(linha, sizeof linha, f) && total_fila < MAX_MODULOS) {
      linha[strcspn(linha, "\r\n")] = '\0';
      if (linha[0]) snprintf(fila[total_fila++], TAM_NOME, "%.30s", linha);
    }
    fclose(f);
    remove(lista);
  }
  return 0;
}

static int gerar(Programa *programa) {
  printf("\n=== GERACAO DE CODIGO ===\n");
  const char *runtime = localizar_runtime();
  if (!runtime) {
    fprintf(stderr, "%s: erro de geracao: runtime/cobol_rt.c nao encontrado "
            "(defina COBOL_RUNTIME)\n", fonte);
    return 1;
  }
  if (nomes_de_saida() != 0) return 1;
  fflush(stdout);
  gerador_modulo = opcao_modulo;
  if (gerar_codigo(programa, fonte, caminho_c, NULL, runtime) != 0) return 1;

  if (opcao_modulo) {
    /* O processo que pediu o modulo le esta lista para ligar os chamados. */
    char lista[PATH_MAX + 16];
    snprintf(lista, sizeof lista, "%s.chamadas", caminho_executavel);
    FILE *f = fopen(lista, "w");
    if (!f) return 1;
    for (int i = 0; i < gerador_total_chamadas(); i++) fprintf(f, "%s\n", gerador_chamada(i));
    fclose(f);
    return 0;
  }

  static char arquivos[MAX_MODULOS + 1][2 * PATH_MAX + 8];
  int total = 0;
  snprintf(arquivos[total++], sizeof arquivos[0], "%s", caminho_c);
  if (ligar_chamadas(arquivos, &total) != 0) return 1;
  if (opcao_so_c) return 0;

  const char *lista[MAX_MODULOS + 1];
  for (int i = 0; i < total; i++) lista[i] = arquivos[i];
  if (gerador_compilar(lista, total, caminho_executavel) != 0) {
    fprintf(stderr, "%s: erro de geracao: o GCC nao compilou %s\n", fonte, caminho_c);
    return 1;
  }
  printf("Executavel gerado: %s\n", caminho_executavel);
  return 0;
}

static int executar_parser(void) {
  size_t capacidade = (size_t)tamanho_texto + 1;
  TokenCobol *tokens = malloc(capacidade * sizeof *tokens);
  char *lexemas = malloc(2 * capacidade);
  if (!tokens || !lexemas) {
    fprintf(stderr, "%s: memoria insuficiente\n", fonte);
    free(tokens);
    free(lexemas);
    return 1;
  }

  size_t total = 0;
  char *destino = lexemas;
  /* Garante que a tabela de colunas saia antes dos erros dos tokens */
  fflush(stdout);

  printf("\n=== TOKENS ===\n");
  printf("%-9s %-5s %-18s %s\n", "Lin:Col", "Area", "Token", "Lexema");
  printf("--------- ----- ------------------ ----------------\n");

  int tipo;
  while ((tipo = yylex()) != 0) {
    const char *area = coluna_do_token <= COLUNA_FIM_AREA_A ? "A" : "B";
    if (linha_do_token >= ORIGEM_BASE)
      printf("%4d:%-4d %-5s %-18s %s   [%s]\n", origem_linha(linha_do_token), coluna_do_token, area,
             nome_token(tipo), yytext, origem_arquivo(linha_do_token));
    else
      printf("%4d:%-4d %-5s %-18s %s\n", linha_do_token, coluna_do_token, area, nome_token(tipo), yytext);
    memcpy(destino, yytext, yyleng + 1);
    tokens[total++] = (TokenCobol){tipo, destino, linha_do_token, coluna_do_token};
    destino += yyleng + 1;
  }
  /* Virgula e ponto e virgula seguidos de espaco (ou fim de linha) sao
     separadores, equivalentes ao espaco (secao 2.2): nao vao para o parser.
     A virgula colada ao token seguinte continua, porque pode ser decimal
     (DECIMAL-POINT IS COMMA) ou separar subscritos, como em T(I,J). */
  size_t mantidos = 0;
  for (size_t i = 0; i < total; i++) {
    const TokenCobol *t = &tokens[i];
    int separador = t->tipo == PONTO_VIRGULA ||
                    (t->tipo == VIRGULA &&
                     (i + 1 == total || tokens[i + 1].linha != t->linha ||
                      tokens[i + 1].coluna != t->coluna + 1));
    if (!separador) tokens[mantidos++] = *t;
  }
  total = mantidos;
  int linha = tamanho_texto ? linha_de_origem[tamanho_texto - 1] : 1;
  int coluna = tamanho_texto ? coluna_de_origem[tamanho_texto - 1] + 1 : 1;
  tokens[total] = (TokenCobol){0, "", linha, coluna};
  int resultado = 1;
  Programa *programa = NULL;
  printf("\n=== ANALISE SINTATICA ===\n");
  if (quantidade_de_erros) {
    printf("Nao executada: %d erro(s) lexico(s) ou de COPY encontrado(s). "
           "Corrija-os para analisar as divisoes.\n", quantidade_de_erros);
  } else {
    fflush(stdout);
    resultado = analisar_sintaxe(tokens, fonte, &programa);
  }

  /* Secao 4: so roda sobre um programa sintaticamente valido. Erros E ou S
     tornam o codigo de saida 1 (secao 6: a compilacao falha). */
  printf("\n=== ANALISE SEMANTICA ===\n");
  if (resultado != 0) {
    printf("Nao executada: o fonte tem erros %s.\n",
           quantidade_de_erros ? "lexicos" : "sintaticos");
  } else {
    fflush(stdout);
    ResultadoSemantico semantica = analisar_semantica(programa, 1);
    if (semantico_houve_erros(semantica)) resultado = 1;
  }

  /* Secao 5: so gera codigo de um programa sem erros E ou S. */
  if (resultado == 0) {
    resultado = gerar(programa);
  } else {
    printf("\n=== GERACAO DE CODIGO ===\n"
           "Nao executada: o fonte tem erros; nenhum executavel foi gerado.\n");
  }
  free(tokens);
  free(lexemas);
  return resultado;
}
int main(int argc, char *argv[]) {
  FILE *arquivo = stdin;
  const char *uso =
    "Uso: %s [-d pasta] [-o executavel] [-I pasta] [-C] [-m] [-x] [-q] [fonte.cob]\n"
    "  -d pasta pasta dos programas gerados (padrao: a pasta do fonte)\n"
    "  -o nome  nome do executavel na pasta (padrao: nome do fonte sem\n"
    "           extensao); com '/', caminho completo\n"
    "  -C       so gera o codigo C (nome.c), sem chamar o GCC\n"
    "  -x       executa o programa logo depois de compilar\n"
    "  -q       nao imprime as tabelas das analises (so os diagnosticos)\n"
    "  -I pasta procura copybooks (COPY) e subprogramas (CALL) tambem\n"
    "           nesta pasta (repetivel; ver tambem a variavel COBCPY)\n"
    "  -m       gera so o C de um subprograma (modulo para CALL, sem main)\n";
  int i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
    if (!strcmp(argv[i], "-o") && i + 1 < argc) opcao_saida = argv[++i];
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) opcao_pasta = argv[++i];
    else if (!strcmp(argv[i], "-C")) opcao_so_c = 1;
    else if (!strcmp(argv[i], "-x")) opcao_executar = 1;
    else if (!strcmp(argv[i], "-q")) opcao_silencioso = 1;
    else if (!strcmp(argv[i], "-m")) opcao_modulo = 1;
    else if (!strcmp(argv[i], "-I") && i + 1 < argc && total_diretorios_copy < MAX_DIRETORIOS_COPY)
      diretorios_copy[total_diretorios_copy++] = argv[++i];
    else {
      fprintf(stderr, uso, argv[0]);
      return 1;
    }
  }
  if (argc - i > 1) {
    fprintf(stderr, uso, argv[0]);
    return 1;
  }
  int saida_original = -1;
  if (opcao_silencioso) {
    fflush(stdout);
    saida_original = dup(STDOUT_FILENO);
    int nulo = open("/dev/null", O_WRONLY);
    if (nulo >= 0) {
      dup2(nulo, STDOUT_FILENO);
      close(nulo);
    }
  }
  if (argc - i == 1) {
    fonte = argv[i];
    arquivo = fopen(fonte, "r");
    if (arquivo == NULL) {
      perror(fonte);
      return 1;
    }
  }

  preprocessar(arquivo);
  if (arquivo != stdin) fclose(arquivo);

  YY_BUFFER_STATE buffer = yy_scan_string(texto_normalizado);
  int resultado = executar_parser();
  yy_delete_buffer(buffer);
  fflush(stdout);
  if (saida_original >= 0) {
    dup2(saida_original, STDOUT_FILENO);
    close(saida_original);
  }
  if (resultado == 0 && opcao_executar && !opcao_so_c && !opcao_modulo) {
    char comando[PATH_MAX + 2];
    snprintf(comando, sizeof comando, "%s%s",
             strchr(caminho_executavel, '/') ? "" : "./", caminho_executavel);
    execl(comando, comando, (char *)NULL);
    perror(comando);
    return 1;
  }
  return resultado;
}
