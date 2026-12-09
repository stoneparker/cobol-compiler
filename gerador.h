#ifndef GERADOR_H
#define GERADOR_H

#include "ast.h"

/* Secao 5: geracao de codigo. Traduz a AST validada para C, que inclui o
 * runtime (runtime/cobol_rt.c), e compila o resultado com o GCC.
 *
 *   fonte      nome do fonte COBOL (para os diagnosticos)
 *   arquivo_c  caminho do C gerado
 *   executavel caminho do executavel; NULL gera so o C
 *   runtime    caminho de runtime/cobol_rt.c
 *
 * Devolve 0 se gerou (e compilou), 1 se houve erro. */
int gerar_codigo(const Programa *programa, const char *fonte, const char *arquivo_c,
                 const char *executavel, const char *runtime);

#endif
