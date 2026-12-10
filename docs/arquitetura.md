# Guia da arquitetura do compilador COBOL

Este guia explica cada etapa do compilador e, principalmente, **o que uma
etapa entrega para a outra**. A ideia é que alguém novo no projeto consiga
ler este arquivo, abrir o código e saber onde cada coisa acontece.

Os nomes de funções e estruturas citados aqui existem no código. Use-os
para procurar com `grep`.

---

## 1. Visão geral

O compilador lê um fonte COBOL e produz um executável. No meio do caminho, o
programa passa por seis representações diferentes:

```
 fonte .cob / .cbl  (colunas fixas, 80 por linha)
        │
        ▼
 ┌──────────────────────┐   cobol.l (parte C, depois do segundo %%)
 │ 1. PRÉ-PROCESSAMENTO │   formato fixo + COPY
 └──────────────────────┘
        │  texto_normalizado[]  +  linha_de_origem[] / coluna_de_origem[]
        ▼
 ┌──────────────────────┐   cobol.l (regras Flex, entre os %%)
 │ 2. ANÁLISE LÉXICA    │
 └──────────────────────┘
        │  TokenCobol[]  { tipo, texto, linha, coluna }   (parser.h)
        ▼
 ┌──────────────────────┐   parser.y (Bison)
 │ 3. ANÁLISE SINTÁTICA │   LALR(1)
 └──────────────────────┘
        │  Programa*  (a AST, definida em ast.h)
        ▼
 ┌──────────────────────┐   semantico.c
 │ 4. ANÁLISE SEMÂNTICA │   tabela de símbolos + regras da seção 4
 └──────────────────────┘
        │  ResultadoSemantico { infos, avisos, erros, severos }
        │  (a AST segue igual; a semântica só lê)
        ▼
 ┌──────────────────────┐   gerador.c
 │ 5. GERAÇÃO DE CÓDIGO │   AST → C
 └──────────────────────┘
        │  programa.c, na pasta do fonte  (inclui runtime/cobol_rt.c)
        ▼
 ┌──────────────────────┐   gcc
 │ 6. COMPILAÇÃO DO C   │
 └──────────────────────┘
        │
        ▼
 programa  (executável, na pasta do fonte)
```

Quem coordena tudo é a função `main` e a `executar_parser`, no fim do
`cobol.l`. A regra mais importante do fluxo é esta: **cada etapa só roda se
a anterior terminou sem erro**. Se o léxico achou erro, o parser não roda;
se a semântica achou erro E ou S, nada é gerado. Nesses casos o compilador
sai com código 1 e não cria executável (exigência da seção 6).

### Mapa dos arquivos

| Arquivo | Papel |
| --- | --- |
| `cobol.l` | pré-processamento, lexer (Flex), opções de linha de comando, `COPY`, ligação de `CALL`, e o `main` que encadeia as etapas |
| `origem.c/.h` | tabela "de qual arquivo veio cada linha" (fonte principal ou copybook) |
| `parser.h` | enum dos tipos de token e `TokenCobol` (o contrato lexer → parser) |
| `parser.y` | gramática do analisador sintático (Bison), adaptador de tokens e mensagens de erro; monta a AST |
| `ast.h`, `ast.c` | estruturas da AST (o contrato parser → semântica → gerador) e construtores `ast_novo_*` |
| `semantico.c/.h` | análise semântica |
| `gerador.c/.h` | tradução da AST para C e chamada do GCC |
| `runtime/cobol_rt.c` | biblioteca de execução incluída em todo C gerado (aritmética decimal, `MOVE`, `DISPLAY`, arquivos...) |
| `teste_semantico.c` | testes da semântica com ASTs montadas à mão, sem o parser |
| `tests/test_parser.py` | testes de ponta a ponta (compila, executa e compara a saída) |

---

## 2. Exemplo percorrendo todas as etapas

Vamos acompanhar este programa (`soma.cob`) do início ao fim. As saídas
abaixo foram copiadas do compilador.

```cobol
       IDENTIFICATION DIVISION.
       PROGRAM-ID. SOMA.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01 WS-A        PIC 9(3) VALUE 10.
       01 WS-TOTAL    PIC 9(4) VALUE 0.
       PROCEDURE DIVISION.
       INICIO.
           ADD WS-A TO WS-TOTAL
           IF WS-TOTAL > 5
              DISPLAY "TOTAL: " WS-TOTAL
           END-IF
           STOP RUN.
```

**Pré-processamento:** separa as colunas de cada linha e guarda só as
colunas 8–72:

```
 Lin | 1-6    | 7 | 8-11 | 12-72                         | Tipo
   5 |        |   | 01 W | S-A        PIC 9(3) VALUE 10. | codigo
```

**Léxico:** transforma o texto em tokens, cada um com a posição original:

```
Lin:Col   Area  Token              Lexema
   5:8    A     NUMERICO           01
   5:11   A     IDENTIFICADOR      WS-A
   5:23   B     RESERVADA          PIC
   5:27   B     FIGURA             9(3)
   9:12   B     RESERVADA          ADD
  10:24   B     MAIOR_QUE          >
```

**Sintático:** confere a gramática e monta a AST. Como depuração, imprime o
que reconheceu:

```
DATA DIVISION (linha 3)
  WORKING-STORAGE SECTION
    01 WS-A PIC 9(3) VALUE 10
PROCEDURE DIVISION (linha 7)
  PARAGRAFO INICIO (linha 8)
    [9] ADD WS-A TO WS-TOTAL
    [10] IF WS-TOTAL > 5 DISPLAY "TOTAL: " WS-TOTAL END-IF
```

Na memória, a AST fica assim (simplificado):

```
Programa "SOMA"
 ├─ itens:      ItemDados(01 WS-A, PIC "9(3)", VALUE 10) → ItemDados(01 WS-TOTAL ...)
 └─ paragrafos: Paragrafo "INICIO"
                 └─ comandos: Comando(CMD_ADD) → Comando(CMD_IF) → Comando(CMD_STOP_RUN)
                                                  ├─ condicao: Cond(REL ">", WS-TOTAL, 5)
                                                  └─ entao:    Comando(CMD_DISPLAY)
```

**Semântico:** monta a tabela de símbolos, resolve cada nome usado e confere
os tipos:

```
Idx Nivel Nome         Pai  Categoria    Tam  Int  Dec  Usos
  0     1 WS-A          -1 numerico        3    3    0    1
  1     1 WS-TOTAL      -1 numerico        4    4    0    3
=== ANALISE SEMANTICA: 0 erro(s), 0 severo(s), 0 aviso(s), 0 info(s) ===
```

**Geração:** cada item vira memória, cada parágrafo vira um rótulo e cada
comando vira chamadas ao runtime:

```c
static unsigned char A_0[3]; /* WS-A */
static unsigned char A_1[4]; /* WS-TOTAL */
static const Atrib AT_1 = {'9', 4, 0, ...}; /* WS-TOTAL: numerico, 4 digitos */

static void executar(int de, int ate) {
  ...
  P0: ;                                   /* PARAGRAFO INICIO */
  { Dec s_ = rt_valor(RT_CAMPO(A_0 + 0, 3, &AT_0));         /* ADD */
    rt_guardar(RT_CAMPO(A_1 + 0, 4, &AT_1), rt_soma(rt_valor(...A_1...), s_), 0, 0); }
  if ((rt_compara_num(rt_valor(RT_CAMPO(A_1 + 0, 4, &AT_1)), RT_DEC(5LL, 0)) > 0)) {
    rt_exibir(RT_LIT("TOTAL: ", 7));                          /* DISPLAY */
    rt_exibir(RT_CAMPO(A_1 + 0, 4, &AT_1));
    rt_fim_linha();
  }
  rt_parar(0);                                                /* STOP RUN */
  ...
}
```

**Execução:** `./soma` imprime `TOTAL: 0010`.

As seções a seguir detalham cada etapa.

---

## 3. Pré-processamento (formato fixo e COPY)

**Onde:** `cobol.l`, funções `preprocessar`, `classificar_linha`,
`adicionar_linha_de_codigo` e `processar_continuacao`.

### 3.1 O problema

O COBOL de formato fixo (seção 2.1) dá significado às **colunas**:

| Colunas | Uso |
| --- | --- |
| 1–6 | número de sequência (ignorado) |
| 7 | indicador: `*` ou `/` comentário, `-` continuação, `D` depuração |
| 8–11 | Área A (divisões, seções, parágrafos, níveis 01/77) |
| 12–72 | Área B (comandos e cláusulas) |
| 73–80 | identificação (ignorada) |

