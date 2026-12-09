%{
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include "parser.h"
#include "semantico.h"
#include "gerador.h"
#include <fcntl.h>
#include <libgen.h>
#include <limits.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>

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

#define TAMANHO_MAXIMO_TEXTO 200000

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
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: literal iniciado com aspas duplas e nao encerrado: '%s'\n", fonte, linha_do_token, coluna_do_token, yytext);
  quantidade_de_erros++;
}

\'[^\'\n]* {
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: literal iniciado com aspa simples e nao encerrado: '%s'\n", fonte, linha_do_token, coluna_do_token, yytext);
  quantidade_de_erros++;
}

[A-Z0-9]([A-Z0-9-]*[A-Z0-9])? {
  if (yyleng > 30) {
    fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador com mais de 30 caracteres: '%s'\n", fonte, linha_do_token, coluna_do_token, yytext);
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

  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador %s: '%s'\n", fonte, linha_do_token, coluna_do_token, problema, yytext);
  quantidade_de_erros++;

  if (yyleng > 30) {
    fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: identificador com mais de 30 caracteres: '%s'\n", fonte, linha_do_token, coluna_do_token, yytext);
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
  fprintf(stderr, "%s: Erro lexico linha %d, coluna %d: caractere invalido '%s'\n", fonte, linha_do_token, coluna_do_token, yytext);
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

void adicionar_linha_de_codigo(const char linha[], int ultima_coluna, int numero_linha) {
  dentro_literal = 0;

  adicionar_caractere('\n', numero_linha, 0);
  adicionar_trecho_codigo(linha, COLUNA_INICIO_AREA_A, ultima_coluna, numero_linha);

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
    fprintf(stderr, "%s: Erro lexico linha %d: continuacao sem linha anterior\n", fonte, numero_linha);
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
      fprintf(stderr, "%s: Erro lexico linha %d: continuacao de literal sem aspas\n", fonte, numero_linha);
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
  fprintf(stderr, "%s: Erro lexico linha %d: indicador invalido '%c' na coluna 7\n", fonte, numero_linha, indicador);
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

  while (ler_linha(arquivo, linha)) {
    numero_linha++;
    classificar_linha(linha, numero_linha);
  }

  verificar_literal_no_fim();
}

/* Opcoes da linha de comando (secao 5: geracao de codigo). */
static const char *opcao_saida = NULL;  /* -o executavel */
static const char *opcao_pasta = "saida"; /* -d pasta dos programas gerados */
static int opcao_so_c = 0;              /* -C: gera o C e nao chama o GCC */
static int opcao_executar = 0;          /* -x: executa o programa gerado */
static int opcao_silencioso = 0;        /* -q: sem tabelas de analise */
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

/* Programas gerados ficam em opcao_pasta (padrao: saida/). Um -o com '/'
   indica o caminho completo e dispensa a pasta. */
static int nomes_de_saida(void) {
  if (opcao_saida && strchr(opcao_saida, '/')) {
    snprintf(caminho_executavel, sizeof caminho_executavel, "%s", opcao_saida);
  } else if (opcao_saida) {
    snprintf(caminho_executavel, sizeof caminho_executavel, "%s/%s", opcao_pasta, opcao_saida);
  } else {
    char copia[PATH_MAX];
    snprintf(copia, sizeof copia, "%s", strcmp(fonte, "<stdin>") ? fonte : "programa");
    char *base = basename(copia);
    char *ponto = strrchr(base, '.');
    if (ponto && ponto != base) *ponto = '\0';
    snprintf(caminho_executavel, sizeof caminho_executavel, "%s/%s", opcao_pasta, base);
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
  return gerar_codigo(programa, fonte, caminho_c, opcao_so_c ? NULL : caminho_executavel, runtime);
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
    printf("%4d:%-4d %-5s %-18s %s\n", linha_do_token, coluna_do_token, area, nome_token(tipo), yytext);
    memcpy(destino, yytext, yyleng + 1);
    tokens[total++] = (TokenCobol){tipo, destino, linha_do_token, coluna_do_token};
    destino += yyleng + 1;
  }
  int linha = tamanho_texto ? linha_de_origem[tamanho_texto - 1] : 1;
  int coluna = tamanho_texto ? coluna_de_origem[tamanho_texto - 1] + 1 : 1;
  tokens[total] = (TokenCobol){0, "", linha, coluna};
  int resultado = 1;
  Programa *programa = NULL;
  printf("\n=== ANALISE SINTATICA ===\n");
  if (quantidade_de_erros) {
    printf("Nao executada: %d erro(s) lexico(s) encontrado(s). "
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
    "Uso: %s [-d pasta] [-o executavel] [-C] [-x] [-q] [fonte.cob]\n"
    "  -d pasta pasta dos programas gerados (padrao: saida)\n"
    "  -o nome  nome do executavel na pasta (padrao: nome do fonte sem\n"
    "           extensao); com '/', caminho completo\n"
    "  -C       so gera o codigo C (nome.c), sem chamar o GCC\n"
    "  -x       executa o programa logo depois de compilar\n"
    "  -q       nao imprime as tabelas das analises (so os diagnosticos)\n";
  int i = 1;
  for (; i < argc && argv[i][0] == '-' && argv[i][1]; i++) {
    if (!strcmp(argv[i], "-o") && i + 1 < argc) opcao_saida = argv[++i];
    else if (!strcmp(argv[i], "-d") && i + 1 < argc) opcao_pasta = argv[++i];
    else if (!strcmp(argv[i], "-C")) opcao_so_c = 1;
    else if (!strcmp(argv[i], "-x")) opcao_executar = 1;
    else if (!strcmp(argv[i], "-q")) opcao_silencioso = 1;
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
  if (resultado == 0 && opcao_executar && !opcao_so_c) {
    char comando[PATH_MAX + 2];
    snprintf(comando, sizeof comando, "%s%s",
             strchr(caminho_executavel, '/') ? "" : "./", caminho_executavel);
    execl(comando, comando, (char *)NULL);
    perror(comando);
    return 1;
  }
  return resultado;
}
