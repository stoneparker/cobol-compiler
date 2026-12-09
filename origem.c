#include "origem.h"

#include <stdlib.h>
#include <string.h>

static char **arquivos;
static int total, capacidade;

int origem_registrar(const char *arquivo) {
  if (total == capacidade) {
    int nova = capacidade ? 2 * capacidade : 8;
    char **mais = realloc(arquivos, (size_t)nova * sizeof *mais);
    if (!mais) return 0;
    arquivos = mais;
    capacidade = nova;
  }
  char *copia = strdup(arquivo);
  arquivos[total] = copia ? copia : (char *)"?";
  return total++;
}

int origem_total(void) { return total; }

const char *origem_nome(int indice) {
  return indice >= 0 && indice < total ? arquivos[indice] : "<stdin>";
}

const char *origem_arquivo(int linha) {
  return origem_nome(linha > 0 ? linha / ORIGEM_BASE : 0);
}

int origem_linha(int linha) { return linha > 0 ? linha % ORIGEM_BASE : linha; }