Um lexer comum não sabe de colunas. Por isso, antes do Flex, o compilador
**normaliza** o fonte: copia só a parte útil de cada linha para um texto
contínuo, `texto_normalizado[]`, que o Flex consegue ler.

### 3.2 O mapa de posições (conceito central)

Ao copiar cada caractere para `texto_normalizado[i]`, o pré-processador
anota de onde ele veio:

```
texto_normalizado[i]   = 'A'
linha_de_origem[i]     = 5      ← linha no fonte
coluna_de_origem[i]    = 11     ← coluna no fonte
```

Depois, quando o Flex reconhece um token, a macro `YY_USER_ACTION` chama
`registrar_posicao_do_token`. Ela consulta esse mapa e preenche
`linha_do_token`/`coluna_do_token`. **É por isso que todos os diagnósticos,
de todas as etapas, mostram a linha e a coluna do fonte original**, mesmo
depois de o texto ter sido reorganizado.

### 3.3 Tratamento por tipo de linha

`classificar_linha` olha a coluna 7:

- **espaço:** linha de código (`processar_linha`). Antes do conteúdo entra um
  `'\n'`, que separa as linhas.
- **`-`:** continuação (`processar_continuacao`). Se um literal ficou aberto
  na linha anterior, ele continua a partir da aspa desta linha. Para isso,
  `completar_ate_area_b` preenche com espaços até a coluna 72 a linha que
  terminou com o literal aberto.
- **`*`, `/`, `D`:** comentário ou depuração; nada vai para o texto.
- **outro caractere:** erro léxico `indicador invalido` (é o que acontece
  com as marcas de conflito `<<<<<<<` do CAD0005A).

### 3.4 COPY (seção 6)

O `COPY` é resolvido **aqui, antes do lexer**, porque ele é inclusão
textual: o copybook passa pelas mesmas regras de colunas.

1. `adicionar_linha_de_codigo` procura a palavra `COPY` fora de literais
   (`achar_copy`).
2. O texto até o ponto final é acumulado (`continuar_copy`); o comando pode
   ocupar várias linhas.
3. `executar_copy` interpreta `nome [OF biblioteca] [REPLACING ...]`.
4. `localizar_copybook` procura o arquivo: pasta do arquivo atual, `-I`,
   `COBCPY` e pasta atual, com as extensões `.cpy`, `.cbl` e outras.
5. `incluir_copybook` lê o copybook linha a linha com **a mesma
   `classificar_linha`** (recursão: um copybook pode ter `COPY`).
6. Com `REPLACING`, `aplicar_substituicoes` troca o texto no trecho recém
   incluído de `texto_normalizado`.

Uma pilha de arquivos abertos (`abertos_copy`) detecta inclusão recursiva.

### 3.5 Origem das linhas (`origem.c`)

Com `COPY`, "linha 5" pode ser do fonte ou de um copybook. A solução foi
**codificar o arquivo no próprio número da linha**:

```
linha = indice_do_arquivo * 100000 + linha_local
        (índice 0 = fonte principal; 1, 2... = copybooks, na ordem de inclusão)
```

Assim, nada precisou mudar nas estruturas que guardam `int linha` (tokens,
AST, diagnósticos). Só quem **imprime** uma linha a decodifica:
`origem_arquivo(linha)` devolve o nome do arquivo e `origem_linha(linha)`
devolve a linha local. Para o fonte principal (índice 0), o número é a
própria linha, então nada muda quando não há `COPY`.

O gerador também grava a tabela de nomes no C (`ORIGENS[]`), para que
erros em tempo de execução digam `linha 3 de COD001A.cpy`.

---

## 4. Análise léxica

**Onde:** as regras Flex no `cobol.l` (entre os dois `%%`) e
`palavra_sintatica` no `parser.y`.

**Entrada:** `texto_normalizado` (via `yy_scan_string`).
**Saída:** um vetor `TokenCobol[]` (definido em `parser.h`):

```c
typedef struct {
  int tipo;            /* enum Token: IDENTIFICADOR, NUMERICO, STRING, PONTO... */
  const char *texto;   /* o lexema */
  int linha, coluna;   /* posição no fonte original (ver 3.2 e 3.5) */
} TokenCobol;
```

`executar_parser` chama `yylex()` em laço, copia cada token para o vetor e
imprime a tabela `=== TOKENS ===`. O último elemento do vetor tem `tipo = 0`
e marca o fim.

### Categorias de token (seção 2.2)

- **Palavras-chave da especificação** (`IDENTIFICATION`, `DIVISION`, `MOVE`,
  `IF`...) têm token próprio.
- **Identificadores:** letras, dígitos e hífen, até 30 caracteres, sem hífen
  no início ou no fim. Violações geram erro léxico.
- **Demais palavras reservadas** (`PIC`, `VALUE`, `TO`, `ADD`, `EVALUATE`...):
  o Flex reconhece uma palavra, e `palavra_sintatica()` (no `parser.y`)
  consulta a tabela `palavras[]` e devolve `RESERVADA` ou `IDENTIFICADOR`.
  Isso mantém o lexer pequeno: o adaptador do parser (seção 5.2) usa a
  mesma tabela para dar a cada palavra o seu token da gramática.
- **Literais:** numéricos (`-123.45`) e alfanuméricos (`'...'` ou `"..."`).
  Literal sem fechamento é erro léxico.
- **Pontuação e operadores:** `.`, `,`, `;`, `(`, `)`, `:`, `=`, `<`, `>`,
  `+`, `-`, `*`, `/`, `**`.
- **Separadores:** `,` e `;` seguidos de espaço ou fim de linha valem como
  espaço (`ADD 1, 2 TO A; DISPLAY A`). Eles aparecem na listagem de tokens,
  mas `executar_parser` os retira antes de entregar o vetor ao parser. A
  vírgula colada ao token seguinte continua: pode ser a vírgula decimal de
  `DECIMAL-POINT IS COMMA` (`1,25`) ou separar subscritos (`T(I,J)`).

### O estado especial `FIGURA_PIC`

Depois de `PIC`/`PICTURE`, o Flex entra no estado `FIGURA_PIC`, em que a
figura inteira vira **um único token** `FIGURA`. Sem isso, `-ZZZ9.99` seria
quebrado em `-`, `ZZZ9`, `.`, `99`. O ponto final que encerra a declaração
fica fora da figura.

### Erros léxicos

São impressos na hora (`arquivo: Erro lexico linha L, coluna C: ...`) e
contados em `quantidade_de_erros`. Se o contador não for zero, o parser
**não é chamado**.

---

## 5. Análise sintática

**Onde:** `parser.y` (gramática do GNU Bison; o `bison` gera
`build/parser.tab.c`). **Entrada:** `TokenCobol[]`. **Saída:** `Programa*`
(a AST) e código 0/1.

A lista completa das regras e validações, marcando o que é gramática pura do
Bison e o que precisou do adaptador ou de verificações em ações, está em
[`analise_sintatica.md`](analise_sintatica.md).

### 5.1 Técnica: Bison (LALR(1) com LAC)

A gramática da seção 3 é escrita quase como na especificação. A regra

```
<Program> ::= <IdentificationDivision> [<EnvironmentDivision>] [<DataDivision>] <ProcedureDivision>
```

vira, no `parser.y`:

```yacc
programa:
    identificacao ambiente_opt dados_opt
      { /* indices de INDEXED BY, RETURN-CODE, virgula decimal */ }
    procedimento
  ;

ambiente_opt: %empty | cab_ambiente configuracao_opt entrada_saida_opt ;
```

O Bison transforma a gramática em uma tabela LALR(1). O analisador gerado
lê um token de antecipação e decide entre empilhar o token ou reduzir uma
regra. Ao reduzir, executa a ação em C da regra (`{ ... }`), e é nas ações
que a AST é montada. As ações no meio de uma regra (*mid-rule actions*)
rodam na ordem em que o parser antigo fazia as mesmas coisas. Por exemplo,
o comando `IF` é criado e anexado ao parágrafo assim que o verbo é lido,
antes da condição:

```yacc
i_if:
    K_IF <cmd>{ $$ = abrir(p, novo_comando(p, CMD_IF, $1)); } condicao
      { $2->condicao = $3; verificar_cond($2, $3); }
    then_opt { entrar(p, &$2->entao); } bloco { sair(p); } senao_opt end_if_opt
      { fechar(p); $$ = $2; }
  ;
```

Opções usadas (todas no topo do `parser.y`):

