#ifndef ORIGEM_COBOL_H
#define ORIGEM_COBOL_H

/* Origem das linhas do texto compilado (secao 6: COPY).
   Cada linha recebe um numero unico: as do fonte principal mantem o proprio
   numero; as de um copybook valem indice * ORIGEM_BASE + linha no copybook.
   Assim posicoes guardadas como int (tokens, AST, diagnosticos) continuam
   simples e ainda indicam o arquivo certo. */
#define ORIGEM_BASE 100000

/* Registra um arquivo de origem e devolve seu indice (0 = fonte principal). */
int origem_registrar(const char *arquivo);
int origem_total(void);
const char *origem_nome(int indice);

/* Converte o numero unico de linha no arquivo e na linha local. */
const char *origem_arquivo(int linha);
int origem_linha(int linha);

#endif
