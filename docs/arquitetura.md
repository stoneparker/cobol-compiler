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
 ┌──────────────────────┐   parser.c
 │ 3. ANÁLISE SINTÁTICA │   descendente recursivo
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
        │  saida/programa.c  (inclui runtime/cobol_rt.c)
        ▼
 ┌──────────────────────┐   gcc
 │ 6. COMPILAÇÃO DO C   │
 └──────────────────────┘
        │
        ▼
 saida/programa  (executável)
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
| `parser.c` | analisador sintático; monta a AST |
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

**Execução:** `./saida/soma` imprime `TOTAL: 0010`.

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
`palavra_sintatica` no `parser.c`.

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
  o Flex reconhece uma palavra, e `palavra_sintatica()` (no `parser.c`)
  consulta a lista `reservadas[]` e devolve `RESERVADA` ou `IDENTIFICADOR`.
  Isso mantém o lexer pequeno: o parser compara o texto (`atual(p, "TO")`).
- **Literais:** numéricos (`-123.45`) e alfanuméricos (`'...'` ou `"..."`).
  Literal sem fechamento é erro léxico.
- **Pontuação e operadores:** `.`, `,`, `;`, `(`, `)`, `:`, `=`, `<`, `>`,
  `+`, `-`, `*`, `/`, `**`.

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

**Onde:** `parser.c`. **Entrada:** `TokenCobol[]`. **Saída:** `Programa*`
(a AST) e código 0/1.

### 5.1 Técnica: descendente recursivo

Há **uma função C para cada regra da gramática**, e as funções chamam umas
às outras como a gramática manda. A regra da seção 3:

```
<Program> ::= <IdentificationDivision> [<EnvironmentDivision>] [<DataDivision>] <ProcedureDivision>
```

vira, em `analisar_sintaxe`:

```c
identificacao(&p);                          /* obrigatória */
if (atual(&p, "ENVIRONMENT")) ambiente(&p); /* opcional */
if (atual(&p, "DATA")) dados(&p);           /* opcional */
procedimento(&p);                           /* obrigatória */
```

O estado fica na struct `Parser`: `p->token` aponta o token atual. As
primitivas usadas em todo o arquivo são:

| Função | Faz |
| --- | --- |
| `atual(p, "X")` | o token atual é `X`? (não consome) |
| `aceitar(p, "X")` | se for `X`, consome e devolve 1; senão devolve 0 |
| `exigir(p, "X")` | consome `X` ou dá erro "esperado X" |
| `erro(p, "...")` | imprime `arquivo:L:C: erro sintatico: esperado ..., encontrado ...` e aborta |
| `aviso(p, t, ...)` | aviso W que não impede a compilação (ex.: nível 01 fora da Área A) |

O primeiro erro sintático **para a análise**: `erro()` faz `longjmp` de
volta para `analisar_sintaxe`, que devolve 1. Não há recuperação de erros.

### 5.2 Organização por divisão

- `identificacao`: `PROGRAM-ID` e parágrafos como `AUTHOR`.
- `ambiente`: `CONFIGURATION SECTION` (`DECIMAL-POINT IS COMMA` liga
  `virgula_decimal`) e `FILE-CONTROL` (`selecao_arquivo` monta cada
  `Selecao`).
- `dados`: seções `FILE` (com `descritor_arquivo` para cada `FD`),
  `WORKING-STORAGE`, `LOCAL-STORAGE` e `LINKAGE`. Cada declaração passa por
  `declaracao` (nível, nome, `PIC`, `VALUE`, `OCCURS`, `REDEFINES`,
  `USAGE`...) e vira um `ItemDados`.
- `procedimento`: `USING`, seções, parágrafos e sentenças. Cada comando é
  reconhecido por `instrucao`, que tem um ramo por verbo (`MOVE`, `IF`,
  `PERFORM`, `EVALUATE`...).

### 5.3 Expressões e condições

- **Expressões aritméticas** (`expressao_com_precedencia`): técnica de
  *precedence climbing*; `**` tem prioridade maior que `* /`, que tem
  prioridade maior que `+ -`. Resultado: árvore de `Expr` (`EX_BIN`, `EX_NEG`,
  folhas `EX_NUM`/`EX_STR`/`EX_REF`/`EX_FUNC`).
- **Referências** (`referencia`): `NOME OF GRUPO`, subscritos `TAB(I)`,
  referência parcial `NOME(1:3)` e `LENGTH OF`.
- **Condições**: a cadeia `condicao → cond_ou → cond_e → cond_nao →
  cond_primaria → relacao` dá a precedência `NOT` > `AND` > `OR`. A struct
  `Abreviacao` implementa as condições abreviadas do COBOL: `A = 1 OR 2`
  vira `A = 1 OR A = 2`. Nome de nível 88 e teste de classe (`IS NUMERIC`)
  também são tratados ali.