| Opção | Para quê |
| --- | --- |
| `%define api.pure full` e `%param {Parser *p}` | sem variáveis globais; o estado fica na struct `Parser` |
| `%locations` com `api.location.type {Faixa}` | a "posição" de cada símbolo é a faixa de índices `[ini, fim]` no vetor de tokens, o que dá a linha e a coluna de qualquer parte da regra e permite reimprimir os tokens no resumo |
| `%define parse.error custom` | a mensagem de erro é montada por `yyreport_syntax_error` (seção 5.5) |
| `%define parse.lac full` | *lookahead correction*: o erro é detectado no token exato e a lista de tokens esperados é a correta |
| `%expect 395` | número de conflitos shift/reduce conhecidos (seção 5.4); se mudar, o `bison` avisa |

O primeiro erro sintático **para a análise**: `erro_em()` imprime a
mensagem e faz `longjmp` de volta para `analisar_sintaxe`, que devolve 1.
Não há recuperação de erros.

### 5.2 O adaptador de tokens (`yylex`)

O lexer (Flex) continua igual: produz o vetor `TokenCobol[]` e entrega ao
parser. O `yylex` do fim do `parser.y` lê esse vetor e diz ao Bison o tipo
de cada token. Ele faz três coisas:

1. **Palavras reservadas por texto.** O lexer marca `TO`, `PIC`, `ADD`...
   como `RESERVADA`. A tabela `palavras[]` dá a cada uma o seu token na
   gramática (`K_TO`, `K_PIC`, `K_ADD`...). A mesma tabela alimenta
   `palavra_sintatica()`, que o lexer chama para decidir entre `RESERVADA`
   e `IDENTIFICADOR`.
2. **Tokens contextuais.** Algumas decisões do COBOL precisam de mais de um
   token de antecipação, e o LALR(1) só olha um. O adaptador olha os
   vizinhos e entrega um token mais específico:

   | Token | Quando | Exemplo |
   | --- | --- | --- |
   | `T_ID_A`, `T_ID_B`, `T_INT_A`, `T_INT_B` | nome ou número seguido de `.` ou `SECTION` (rótulo), na Área A (coluna ≤ 11) ou B | `0000-PRINCIPAL.` |
   | `K_X_DIV`, `K_X_SEC` | `DATA` seguido de `DIVISION`, `FILE` seguido de `SECTION`... | `DATA DIVISION.` |
   | `K_NOT_CMP`, `K_NOT_CLASSE`, `K_NOT_ON`, `K_NOT_AT`... | `NOT` conforme a palavra seguinte | `NOT =`, `NOT NUMERIC`, `NOT AT END` |
   | `K_ON_SIZE`, `K_OR_EQUAL`, `K_NEXT_SENTENCE`, `K_END_PROGRAM` | palavra seguida de outra específica | `ON SIZE ERROR`, `GREATER OR EQUAL`, `NEXT SENTENCE` |
   | `K_ALL_ID` | `ALL` seguido de identificador | `INSPECT X TALLYING N FOR ALL Y` |
   | `T_TIMES_ID`, `T_TIMES_NUM` | operando seguido de `TIMES` | `PERFORM P N TIMES` |
   | `AP_COND`, `AP_EXPR` | `(` que abre subcondição ou expressão; decide pelo que segue o `)` correspondente | `(A = 1) OR B` x `(A + B) > C` |
   | `T_NUM` | com `DECIMAL-POINT IS COMMA`, junta `5` `,` `37` em um literal | `VALUE 5,37` |
   | `T_ANY`, `K_OBJ_TRUE`, `T_YMD`, `T_DISK`... | palavras não reservadas com papel especial só em um lugar | `WHEN ANY`, `ACCEPT D FROM DATE YYYYMMDD` |

   Os rótulos na Área A são o que encerra listas sem ponto: em
   `MOVE A TO B C` seguido de `0100-FIM.` na linha de baixo, `0100-FIM` não é
   mais um destino do `MOVE`. Por isso a gramática tem `referencia_x` (não
   começa por rótulo da Área A) para continuar listas.
3. **Texto livre.** Entradas de comentário (`AUTHOR. ...`), parágrafos como
   `SOURCE-COMPUTER. IBM-PC.` e as cláusulas descritivas de `FD` viram um
   único token `T_TEXTO` com a faixa de tokens que cobre. O adaptador também
   liga `virgula_decimal` ao ver `DECIMAL-POINT IS COMMA` em `SPECIAL-NAMES`,
   antes de ler o resto do fonte.

### 5.3 Organização da gramática

O `parser.y` segue a ordem do fonte:

- **IDENTIFICATION**: `identificacao`, `paragrafo_ident` (`AUTHOR`...).
- **ENVIRONMENT**: `configuracao_opt`, `paragrafo_livre`, `selecao` (cada
  `SELECT` vira uma `Selecao`, com `ORGANIZATION`, `ACCESS`, `FILE STATUS`...).
- **DATA**: `secao_dados`, `descritor_arquivo` (`FD`/`SD`) e `declaracao`.
  As cláusulas (`PIC`, `VALUE`, `OCCURS`, `REDEFINES`, `USAGE`...) vêm em
  qualquer ordem; o estado da declaração em andamento fica em `p->decl`, e
  `fim_das_clausulas` faz as verificações do fim (nível 88 sem `VALUE`,
  item elementar sem `PIC`, ponto final).
- **PROCEDURE**: `item_procedimento` (seção, parágrafo, sentença),
  `instrucao` e uma regra `i_<verbo>` por comando. Os blocos (`IF`,
  `PERFORM` em linha, `AT END`, `WHEN`...) usam `entrar(p, &lista)` e
  `sair(p)` para mandar os comandos aninhados para a lista certa da AST.
- **Expressões**: `expressao` com `%left '+' '-'`, `%left '*' '/'` e
  `%right POT` (`**`); o sinal unário vale só para o operando seguinte.
- **Referências**: `NOME OF GRUPO`, subscritos `TAB(I)`, referência parcial
  `NOME(1:3)`, `LENGTH OF` e funções intrínsecas (`FUNCTION F(A)(1:8)`).
- **Condições**: `condicao → cond_ou → cond_e → cond_nao → cond_prim`, o que
  dá a precedência `NOT` > `AND` > `OR`. A pilha `p->ab` (uma posição por
  nível de parênteses) guarda o sujeito e o operador da última relação para
  as condições abreviadas: `A = 1 OR 2` vira `A = 1 OR A = 2`. No `WHEN` do
  `EVALUATE`, `cauda_parcial` aceita `WHEN > 5` e `WHEN NOT NUMERIC`,
  completados com o sujeito.

### 5.4 Conflitos esperados

Os 395 conflitos shift/reduce declarados em `%expect` são todos do tipo
"o mais interno leva" e o Bison os resolve empilhando (shift), que é o
comportamento desejado:

- `ELSE`, `END-IF`, `END-READ`, `AT END`, `ON SIZE ERROR`, `WHEN`... ficam
  com a instrução mais interna que os aceita (o *dangling else*);
- um bloco continua enquanto vier um verbo;
- uma lista de operandos do `STRING` continua enquanto vier um operando;
- `(` depois de uma referência é subscrito, `EXIT PERFORM` é uma instrução só.

Não há conflitos reduce/reduce. Para ver os estados, rode
`bison -Wcounterexamples -v parser.y` e abra o `parser.output`.

### 5.5 Mensagens de erro

O formato é `arquivo:L:C: erro sintatico: esperado X, encontrado 'Y'` (ou
`encontrado fim do arquivo`). `yyreport_syntax_error` recebe do Bison a
lista de tokens aceitos no ponto do erro, e `mensagem_de_erro` escolhe o X:

- a palavra obrigatória que falta (`TO` em `MOVE A B`, `END-PERFORM`,
  `DIVISION`...);
- ou uma categoria: `identificador`, `identificador ou literal`, `literal`,
  `instrucao`, `nome de paragrafo ou secao`, `comparacao ou teste de
  classe`, `modo de abertura`...;
- dentro de uma declaração, as verificações de `fim_das_clausulas`
  (`clausula PIC ou subcampo`, `clausula VALUE`, `.`).

Erros que dependem do valor do token (nível fora de 01-49/66/77/88, figura
`PIC` inválida, repetição zero em `X(0)`, `OCCURS` com número não inteiro)
são verificados nas ações e informados com `erro_em`.

`aviso(p, t, ...)` emite alertas W que não impedem a compilação (ex.: nível
01 fora da Área A).

### 5.6 Duas saídas do parser

1. **Impressão de depuração** no stdout (o "resultado das divisões", com
   `[linha] comando`), acumulada em `p->resumo` e impressa só se a análise
   terminar sem erro. Cada linha reproduz os tokens da faixa (`@1`) da
   instrução.
