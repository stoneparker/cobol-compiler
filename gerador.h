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

/* CALL estatico. Com gerador_modulo = 1, gera um subprograma: sem main, com
 * a funcao de entrada int COB_<PROGRAM-ID>(unsigned char **args, int n),
 * a LINKAGE SECTION apontando para os argumentos e GOBACK voltando a quem
 * chamou. Depois de gerar, gerador_chamada(i) lista os programas chamados
 * com CALL 'NOME' (literal), para o compilador localizar e ligar. */
extern int gerador_modulo;
int gerador_total_chamadas(void);
const char *gerador_chamada(int i);

/* Liga o programa principal e os modulos num executavel (gcc ... -lm). */
int gerador_compilar(const char *const *arquivos_c, int total, const char *executavel);

#endif