### 5.4 Duas saídas do parser

1. **Impressão de depuração** no stdout (o "resultado das divisões", com
   `[linha] comando`), acumulada em `p->resumo`.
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

`reportar(sev, pos, ...)` **acumula** os diagnósticos em vez de imprimir na
hora. No fim, `emitir_diagnosticos` ordena por posição e imprime:

```
[E] Erro semantico em prog.cob, linha 19, coluna 8: identificador 'DUPLO' duplicado ...
```

| Letra | Severidade | Efeito |
| --- | --- | --- |
| `I` | informativo | nada (ex.: item sem `VALUE`, item não usado) |
| `W` | aviso | nada (ex.: truncamento em `MOVE`) |
| `E` | erro | `semantico_houve_erros()` devolve 1 → sem geração, código 1 |
| `S` | severo | idem |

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

O runtime não é compilado separadamente: o `.c` gerado faz
`#include "/caminho/runtime/cobol_rt.c"` e todas as funções são `static`.

| Parte | Conceito |
| --- | --- |
| `Dec` | número decimal: mantissa `__int128` (até 37 dígitos) + expoente. Toda a aritmética é exata, sem `double` |
| `rt_valor` / `rt_guardar` | converte entre os bytes do campo e `Dec`; `rt_guardar` alinha a vírgula, trunca ou arredonda (`ROUNDED`) e indica estouro (`ON SIZE ERROR`) |
| `rt_mover` | o `MOVE` completo: alfanumérico (preenche com espaços ou trunca), numérico (alinha pela vírgula) e edição de PIC (`rt_editar`: `Z`, `*`, `$`, `CR`...) |
| `rt_exibir` / `rt_aceitar` | `DISPLAY` e `ACCEPT` |
| `rt_abrir/ler/escrever/fechar` | arquivos `LINE SEQUENTIAL` e `SEQUENTIAL`, com `FILE STATUS` |
| `rt_string`, `rt_unstring`, `rt_inspect` | comandos de texto |
| `rt_f_*` | funções intrínsecas (`FUNCTION UPPER-CASE`...) |
| `rt_abortar(linha, ...)` | erro em tempo de execução com a linha do fonte COBOL |
| `rt_entrar_perform` / limite do `ACCEPT` | proteções: `PERFORM` recursivo sem fim e `ACCEPT` sem entrada encerram com mensagem, em vez de estourar a pilha ou travar |

---

## 10. Diagnósticos e códigos de saída: visão de conjunto

| Etapa | Formato | Interrompe? |
| --- | --- | --- |
| pré-processamento/`COPY` | `arquivo:L:C: erro de COPY: ...` | sim (conta como erro léxico) |
| léxico | `arquivo: Erro lexico linha L, coluna C: ...` | sim, o parser não roda |
| sintático | `arquivo:L:C: erro sintatico: esperado X, encontrado Y` | sim, no primeiro erro |
| sintático (aviso) | `arquivo:L:C: aviso: ...` | não |
| semântico | `[I/W/E/S] ... em arquivo, linha L, coluna C: ...` | só com `E` ou `S` |
| geração | `arquivo:L:C: erro/aviso de geracao: ...` | só com erro |
| execução | `PROG: erro em tempo de execucao (linha L do fonte): ...` | o programa sai com código 1 |

Em todas as etapas, `arquivo` e `L` vêm de `origem_arquivo`/`origem_linha`
(seção 3.5), então um erro dentro de um copybook aponta o copybook.

Código de saída do compilador: **0** se gerou o executável, **1** se alguma
etapa encontrou erro. Nesse caso, nenhum executável é criado.

---

## 11. Como adicionar um comando novo (roteiro)

Este roteiro mostra o caminho de um recurso por todas as etapas:

1. **Léxico:** se o verbo for uma palavra nova, acrescente-o a
   `reservadas[]` no `parser.c`.
2. **AST:** crie `CMD_NOVO` em `TipoComando` (`ast.h`) e, se precisar,
   campos novos em `Comando`.
3. **Sintático:** acrescente um ramo em `instrucao()`: reconheça a sintaxe
   com `aceitar`/`exigir`, crie o nó com `novo_comando` e preencha **as duas
   camadas** (seção 6.2). Os nomes usados vão para a semântica com
   `para_semantica`/`verificar_expr`.
4. **Semântico:** se houver regra específica, trate `CMD_NOVO` em
   `analisar_comandos`. A resolução de nomes do `verificar` já é automática.
5. **Geração:** trate `CMD_NOVO` em `comando()` no `gerador.c`, emitindo C
   que chame funções do runtime.
6. **Runtime:** se a operação não existir, crie uma função `rt_...` em
   `cobol_rt.c`.
7. **Teste:** acrescente um caso em `tests/test_parser.py` (`GeracaoTest`
   compila, executa e compara a saída).