2. **A AST**, que é a entrega para as próximas etapas (seção 6 deste guia).

---

## 6. A AST: o contrato entre as etapas

**Onde:** `ast.h`. Este é o arquivo mais importante para entender como as
partes conversam. **O parser escreve a AST; a semântica e o gerador só
leem.**

### 6.1 Estrutura geral

```
Programa
 ├─ nome (PROGRAM-ID), virgula_decimal
 ├─ selects    → Selecao → Selecao ...        (FILE-CONTROL)
 ├─ fds        → DescritorArquivo → ...       (FD)
 ├─ itens      → ItemDados → ItemDados ...    (TODOS os itens, numa lista plana)
 ├─ usando     → Expr ...                     (PROCEDURE DIVISION USING)
 └─ paragrafos → Paragrafo → Paragrafo ...
                   └─ comandos → Comando → Comando ...
                                   ├─ entao / senao / corpo / corpo_nao → Comando ...
                                   └─ ...
```

Convenções (estão no cabeçalho de `ast.h`):

- listas encadeadas por `proximo`, **na ordem do fonte**;
- nomes com até 30 caracteres, comparados sem diferenciar maiúsculas;
- literais guardados como no fonte (strings **com** aspas);
- todo nó tem `Posicao pos` (linha e coluna), usada nos diagnósticos.

**Por que os itens de dados ficam numa lista plana?** O fonte declara a
hierarquia só pelos números de nível (01 > 05 > 10). O parser apenas guarda
os itens em ordem, cada um com seu `nivel`. **Quem reconstrói a árvore é
quem precisa dela**: a semântica (`construir_hierarquia`) e o gerador
(`montar_dados`) usam o mesmo algoritmo de pilha por nível.

### 6.2 As duas camadas de um `Comando`

Este é o ponto que mais confunde quem chega ao projeto. O `Comando` tem
**dois conjuntos de campos**, por razão histórica:

| Camada | Campos | Quem usa |
| --- | --- | --- |
| **Simples** (primeira versão, feita para a semântica) | `origem`, `destino`, `operandos` (listas de `Operando`), `cond` (`Condicao`: `esq op dir`), `alvo`, `arquivo` | `semantico.c` |
| **Completa** (feita para a geração) | `expr`, `alvos`, `lidos` (árvores de `Expr`), `condicao` (árvore de `Cond`), `variacoes`, `sujeitos`/`quandos` (EVALUATE), `partes` (STRING)... | `gerador.c` |

`Operando` só representa nomes e literais simples. `Expr` representa
qualquer coisa: subscritos, `FUNCTION`, expressões, referência parcial.

**A ponte entre as camadas fica no parser.** Ao montar um comando, ele
preenche a camada completa e, depois, entrega à semântica o que ela precisa
verificar:

- `para_semantica(c, e, &lista)`: se a `Expr` é simples (nome ou literal),
  vira um `Operando` na lista da camada simples (`operando_de_expr`); senão,
  vai para `c->verificar`.
- `verificar_expr(c, e)` / `verificar_cond(c, cond)`: acrescentam a `Expr`
  ou a `Cond` à lista `c->verificar`. A semântica percorre essa lista e
  resolve todos os nomes que estão ali.
- `operandos_da_expressao`: no `COMPUTE`, as folhas da expressão viram
  `Operando`s, para que a semântica confira se são numéricas.

Em resumo: **a semântica valida o que está nos `Operando`s e no
`verificar`; o gerador lê as `Expr`/`Cond`.** Quem acrescenta um comando
novo precisa preencher as duas camadas. Senão, ou a semântica não verifica
os nomes, ou o gerador não tem o que traduzir.

---

## 7. Análise semântica

**Onde:** `semantico.c`. **Entrada:** `Programa*`. **Saída:**
`ResultadoSemantico` (contagem de diagnósticos por severidade) e a tabela de
símbolos impressa. A AST **não é modificada**.

### 7.1 Ordem das verificações (`analisar_semantica`)

```c
verificar_identificacao();        // PROGRAM-ID presente
construir_hierarquia();           // tabela de símbolos (pai de cada item) + tipos
verificar_unicidade();            // regra 2: nome duplicado no mesmo escopo
validar_itens();                  // PIC válida, VALUE compatível, grupo sem PIC...
verificar_arquivos_declarados();  // SELECT ↔ FD
analisar_procedure();             // percorre todos os comandos (regras 1, 3 e 4)
apontar_nao_utilizados();         // [I] item declarado e nunca usado
```

### 7.2 Tabela de símbolos

Um vetor de `Simbolo`, um por `ItemDados`, na mesma ordem:

```c
typedef struct {
  const ItemDados *item;  // aponta para o nó da AST
  int pai;                // índice do item superior (-1 = nível 01/77)
  int eh_grupo;
  Tipo tipo;              // resultado da análise da PIC
  int usos;               // quantas vezes o nome foi referenciado
} Simbolo;
```

`construir_hierarquia` percorre os itens com uma pilha de níveis: um item
de nível 10 é filho do último de nível menor que 10 ainda aberto. O `Tipo`
vem de `analisar_pic`, que expande `9(3)V99`, conta dígitos inteiros e
decimais e classifica o item:

| Categoria | PIC |
| --- | --- |
| `CAT_NUMERICA` | `9`, `S`, `V`, `P` |
| `CAT_ALFABETICA` | só `A` |
| `CAT_ALFANUMERICA` | `X`, mistura, ou PIC editada (`Z`, `*`, `.`, `,`, `CR`...) |
| `CAT_NENHUMA` | PIC inválida: **suprime erros em cascata** |

### 7.3 Resolução de nomes

`resolver(Operando*)` procura o nome na tabela e aplica a qualificação
`OF/IN` (`qualificacao_confere` sobe pela cadeia de `pai`). Resultados
possíveis:

- nenhum encontrado: `[E] variavel 'X' nao declarada na DATA DIVISION`;
- mais de um sem qualificação suficiente: `[E] referencia ambigua a 'X'`;
- exatamente um: devolve o índice e incrementa `usos`.

### 7.4 As regras da seção 4

| Regra | Onde | Exemplo de diagnóstico |
| --- | --- | --- |
| 1. `MOVE` de `PIC A` para `PIC 9` | `analisar_move` / `verificar_move` | `MOVE incompativel: dado alfabetico 'LETRAS' ...` |
| 2. unicidade no mesmo escopo | `verificar_unicidade` | `identificador 'DUPLO' duplicado no mesmo escopo` |
| 3. destino de `PERFORM`/`GO TO` | `analisar_comandos` + `paragrafo_existe` | `PERFORM 'X': paragrafo ou secao nao declarado` |
| 4. arquivos | `verificar_arquivos_declarados` e os casos `CMD_OPEN/READ/WRITE/CLOSE` | `OPEN 'ARQ': arquivo sem FD na DATA DIVISION` |

Também há verificações extras: aritmética só com operandos numéricos
(`analisar_aritmetica`), truncamento em `MOVE` (aviso W), `SET ... TO TRUE`
só para nível 88 (`analisar_set`), e comparação entre numérico e não numérico
(`verificar_cond`).

### 7.5 Diagnósticos e severidades (seção 6)

A semântica é a única etapa que classifica cada diagnóstico com as quatro
letras da seção 6 (`I`, `W`, `E`, `S`). A seção 10 explica o que cada nível
significa e como ele decide o resultado da compilação. Aqui fica só o
mecanismo:

- `reportar(sev, pos, ...)` **acumula** o diagnóstico num vetor, em vez de
  imprimir na hora. Assim a semântica analisa o programa inteiro e mostra
  todos os problemas de uma vez.
- No fim, `emitir_diagnosticos` ordena por linha e coluna, imprime cada um
  com a sua letra e conta quantos houve de cada nível (`ResultadoSemantico`).
- `semantico_houve_erros()` devolve 1 se houve algum `E` ou `S`. É essa
  função que o `cobol.l` consulta para decidir se gera código.

---

## 8. Geração de código

**Onde:** `gerador.c` (`gerar_codigo`). **Entrada:** a AST já validada.
**Saída:** um arquivo `.c`, depois compilado pelo GCC
(`gerador_compilar`).

A especificação permite traduzir direto para C (seção 5). O C gerado é
pequeno porque **toda a semântica do COBOL fica no runtime**
(`runtime/cobol_rt.c`). O gerador só decide *onde* está cada dado e *qual
função do runtime* chamar.

### 8.1 Dados: nós, áreas e campos

`montar_dados` refaz a hierarquia (como a semântica) num vetor de `No`. Cada
nó ganha:

