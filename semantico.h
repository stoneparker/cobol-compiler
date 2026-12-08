#ifndef SEMANTICO_H
#define SEMANTICO_H

#include "ast.h"

/* Contagem de diagnosticos por severidade (secao 6 da especificacao):
 *   I = informativo, W = aviso, E = erro, S = erro severo */
typedef struct {
  int infos;
  int avisos;
  int erros;
  int severos;
} ResultadoSemantico;

/*
 * Executa toda a analise semantica sobre a AST.
 *  - Diagnosticos saem em stderr, ordenados por linha/coluna.
 *  - Se imprimir_tabela != 0, a tabela de simbolos sai em stdout.
 *  - A compilacao NAO deve seguir para geracao de codigo/linkedicao se
 *    semantico_houve_erros() for verdadeiro (E ou S).
 *
 * Compile com -DVALUE_OBRIGATORIO para tratar item elementar sem VALUE como
 * erro (E). Por padrao e apenas informativo (I).
 */
ResultadoSemantico analisar_semantica(const Programa *programa,
                                      int imprimir_tabela);

int semantico_houve_erros(ResultadoSemantico resultado);

#endif