- `area`: qual vetor de bytes guarda o item;
- `desloc`: deslocamento dentro desse vetor;
- `tam`: tamanho em bytes;
- `tipo` (`'9'` numérico, `'X'` alfanumérico, `'A'`, `'E'` editado, `'G'`
  grupo), `digitos`, `escala` e `sinal`.

Regras de memória:

- cada 01/77 é uma **área**: `static unsigned char A_n[tam];`;
- os registros 01 de um mesmo `FD` **compartilham** uma área (`F:arquivo`),
  como no COBOL;
- `REDEFINES` usa a área do item redefinido;
- um item subordinado não tem área própria, só `area + desloc`.

Os números ficam no formato `USAGE DISPLAY`, um dígito ASCII por byte (a
mesma representação que o COBOL grava em arquivo).

Para cada item elementar o gerador emite um descritor constante:

```c
static const Atrib AT_1 = {'9', 4, 0, ...};   // tipo, dígitos, escala, sinal, PIC editada...
```

Um **campo** (`Campo`) junta tudo o que o runtime precisa para trabalhar
com um dado:

```c
RT_CAMPO(A_1 + 0, 4, &AT_1)    // { ponteiro para os bytes, tamanho, atributos }
```

Subscritos viram `rt_indice(...)`, que confere os limites em tempo de
execução, e a referência parcial `X(i:n)` vira `rt_parcial(...)`.

### 8.2 Controle de fluxo: a função `executar`

Toda a `PROCEDURE DIVISION` vira **uma única função**:

```c
static void executar(int de, int ate) {
  switch (de) { case 0: goto P0; case 1: goto P1; ... }
  P0: ;  ... comandos do parágrafo 0 ...   F0: ; if (ate == 0) return;
  P1: ;  ... comandos do parágrafo 1 ...   F1: ; if (ate == 1) return;
}
```

| COBOL | C |
| --- | --- |
| início do parágrafo `i` | rótulo `Pi:` |
| fim do parágrafo `i` | `Fi: ; if (ate == i) return;` |
| `PERFORM X` | `executar(x, fim_de_x);` (entra em `Px` e volta ao chegar em `Fx`) |
| `PERFORM A THRU B` / `PERFORM secao` | `executar(a, b)` / `executar(secao, ultimo_paragrafo_da_secao)` |
| `GO TO X` | `goto Px;` |
| cair no fim de um parágrafo sem `PERFORM` | continua no próximo (`ate == -1` nunca é igual) |
| `NEXT SENTENCE` | `goto Sn;` (rótulo no fim da sentença) |
| `EXIT PERFORM` | `goto XPn;` (rótulo no fim do `PERFORM` em linha) |
| `PERFORM ... UNTIL/VARYING/TIMES` | laços `for`/`while` do C em volta da chamada |
| `STOP RUN` | `rt_parar(codigo)` |

O `main` gerado chama `rt_iniciar`, `inicializar()` (que aplica os `VALUE`)
e `executar(0, -1)`.

### 8.3 Expressões e condições

- `gerar_dec(expr)` produz uma expressão C do tipo `Dec` (valor decimal):
  `rt_soma`, `rt_multiplica`, `rt_valor(campo)`, `RT_DEC(literal)`...
- `gerar_campo(expr)` produz um `Campo` (para `MOVE`, `DISPLAY`...).
- `gerar_cond(cond)` produz uma expressão C booleana: comparação numérica
  (`rt_compara_num`), alfanumérica (`rt_compara_alfa`), classe
  (`rt_classe`) ou nível 88 (`C88_n(...)`).

### 8.4 CALL entre programas

`CALL 'NOME' USING a b` vira uma chamada C para `COB_NOME(args, n)`.
O programa chamado é compilado como **módulo**:

1. Depois de gerar o C principal, o `cobol.l` (`ligar_chamadas`) procura
   `NOME.cbl` para cada nome que o gerador listou (`gerador_chamada(i)`).
2. Para cada um, executa o próprio compilador em outro processo com `-m`.
   Nesse modo o gerador não emite `main`; emite
   `int COB_NOME(unsigned char **args, int n)`, e as áreas da
   `LINKAGE SECTION` viram **ponteiros** para os argumentos.
3. Todos os `.c` são passados juntos ao GCC.

Usar outro processo evita reiniciar o estado global do lexer, do parser e
da semântica (todos usam variáveis estáticas). `GOBACK` no módulo faz
`longjmp` de volta para `COB_NOME`. Programa não encontrado é só aviso: o
símbolo é declarado *weak*, e o `CALL` executa o `ON EXCEPTION`.

---

## 9. Runtime (`runtime/cobol_rt.c`)

A referência de cada função (parâmetros, retorno, regras e exemplos) está
em [`runtime.md`](runtime.md). Esta seção dá a visão geral.

### 9.1 Para que serve

O C gerado (seção 8) é curto porque **não sabe fazer nada sozinho**: ele
só diz *onde* está cada dado e *qual operação* fazer. Quem sabe *como* um
`MOVE`, um `ADD` ou um `DISPLAY` funcionam em COBOL é o runtime.

| Quem | Sabe |
| --- | --- |
| gerador (`gerador.c`) | em que bytes fica cada item, qual é a sua PIC e qual função chamar para cada comando |
| runtime (`cobol_rt.c`) | as regras do COBOL: como um número é guardado, como o `MOVE` converte, como a PIC editada formata, como um arquivo é lido |

A divisão evita repetir a mesma lógica em cada programa gerado. Assim, uma
correção no runtime vale para todos os programas na próxima compilação.

**Como entra no executável.** O runtime não é uma biblioteca compilada à
parte. A segunda linha de todo `.c` gerado é:

```c
#include "/caminho/do/projeto/runtime/cobol_rt.c"
```

Todas as funções são `static`. O programa vira uma única unidade de
compilação, não há biblioteca para ligar, e o GCC descarta o que não é
usado. O caminho vem de `localizar_runtime()` no `cobol.l`; a variável
`COBOL_RUNTIME` pode indicar outro.

### 9.2 Os três tipos básicos

Todo o runtime gira em torno de três tipos, definidos no início do arquivo.

#### `Atrib`: o que a PIC diz sobre um item

```c
typedef struct {
  char tipo;        /* 'X' alfanumérico, 'A' alfabético, '9' numérico,
                       'E' numérico editado, 'G' grupo, 'F' figurativa */
  int digitos;      /* '9': total de dígitos            (PIC S9(3)V99 → 5) */
  int escala;       /* '9': dígitos depois do V         (PIC S9(3)V99 → 2) */
  int sinal;        /* tem S na PIC */
  int sinal_sep, sinal_ini;   /* SIGN SEPARATE / SIGN LEADING */
  const char *pic;  /* 'E': a figura expandida, ex. "-ZZ,ZZ9.99" */
  int justificado, branco_zero;  /* JUSTIFIED RIGHT / BLANK WHEN ZERO */
} Atrib;
```

O gerador emite um `Atrib` constante por item elementar:

```c
static const Atrib AT_1 = {'9', 5, 2, 1, 0, 0, NULL, 0, 0};    /* PRECO  PIC S9(3)V99 */
static const Atrib AT_4 = {'E', 3, 0, 0, 0, 0, "-ZZ,ZZ9.99", 0, 0}; /* TELA */
```

#### `Campo`: um pedaço de memória e a sua PIC

```c
typedef struct {
  unsigned char *d;   /* onde estão os bytes */
  int tam;            /* quantos bytes */
  const Atrib *a;     /* como interpretá-los */
} Campo;
```

É assim que o runtime recebe qualquer dado. O gerador monta um `Campo`
com uma de três macros:

| Macro | Uso | Exemplo |
| --- | --- | --- |
| `RT_CAMPO(ptr, tam, &AT_n)` | um item do programa | `RT_CAMPO(A_1 + 0, 5, &AT_1)` (PRECO) |
| `RT_LIT("texto", n)` | literal alfanumérico | `RT_LIT("ANA", 3)` |
| `RT_FIG("0", 1)` | figurativa (`ZEROS`, `SPACES`, `ALL "*"`): o padrão se repete até encher o destino | `RT_FIG(" ", 1)` |

#### `Dec`: um número durante o cálculo

```c
typedef struct {
  __int128 m;   /* mantissa (inteiro de 128 bits) */
  int e;        /* casas decimais: valor = m / 10^e */
} Dec;
```

Por exemplo, `-12.50` é `{m = -1250, e = 2}`, e `RT_DEC(-125, 1)` também
vale −12,5. Literais numéricos chegam ao C já nesse formato.

**Por que não `double`?** Porque `double` é binário e não representa
`0.1` com exatidão. Em C, `0.1 + 0.2` dá `0.30000000000000004`. O COBOL
exige aritmética decimal exata, já que é usado para dinheiro. Com uma
mantissa inteira de 128 bits cabem até 37 dígitos (`RT_MAX_DIGITOS`), mais
que os 18 de uma PIC. Só `**` com expoente fracionário passa por
`long double`.

### 9.3 Como um número fica na memória

Os itens usam `USAGE DISPLAY`: **um dígito ASCII por byte**, como em um
arquivo COBOL. O `V` não ocupa byte (a vírgula é implícita, guardada em
`Atrib.escala`). O sinal fica embutido no último dígito:

```
PRECO  PIC S9(3)V99  VALUE -12.50          5 bytes: '0' '1' '2' '5' 'p'
                                                     └─ inteiro ─┘└dec┘
QTD    PIC 9(2)      VALUE 3               2 bytes: '0' '3'
NOME   PIC X(6)      VALUE 'ANA'           6 bytes: 'A' 'N' 'A' ' ' ' ' ' '
```

No último byte de um número negativo, os dígitos `0`–`9` viram `p`–`y`
(`'p'` = 0 negativo, `'q'` = 1 negativo...). Essa é a convenção do
GnuCOBOL em ASCII. Com `SIGN SEPARATE`, o sinal ocupa um byte próprio
(`+`/`-`). `rt_valor` também aceita a convenção EBCDIC (`{`, `A`–`I`, `}`,
`J`–`R`), para ler arquivos vindos de mainframe.

### 9.4 A conversão central: `rt_valor` e `rt_guardar`

Quase tudo passa por duas funções que convertem nos dois sentidos:

```
  PRECO (bytes)      rt_valor        Dec          cálculo           Dec            rt_guardar      TOTAL (bytes)
   "0125p"      ───────────────▶  {-1250, 2}  ──── × 3 ────▶  {-3750, 2}  ─────────────────▶   "000375p"
   PIC S9(3)V99                    = -12.50                    = -37.50                       PIC S9(5)V99
```

- **`rt_valor(Campo) → Dec`:** lê os dígitos e o sinal de um campo
  numérico, usando `escala` para saber onde fica a vírgula. Para um campo
  alfanumérico, interpreta o texto (`" 12.50-"`, `"1,234.5"`...). Espaços
  valem zero.
- **`rt_guardar(Campo, Dec, arredondar, checar) → estouro`:** grava um
  número num campo, seguindo as regras do COBOL:
  1. ajusta as casas decimais à `escala` do destino, truncando, ou
     arredondando com `ROUNDED` (`arredondar = 1`);
  2. se a parte inteira não cabe, há **estouro**. Com `checar = 1`
     (`ON SIZE ERROR`), devolve 1 **sem alterar o campo**. Com
     `checar = 0`, descarta os dígitos da esquerda, como o COBOL faz:
     1234 em `PIC 99` vira 34;
  3. escreve os dígitos e embute o sinal se a PIC tiver `S`. Sem `S`, o
     valor fica positivo;
  4. se o destino é editado (`'E'`), chama `rt_editar`. Se é alfanumérico,
     grava os dígitos como texto.

Por isso todo comando aritmético gerado tem a mesma forma: **ler com
`rt_valor` → calcular com `Dec` → gravar com `rt_guardar`**. Veja o
`MULTIPLY PRECO BY QTD GIVING TOTAL ON SIZE ERROR DISPLAY 'ESTOUROU'`:

```c
{
  int e_ = 0;
  rt_erro_calculo = 0;                                   /* zera o aviso de divisão por zero */
  Dec a_ = rt_valor(RT_CAMPO(A_1 + 0, 5, &AT_1));         /* PRECO → -12.50 */
  Dec b_ = rt_valor(RT_CAMPO(A_2 + 0, 2, &AT_2));         /* QTD   → 3      */
  Dec r_ = rt_multiplica(a_, b_);                         /* -37.50         */
  if (!rt_erro_calculo)
    e_ |= rt_guardar(RT_CAMPO(A_3 + 0, 7, &AT_3), r_, 0, 1);   /* checar = 1 */
  if (e_ || rt_erro_calculo) {                            /* ON SIZE ERROR  */
    rt_exibir(RT_LIT("ESTOUROU", 8));
    rt_fim_linha();
  }
}
```

### 9.5 Aritmética com `Dec`

| Função | O que faz |
| --- | --- |
| `rt_soma`, `rt_subtrai` | alinham as casas decimais (`rt_alinhar`) e somam as mantissas |
| `rt_multiplica` | multiplica mantissas e soma as escalas (`{125,1} × {3,0} = {375,1}`) |
| `rt_divide` | calcula com 24 casas decimais (`RT_ESCALA_DIVISAO`); divisão por zero liga `rt_erro_calculo` e devolve 0 |
| `rt_potencia`, `rt_negativo` | `**` e menos unário |
| `rt_escala(dec, e, arredondar)` | muda o número de casas, truncando ou arredondando |
| `rt_compara_num(a, b)` | devolve −1, 0 ou 1 |
| `rt_inteiro(dec)` | converte para `long long` (subscritos, `PERFORM n TIMES`) |

Os resultados intermediários **não** são truncados: só `rt_guardar`, no
destino final, aplica a PIC. É o que o COBOL especifica:
`COMPUTE X = 10 / 3 * 3` usa a divisão com 24 casas antes de multiplicar.

### 9.6 `MOVE`: `rt_mover(destino, origem)`

O `MOVE` do COBOL não é uma cópia de bytes: o resultado depende das
categorias da origem e do destino. `rt_mover` decide assim:

| Origem → destino | Regra | Exemplo |
| --- | --- | --- |
| qualquer → numérico ou editado | `rt_guardar(destino, rt_valor(origem))`: alinha pela vírgula | `"12.5"` → `PIC 9(3)V99` = `01250` |
| numérico → alfanumérico | copia os dígitos sem o sinal, alinhados à esquerda | `-0042` → `PIC X(6)` = `"0042  "` |
| alfanumérico → alfanumérico | copia à esquerda; preenche com espaços ou trunca à direita | `"ANA"` → `PIC X(6)` = `"ANA   "` |
| com `JUSTIFIED RIGHT` | alinha à direita | `"ANA"` → `"   ANA"` |
| grupo ↔ qualquer | cópia de bytes, sem conversão (como no COBOL) | |
| figurativa → qualquer | repete o padrão (`SPACES`, `ALL "*"`); `ZEROS` em numérico grava zero | |

`rt_limpar` é o "valor padrão" usado por `INITIALIZE` e na inicialização:
zero para numéricos e espaços para o resto.

### 9.7 PIC editada: `rt_editar`

Um item editado (`Z`, `*`, `$`, `,`, `.`, `+`, `-`, `CR`, `DB`, `B`, `0`,
`/`) só serve para exibir. `rt_editar` recebe o valor e monta o texto
posição por posição, seguindo a figura guardada em `Atrib.pic`: supressão
de zeros, inserção de separadores, sinal fixo ou flutuante e
`BLANK WHEN ZERO`. Com `DECIMAL-POINT IS COMMA`, ponto e vírgula trocam de
papel (`rt_virgula`).

```
MOVE TOTAL TO TELA      TOTAL PIC S9(5)V99 = -37.50     TELA PIC -ZZ,ZZ9.99
                                                         → "-    37.50"
```

### 9.8 Comparações e testes de classe

- `rt_compara_num(Dec, Dec)` compara números com escalas diferentes
  (`1.50 = 1.5`).
- `rt_compara_alfa(Campo, Campo)` compara byte a byte e completa o menor
  com espaços, como o COBOL: `"ANA" = "ANA   "` é verdadeiro. Figurativas
  repetem o padrão.
- `rt_classe(Campo, "NUMERIC" | "ALPHABETIC" | "POSITIVE" | ...)`
  implementa os testes `IS NUMERIC` e semelhantes, levando em conta o
  sinal embutido.

O gerador escolhe entre a comparação numérica e a alfanumérica pelas
categorias dos dois lados (seção 8.3).

### 9.9 `DISPLAY` e `ACCEPT`

- `DISPLAY A " " B` vira uma chamada `rt_exibir(campo)` por item, seguida
  de `rt_fim_linha()` (sem `WITH NO ADVANCING`, quebra a linha). Número com
  `V` ou `S` é mostrado como no GnuCOBOL, com sinal e ponto:
  `TOTAL PIC S9(5)V99` sai `-00037.50`. Os outros campos saem byte a byte.
- `ACCEPT X` (`rt_aceitar`) lê uma linha da entrada padrão. Para destino
  numérico, converte o texto com o mesmo leitor do `rt_valor`; para
  alfanumérico, copia e completa com espaços.
- `ACCEPT X FROM DATE/TIME/DAY...` (`rt_aceitar_data`) monta o texto com
  `strftime` e faz um `rt_mover`.
- Se a entrada acabou, `ACCEPT` devolve vazio. Depois de 10 tentativas sem
  entrada, encerra (seção 9.12).

### 9.10 Arquivos

Cada `SELECT` vira uma variável `Arquivo` gerada, ligada à área do `FD`:

```c
static Arquivo ARQ_0 = {.nome = "SAIDA", .destino = "saida.txt",
                        .organizacao = RT_LINHA, .registro = A_0,
                        .tam_registro = sizeof A_0};
```

`registro` aponta para a área do `FD` (`A_0`): `READ` escreve direto nos
bytes que o programa usa como registro, e `WRITE` lê de lá.

| Comando | Função | Comportamento |
| --- | --- | --- |
| `OPEN` | `rt_abrir(&ARQ, modo, linha)` | `INPUT`=`rb`, `OUTPUT`=`wb`, `I-O`=`r+b`, `EXTEND`=`ab`. O nome físico pode ser trocado pela variável de ambiente `DD_<destino>` |
| `READ` | `rt_ler` | devolve 0 (leu), 1 (fim: executa `AT END`) ou 2 (erro) |
| `WRITE` | `rt_escrever` | aceita `ADVANCING n LINES/PAGE` |
| `REWRITE` | `rt_regravar` | volta à posição do último `READ` e regrava |
| `CLOSE` | `rt_fechar` | |

**Organização.** `LINE SEQUENTIAL` tem um registro por linha de texto: os
espaços à direita são cortados na gravação e devolvidos na leitura.
`SEQUENTIAL` usa registros de tamanho fixo, com bytes crus. `INDEXED` e
`RELATIVE` são tratados como sequenciais, e o gerador avisa.

**`FILE STATUS`.** Cada operação produz um código de dois dígitos
(`rt_status`):

| Código | Significado |
| --- | --- |
| `00` | sucesso |
| `05` | `OPEN` de arquivo `OPTIONAL` que não existe |
| `10` | fim de arquivo |
| `35` | `OPEN INPUT` de arquivo que não existe |
| `37` | não foi possível abrir para gravação |
| `41` / `42` | `OPEN` de arquivo já aberto / `CLOSE` de arquivo fechado |
| `43` | `REWRITE` sem `READ` anterior |
| `47` / `48` | `READ` ou `WRITE` no modo errado |

Se o programa declarou `FILE STATUS IS WS-STATUS`, o código é gravado
nesse campo, e o programa decide o que fazer. Se não declarou, códigos
`3x` e `4x` encerram o programa com mensagem (seção 9.12), para o erro não
passar despercebido.

### 9.11 Outros grupos de funções

| Grupo | Funções | Observação |
| --- | --- | --- |
| subscritos e referência parcial | `rt_indice`, `rt_parcial` | conferem os limites e encerram com erro se `T(0)` ou `X(5:10)` saem do campo |
| texto | `rt_string`, `rt_unstring`, `rt_inspect`, `rt_converter` | `STRING`, `UNSTRING`, `INSPECT TALLYING/REPLACING`, `INSPECT CONVERTING` |
| funções intrínsecas | `rt_f_*` (`rt_f_maiusculas`, `rt_f_aparar`, `rt_f_data_atual`, `rt_f_mod`...) | resultados de texto ficam num anel de 16 buffers temporários (`rt_temporario`), suficiente para as funções aninhadas de uma instrução |

### 9.12 Erros e proteções em tempo de execução

`rt_abortar(linha, mensagem)` é a saída de emergência. Ela descarrega o
`stdout`, imprime

```
PROG: erro em tempo de execucao (linha 24 do fonte): subscrito 11 fora dos limites (1 a 10)
```

e encerra com código 1. A linha é a do fonte COBOL, que o gerador passa
como argumento. Se a linha é de um copybook, a tabela `rt_origens` (seção
3.5) converte o número: `(linha 3 de COD001A.cpy)`.

Duas proteções evitam que um programa trave ou quebre:

- **`rt_entrar_perform()`**, chamada no início de `executar()`. Cada
  `PERFORM` é uma chamada C, então um parágrafo que faz `PERFORM` de si
  mesmo sem parar estouraria a pilha (segmentation fault). A função mede
  a profundidade da pilha e, a 3/4 do limite (`ulimit -s`), encerra com
  `PERFORM aninhado demais`.
- **Limite de `ACCEPT` sem entrada.** Um menu que repete a pergunta quando
  recebe resposta vazia ficaria em laço infinito quando a entrada acaba.
  Na 11ª tentativa, o programa encerra com `ACCEPT sem dados`.

### 9.13 Ciclo de vida de um programa gerado

```
main()
 ├─ rt_iniciar("PROG", virgula)   nome para as mensagens; liga DECIMAL-POINT IS COMMA
 ├─ inicializar()                 (gerado)
 │    ├─ memset(A_n, ' ')         toda área começa com espaços
 │    ├─ rt_limpar(...)           numéricos viram zero
 │    ├─ rt_guardar / rt_mover    aplicam os VALUE
 │    └─ rt_registrar(&ARQ_n)     guarda os arquivos para o fechamento final
 ├─ executar(0, -1)               (gerado) a PROCEDURE DIVISION
 └─ rt_parar(codigo)              STOP RUN: fecha os arquivos abertos e chama exit()
```

Em um subprograma (`CALL`, seção 8.4), não há `main`. `COB_NOME` chama
`inicializar()` só na primeira vez, e `GOBACK` volta por `longjmp`.

### 9.14 Exemplo completo

Este programa, compilado e executado, exercita as partes acima:

```cobol
       01 PRECO   PIC S9(3)V99 VALUE -12.5.
       01 QTD     PIC 9(2)     VALUE 3.
       01 TOTAL   PIC S9(5)V99.
       01 TELA    PIC -ZZ,ZZ9.99.
       01 NOME    PIC X(6)     VALUE 'ANA'.
       ...
           MULTIPLY PRECO BY QTD GIVING TOTAL       *> rt_valor, rt_multiplica, rt_guardar
           MOVE TOTAL TO TELA                       *> rt_mover → rt_guardar → rt_editar
           DISPLAY TOTAL ' ' TELA ' [' NOME ']'     *> rt_exibir ×6, rt_fim_linha
           OPEN OUTPUT SAIDA                        *> rt_abrir
           MOVE NOME TO LINHA                       *> rt_mover (alfanumérico)
           WRITE LINHA                              *> rt_escrever (LINE SEQUENTIAL)
           CLOSE SAIDA                              *> rt_fechar
```

Saída: `-00037.50 -    37.50 [ANA   ]`. O arquivo `saida.txt` fica com a
linha `ANA`: na gravação `LINE SEQUENTIAL`, os espaços à direita do
registro são cortados.

### 9.15 Ao mexer no runtime

- Ele é incluído **como texto** em cada programa. Depois de alterá-lo, os
  programas precisam ser compilados de novo; não é preciso recompilar o
  compilador.
- Tudo deve continuar `static`, e os nomes devem começar com `rt_`/`RT_`,
  para não colidir com os nomes gerados (`A_n`, `AT_n`, `P0`...).
- Um comando novo normalmente precisa de uma função nova aqui e de uma
  chamada a ela em `comando()` no `gerador.c` (seção 11).

---

## 10. Severidade dos erros (seção 6)

### 10.1 Os quatro níveis da especificação

A seção 6 define quatro níveis. O que decide o nível é uma pergunta
simples: **o programa ainda pode ser traduzido e executado como o autor
pretendia?**

| Letra | Nível | Significado | A compilação continua? | Código de saída |
| --- | --- | --- | --- | --- |
| `I` | Informativo | sugestão de estilo ou observação; o programa está correto | sim | 0 |
| `W` | Aviso (*warning*) | o programa é válido, mas algo pode não sair como o autor espera | sim | 0 |
| `E` | Erro | o programa viola a gramática ou uma regra semântica; não há como traduzi-lo com segurança | não: nada é gerado nem ligado | 1 |
| `S` | Severo | falha catastrófica: o próprio compilador não consegue continuar | não | 1 ou 2 |

O ponto central está entre `W` e `E`. Um `W` descreve algo que **tem um
comportamento definido**, mesmo que talvez indesejado: um `MOVE` que trunca
sempre trunca do mesmo jeito. Um `E` descreve algo **sem significado
válido**: não existe resultado correto para um `MOVE` de letras para um
campo numérico. Por isso só `E` e `S` impedem a linkedição, como pede a
seção 6.

### 10.2 Exemplo com três níveis

```cobol
       01 NOME   PIC A(5) VALUE 'JOSE'.
       01 CURTO  PIC X(2).
       01 IDADE  PIC 9(2) VALUE 0.
       PROCEDURE DIVISION.
           MOVE 'ABCDE' TO CURTO
           MOVE NOME TO IDADE
```

```
[I] Info semantica em sev.cob, linha 6, coluna 8: item 'CURTO' sem VALUE (sem valor inicial definido)
[W] Aviso semantico em sev.cob, linha 9, coluna 12: MOVE de '"ABCDE"' (5 posicoes) para 'CURTO' (2 posicoes): dado sera truncado
[E] Erro semantico em sev.cob, linha 10, coluna 12: MOVE incompativel: dado alfabetico 'NOME' nao pode ser movido para o item numerico 'IDADE'
```

O compilador sai com código 1 e não cria o executável. Se a linha 10 for
removida, sobram `I` e `W`: o programa compila, executa, e `CURTO` recebe
`AB`.

### 10.3 Exemplos de cada nível no código

Os textos estão em `semantico.c`. Para ver a lista completa, procure por
`reportar(SEV_`.

| Nível | Exemplos de situações |
| --- | --- |
| `I` (`SEV_INFO`) | item elementar sem `VALUE`; item declarado e nunca usado; PIC editada (`ZZ9.99`), tratada como alfanumérica nas regras de tipo |
| `W` (`SEV_AVISO`) | `MOVE` ou `VALUE` que trunca; valor negativo em item sem `S`; comparação entre numérico e não numérico; `SELECT` sem `FD` quando o arquivo nunca é usado; programa sem `STOP RUN`; PIC numérica com mais de 18 dígitos |
| `E` (`SEV_ERRO`) | as quatro regras da seção 4 (`MOVE` de `PIC A` para `PIC 9`, nome duplicado, `PERFORM`/`GO TO` sem destino, arquivo sem `SELECT` ou `FD`); variável não declarada; referência ambígua; PIC inválida; operando não numérico em aritmética; nível 88 sem `VALUE` |
| `S` (`SEV_SEVERO`) | a AST chegou vazia; memória insuficiente (a semântica encerra na hora com código 2) |

Um mesmo problema pode mudar de nível conforme o contexto. Um `SELECT` sem
`FD` é só `W` enquanto o arquivo não é usado; quando um `OPEN` usa esse
arquivo, surge um `E` no `OPEN` (regra 4 da seção 4).

**Item sem `VALUE`.** A seção 3.3 chama `VALUE` de "mandatória", mas
muitos programas reais (inclusive os oficiais) declaram campos sem
`VALUE`. Por isso o padrão é `I`. Compilando o compilador com
`-DVALUE_OBRIGATORIO`, esse caso passa a ser `E` (macro
`SEV_VALUE_AUSENTE` em `semantico.c`).

### 10.4 Severidade nas outras etapas

Só a semântica imprime a letra. As outras etapas usam o próprio formato,
mas cada mensagem corresponde a um nível e tem o mesmo efeito:

| Etapa | Mensagem | Nível equivalente | Efeito |
| --- | --- | --- | --- |
| pré-processamento/`COPY` | `arquivo:L:C: erro de COPY: copybook 'X' nao encontrado (procurado em ...)` | `E` | conta como erro léxico; o parser não roda |
| léxico | `arquivo: Erro lexico linha L, coluna C: identificador com mais de 30 caracteres` | `E` | os erros léxicos são todos listados; o parser não roda |
| sintático | `arquivo:L:C: erro sintatico: esperado X, encontrado Y` | `E` | a análise **para no primeiro erro**; a semântica não roda |
| sintático | `arquivo:L:C: aviso: paragrafo 'P' fora da Area A` | `W` | nenhum |
| semântico | `[I]`, `[W]`, `[E]`, `[S]` ... | o da letra | só `E` e `S` interrompem |
| geração | `arquivo:L:C: aviso de geracao: ALTER nao e suportado na geracao de codigo: instrucao ignorada` | `W` | nenhum; a instrução é omitida do C |
| geração | `arquivo:L:C: erro de geracao: ...` | `E` | o C é escrito, mas o GCC não é chamado |
| geração | `erro de geracao: o GCC nao compilou`, ou o runtime não foi encontrado | `S` | falha do ambiente, não do fonte |
| abertura do fonte | `arquivo: No such file or directory` | `S` | nada roda |

**Por que o sintático para no primeiro erro e a semântica não?** Depois de
um erro sintático, o parser não sabe onde está na gramática; continuar
produziria uma cascata de erros falsos. Na semântica, cada verificação é
independente, então dá para relatar tudo. A semântica ainda evita cascatas
de outro jeito: um item com PIC inválida recebe a categoria `CAT_NENHUMA`,
e nenhuma regra de tipo reclama dele de novo.

**Limitação conhecida:** as mensagens léxicas, sintáticas e de geração não
mostram a letra. A equivalência acima vale pelo efeito, não pelo texto. Para
uniformizar, bastaria trocar o prefixo dessas mensagens por `[E]`/`[W]`/`[S]`.

### 10.5 Como a severidade vira o código de saída

O `executar_parser`, no fim do `cobol.l`, encadeia as decisões:

```
quantidade_de_erros > 0 (léxico/COPY)      → parser não roda           → código 1
analisar_sintaxe() != 0                    → semântica não roda        → código 1
semantico_houve_erros() (algum E ou S)     → geração não roda          → código 1
gerar_codigo() com erros de geração        → GCC não é chamado         → código 1
GCC falhou                                 → sem executável            → código 1
nada disso                                 → o executável é criado       → código 0
```

Avisos (`W`) e informativos (`I`) nunca alteram esse caminho. Quando o
código é 1, **nenhum executável é criado**. A `GERACAO DE CODIGO` mostra
`Nao executada: o fonte tem erros; nenhum executavel foi gerado.`

Em todas as etapas, o arquivo e a linha vêm de
`origem_arquivo`/`origem_linha` (seção 3.5). Assim, um erro dentro de um
copybook aponta o copybook, e não o fonte que fez o `COPY`.

### 10.6 Erros em tempo de execução

Eles ficam fora da escala da seção 6, que trata da compilação. O programa
já foi gerado; o problema aparece com os dados reais. Exemplos: subscrito
fora dos limites, `PERFORM` recursivo sem fim, `ACCEPT` sem entrada. O
runtime (`rt_abortar`) imprime
`PROG: erro em tempo de execucao (linha L do fonte): ...` e encerra o
programa com código 1.

### 10.7 Ao criar uma verificação nova

Para escolher o nível, faça três perguntas em ordem:

1. O compilador consegue continuar? Se não, use `S`.
2. Existe uma tradução correta e bem definida para o que foi escrito? Se
   não, use `E`.
3. O resultado pode surpreender o autor (perda de dados, comparação
   estranha)? Se sim, use `W`. Se for só estilo ou informação, use `I`.

---

## 11. Como adicionar um comando novo (roteiro)

Este roteiro mostra o caminho de um recurso por todas as etapas:

1. **Léxico:** se o verbo for uma palavra nova, declare o token
   (`%token <idx> K_NOVO "NOVO"`) e acrescente-o à tabela `palavras[]` no
   `parser.y`; se for verbo, também a `eh_verbo()`.
2. **AST:** crie `CMD_NOVO` em `TipoComando` (`ast.h`) e, se precisar,
   campos novos em `Comando`.
3. **Sintático:** escreva a regra `i_novo` no `parser.y` e acrescente-a a
   `instrucao`. Crie o nó com `novo_comando` numa ação logo depois do verbo
   e preencha **as duas camadas** (seção 6.2). Os nomes usados vão para a
   semântica com `para_semantica`/`verificar_expr`. Rode o `bison`: se o
   número de conflitos mudar, confira com `-Wcounterexamples` se são do tipo
   "o mais interno leva" antes de atualizar o `%expect`.
4. **Semântico:** se houver regra específica, trate `CMD_NOVO` em
   `analisar_comandos`. A resolução de nomes do `verificar` já é automática.
5. **Geração:** trate `CMD_NOVO` em `comando()` no `gerador.c`, emitindo C
   que chame funções do runtime.
6. **Runtime:** se a operação não existir, crie uma função `rt_...` em
   `cobol_rt.c`.
7. **Teste:** acrescente um caso em `tests/test_parser.py` (`GeracaoTest`
   compila, executa e compara a saída).
