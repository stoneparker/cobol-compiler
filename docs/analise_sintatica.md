# Análise sintática: regras e validações

Este documento lista tudo o que o parser (`parser.y`) aceita, exige e
recusa, e diz, para cada item, **como** a regra foi implementada:

| Marca | Implementação | Onde fica |
| --- | --- | --- |
| **[B]** | **Bison direto**: a regra é só gramática (produções, opcionais, listas, precedência). | seção de regras do `parser.y` (entre os `%%`) |
| **[A]** | **Adaptador**: o `yylex` olha os tokens vizinhos ou o contexto e entrega ao Bison um token mais específico. | `classificar`, `classificar_palavra`, `classificar_identificador`, `yylex` |
| **[V]** | **Validação em ação**: código C dentro da regra confere o *valor* do token ou um estado acumulado e chama `erro_em`. | ações `{ ... }` e funções auxiliares (`iniciar_declaracao`, `validar_figura`...) |
| **[W]** | **Aviso**: alerta que não interrompe a compilação (`area_a`/`aviso`). | ações |
| **[M]** | **Mensagem adaptada**: o erro é detectado pelo Bison, mas o texto "esperado X" é escolhido por `mensagem_de_erro`. | `mensagem_de_erro`, `yyreport_syntax_error` |

A visão de arquitetura (técnica LALR(1), opções do Bison, conflitos) está em
[`arquitetura.md`, seção 5](arquitetura.md#5-análise-sintática). Aqui o foco
são as regras da linguagem.

---

## 1. Por que nem tudo cabe no Bison

O Bison gera um parser LALR(1): ele decide cada passo olhando **um** token
adiante, e só conhece o **tipo** do token, nunca o texto nem a coluna. Três
características do COBOL não cabem nisso, e por isso existem as marcas
[A], [V] e [M]:

1. **Palavras que mudam de papel conforme o que vem depois.** `NOT` pode
   negar uma comparação (`NOT =`), um teste de classe (`NOT NUMERIC`), uma
   frase condicional (`NOT AT END`, `NOT ON SIZE ERROR`) ou uma condição
   inteira (`NOT (A = 1)`). Para o Bison escolher com um token de
   antecipação, o adaptador olha o token seguinte e entrega `K_NOT_CMP`,
   `K_NOT_CLASSE`, `K_NOT_AT`... O mesmo vale para `DATA DIVISION` (cabeçalho)
   contra `DATA` (palavra de `INITIALIZE ... DATA BY`), `END PROGRAM` contra
   `AT END`, `NEXT SENTENCE` contra `READ ... NEXT`, entre outros.
2. **Informação que não está no tipo do token.** A coluna (Área A × Área
   B), o valor numérico (nível 01–49, `OCCURS 2.5`) e o conteúdo da figura
   `PIC` são atributos do token. A gramática não os vê: ou o adaptador os
   transforma em tipos diferentes (rótulo na Área A vira `T_ID_A`), ou uma
   ação confere o valor depois que a regra casa.
3. **Fim de construção sem terminador.** Em COBOL, um parágrafo termina
   quando aparece outro rótulo, e uma lista de operandos termina quando
   aparece algo que não é operando. Sem a coluna, `A.` no fim de uma
   lista e `A.` como novo parágrafo são indistinguíveis.

Além disso, o compilador já tinha mensagens de erro definidas (e testadas)
antes do Bison. O Bison sabe *onde* está o erro e *quais tokens* seriam
aceitos, mas não escreve "esperado nome de paragrafo ou secao": essa
tradução é a camada [M].

---

## 2. Estrutura do programa

| # | Regra | Como | Mensagem quando falha |
| --- | --- | --- | --- |
| 2.1 | O programa é `IDENTIFICATION DIVISION`, `[ENVIRONMENT DIVISION]`, `[DATA DIVISION]`, `PROCEDURE DIVISION`, nessa ordem. | [B] `programa: identificacao ambiente_opt dados_opt procedimento` | `esperado IDENTIFICATION` / `esperado PROCEDURE` [M] |
| 2.2 | `ID DIVISION` é sinônimo de `IDENTIFICATION DIVISION`. | [A] `ID` vira `K_ID_DIV` quando seguido de `DIVISION` (ou `K_ID_INICIO` no começo do arquivo), porque `ID` também é um identificador válido no resto do programa. | — |
| 2.3 | Cada cabeçalho de divisão é `nome DIVISION .`. | [B] + [A] `IDENTIFICATION`, `ENVIRONMENT`, `DATA` e `PROCEDURE` seguidos de `DIVISION` viram `K_*_DIV`, para o cabeçalho ser reconhecido já na primeira palavra, sem confundir com outros usos dela (`DATA` em `INITIALIZE ... REPLACING ... DATA BY`). | `esperado DIVISION`, `esperado .` [M] |
| 2.4 | `PROGRAM-ID. nome [IS] [INITIAL\|COMMON] [PROGRAM].` é obrigatório; o nome pode ser palavra ou literal (`"PROG-1"`), e as aspas são retiradas do nome. | [B] para a forma; ação para remover as aspas. | `esperado PROGRAM-ID` [M] |
| 2.5 | `END PROGRAM nome.` é opcional, e nada pode vir depois dele. | [B] `fim_programa_opt` + [A] `END` seguido de `PROGRAM` vira `K_END_PROGRAM` (senão `END` seria o `AT END` de um `READ` sem ponto). | `esperado fim do arquivo` [M] |
| 2.6 | Arquivo que termina antes da `PROCEDURE DIVISION` ou no meio de uma sentença. | [B] | `esperado PROCEDURE` / `esperado .`, com `encontrado fim do arquivo` |
| 2.7 | Cabeçalhos de divisão e de seção, parágrafos, níveis 01/77 e `FD`/`SD` devem começar na Área A (colunas 8 a 11). | [W] `area_a`: o Bison não vê a coluna; é aviso, não erro, porque fontes reais recuam esses itens. | `aviso: nivel '01' fora da Area A (colunas 8 a 11)` |

## 3. IDENTIFICATION DIVISION

| # | Regra | Como |
| --- | --- | --- |
| 3.1 | Parágrafos opcionais `AUTHOR`, `INSTALLATION`, `DATE-WRITTEN`, `DATE-COMPILED`, `SECURITY`, `REMARKS`, em qualquer quantidade. | [B] `paragrafos_ident` |
| 3.2 | O conteúdo desses parágrafos é **texto livre** (entrada de comentário), que pode conter pontos (`2018.02.26`) e palavras reservadas, até o próximo parágrafo ou cabeçalho de divisão. | [A] o `yylex` junta o trecho inteiro num único token `T_TEXTO` (`fim_comentario`). Uma gramática não consegue dizer "aceite qualquer coisa, inclusive palavras-chave, até X". |
| 3.3 | O texto livre precisa terminar com ponto. | [V] ação de `comentario_opt` (`esperado .`) |

## 4. ENVIRONMENT DIVISION

| # | Regra | Como |
| --- | --- | --- |
| 4.1 | `CONFIGURATION SECTION` e `INPUT-OUTPUT SECTION` opcionais, nessa ordem. | [B] |
| 4.2 | `SOURCE-COMPUTER`, `OBJECT-COMPUTER`, `SPECIAL-NAMES`, `REPOSITORY` e `I-O-CONTROL` têm conteúdo livre até o ponto. | [A] `T_TEXTO` (`fim_paragrafo_livre`), pelo mesmo motivo de 3.2. |
| 4.3 | `SPECIAL-NAMES. DECIMAL-POINT IS COMMA.` liga a vírgula decimal. | [A] o adaptador marca `virgula_decimal` ao varrer o texto livre; a partir daí `3,14` (três tokens colados) vira um único `T_NUM`. Isso muda a tokenização, então tem de acontecer antes do Bison. |
| 4.4 | `FILE-CONTROL.` seguido de zero ou mais `SELECT`. | [B] |
| 4.5 | `SELECT [OPTIONAL] nome ASSIGN [TO] [DISK] destino` com destino literal ou nome. | [B] + [A] `DISK` só é palavra-chave (`T_DISK`) depois de `ASSIGN [TO]` e antes de um literal; em qualquer outro lugar é identificador. |
| 4.6 | Cláusulas do `SELECT`, em qualquer ordem: `[ORGANIZATION [IS]] LINE SEQUENTIAL\|SEQUENTIAL\|INDEXED\|RELATIVE`, `ACCESS [MODE] [IS] SEQUENTIAL\|RANDOM\|DYNAMIC`, `[ALTERNATE] RECORD KEY [IS] ref [WITH DUPLICATES]`, `[FILE] STATUS [IS] ref`, `LOCK [MODE] [IS] nome`. | [B] `clausula_select` |
| 4.7 | Organização ou modo de acesso inválido. | [B] detecta; [M] `esperado organizacao do arquivo` / `esperado modo de acesso` |
| 4.8 | O `SELECT` termina com ponto. | [B] |

## 5. DATA DIVISION

### 5.1 Seções

| # | Regra | Como |
| --- | --- | --- |
| 5.1.1 | Seções `FILE`, `WORKING-STORAGE`, `LOCAL-STORAGE`, `LINKAGE`, `SCREEN`, `REPORT`, cada uma `nome SECTION.`. | [B] + [A] `FILE`, `WORKING-STORAGE`... seguidos de `SECTION` viram `K_*_SEC`. Sem isso, `FILE` (seção) e `FILE STATUS` (cláusula do `SELECT`) ficariam ambíguos. |
| 5.1.2 | Só a `FILE SECTION` aceita `FD`/`SD`. | [B] `itens_arquivo` contém `descritor_arquivo`; `declaracoes` não. |
| 5.1.3 | `FD nome [cláusulas].` As cláusulas (`BLOCK CONTAINS`, `RECORD CONTAINS`, `LABEL RECORDS`, `RECORDING MODE`...) são aceitas sem análise. | [A] tudo até o ponto vira um `T_TEXTO` (`fim_descritor`). |

### 5.2 Declaração de item

Forma: `nível [nome\|FILLER] [REDEFINES ref] cláusulas... .`

| # | Regra | Como | Mensagem |
| --- | --- | --- | --- |
| 5.2.1 | O nível deve ser 01–49, 66, 77 ou 88. | [V] `iniciar_declaracao`: a gramática vê só "inteiro"; o intervalo é um valor. | `esperado nivel 01 a 49, 66, 77 ou 88` |
| 5.2.2 | O nome é opcional (equivale a `FILLER`) quando a primeira cláusula vem logo depois: `05 PIC X(10) VALUE SPACES.` | [B] `corpo_declaracao` | — |
| 5.2.3 | Cláusulas em qualquer ordem: `PIC`/`PICTURE [IS]`, `VALUE`/`VALUES [IS\|ARE]`, `OCCURS`, `[USAGE [IS]] formato`, `[SIGN [IS]] LEADING\|TRAILING [SEPARATE [CHARACTER]]`, `JUSTIFIED\|JUST [RIGHT]`, `BLANK [WHEN] ZERO`, `SYNC [LEFT\|RIGHT]`, `EXTERNAL`, `GLOBAL`. | [B] `clausula` + [A] `LEFT`/`RIGHT` só são palavras-chave depois de `SYNC`/`JUSTIFIED`. | — |
| 5.2.4 | Formatos de `USAGE`: `COMP`, `COMP-1` a `COMP-5`, `COMPUTATIONAL[-n]`, `BINARY`, `PACKED-DECIMAL`, `DISPLAY`, `INDEX`, `POINTER`. `USAGE` pode ser omitido. | [B] `uso_palavra` | `esperado formato de armazenamento` [M] |
| 5.2.5 | No máximo uma `PIC`, um `VALUE` e um `USAGE` implícito por item. | [V] a ação da segunda ocorrência chama `fim_das_clausulas`. Dá para escrever isso em gramática, mas só enumerando todas as ordens possíveis das cláusulas. | `esperado .` |
| 5.2.6 | A figura `PIC` usa só os símbolos `9 A X S V P Z B 0 / , . + - * $ CR DB E N`, e cada `(n)` vem depois de um símbolo, com `n` inteiro positivo. | [V] `validar_figura`: a figura é um único token (`T_FIG`, produzido pelo estado `FIGURA_PIC` do lexer); seu conteúdo é texto. | `esperado figura PIC (por exemplo, 9(5), A ou X)` / `esperado repeticao positiva na figura PIC` |
| 5.2.7 | Item elementar precisa de `PIC`. Dispensam `PIC`: itens de grupo (o próximo nível é maior), nível 88 e os formatos `INDEX`, `POINTER`, `COMP-1`, `COMP-2`. Nível 77 sem `PIC` é sempre erro. | [V] `falta_na_declaracao`: depende do nível do **próximo** item e do `USAGE`, que a gramática não relaciona. | `esperado clausula PIC ou subcampo` |
| 5.2.8 | Nível 88 precisa de `VALUE`. | [V] `falta_na_declaracao` | `esperado clausula VALUE` |
| 5.2.9 | Vários valores e faixas (`VALUE 1 2 3`, `VALUE "A" THRU "Z"`, com ou sem vírgula) só no nível 88. | [B] para a lista; [V] para restringir ao nível 88. | `esperado .` |
| 5.2.10 | `OCCURS n [TO m] [TIMES] [DEPENDING [ON] ref] [ASCENDING\|DESCENDING [KEY] [IS] refs]... [INDEXED BY nomes]`. | [B] | — |
| 5.2.11 | A quantidade do `OCCURS` é inteira. | [V] o token numérico pode ser decimal (`2.5`). | `esperado quantidade inteira para OCCURS` |
| 5.2.12 | Os nomes de `INDEXED BY` viram itens 77 implícitos. | ação (`novo_indice`) | — |
| 5.2.13 | Nível 66: `66 nome RENAMES ref [THRU ref].` | [A] `66` depois de um ponto vira `T_NIVEL66`, para a regra própria não conflitar com a declaração comum. `PIC`/`VALUE` no lugar do nome dão erro na ação [V]. | `esperado RENAMES` |
| 5.2.14 | Toda declaração termina com ponto. | [B] | `esperado .` |
| 5.2.15 | Dentro de uma declaração, o erro informado é o que falta para fechá-la (VALUE, PIC, ponto), na ordem de 5.2.8 → 5.2.7 → ponto. | [M] enquanto `decl.ativa` está ligado, `mensagem_de_erro` delega a `falta_na_declaracao`. | — |
| 5.2.16 | `RETURN-CODE` usado e não declarado vira um item `S9(9) VALUE 0`. | ação (`registro_especial_retorno`) | — |

## 6. PROCEDURE DIVISION: estrutura

| # | Regra | Como | Mensagem |
| --- | --- | --- | --- |
| 6.1 | `PROCEDURE DIVISION [USING [BY REFERENCE\|BY VALUE] refs] .` | [B] | — |
| 6.2 | O corpo é uma sequência de cabeçalhos de seção (`nome SECTION.`), parágrafos (`nome.`) e sentenças. | [B] `corpo_procedimento` | — |
| 6.3 | Nome de parágrafo ou seção é identificador **ou número** (`100-INICIO`, `0100`). | [B] `rotulo` | — |
| 6.4 | Um rótulo só é reconhecido como rótulo quando seguido de `.` ou `SECTION`; a coluna (≤ 11) distingue Área A e Área B. | [A] `rotulo()` entrega `T_ID_A`/`T_ID_B`/`T_INT_A`/`T_INT_B`. **Por quê:** em `DISPLAY A B.` o `B.` termina a lista; em `DISPLAY A` + nova linha `B.` na Área A, o `B` é parágrafo. São dois tokens à frente e uma coluna: o Bison não vê nenhum dos dois. Nas listas de operandos, um item seguinte sem separador usa `operando_x`/`referencia_x`, que não aceitam rótulo da Área A. | — |
| 6.5 | Sentença = uma ou mais instruções terminadas por ponto. Ponto isolado é sentença vazia. | [B] | `esperado .` |
| 6.6 | Sentenças antes do primeiro parágrafo formam um parágrafo sem nome. | ação | — |
| 6.7 | Uma palavra que não inicia instrução, onde se espera instrução. | [B] detecta; [M] | `esperado instrucao` |
| 6.8 | Instruções aninhadas (corpo de `IF`, `PERFORM`, `AT END`...) terminam no ponto, no terminador explícito (`END-IF`...) ou no terminador da instrução que as contém. | [B] blocos + conflitos shift/reduce resolvidos por "o mais interno leva" (`%expect 395`). | — |

## 7. Instruções

Em todas: palavras opcionais (`IS`, `TO`, `THEN`, `ON`, `WITH`...) são
produções `*_opt` [B], terminadores `END-xxx` são opcionais [B], e uma
palavra obrigatória ausente gera `esperado <palavra>` [M].

| Instrução | Forma aceita | Como / observação |
| --- | --- | --- |
| `DISPLAY` | `DISPLAY operandos [AT pos \| LINE n COLUMN m] [UPON nome] [[WITH] NO ADVANCING]` | [B]. Exige pelo menos um operando (`esperado identificador ou literal`). `NUMBER` só é palavra-chave depois de `LINE`/`COLUMN` [A]. |
| `ACCEPT` | `ACCEPT ref [posição] [FROM nome [YYYYMMDD\|YYYYDDD]]`; `DATE`, `DAY`, `TIME` e `DAY-OF-WEEK` têm significado especial, outros nomes são aceitos sem efeito | [B] + [A] `YYYYMMDD`/`YYYYDDD` são palavras-chave só depois de `ACCEPT ... FROM x`. |
| `MOVE` | `MOVE [CORRESPONDING] operando TO refs` | [B]. Falta de `TO`: `esperado TO`. |
| `IF` | `IF condição [THEN] bloco [ELSE bloco] [END-IF]` | [B]. O *dangling else* é resolvido pelo shift do Bison. |
| `PERFORM` | `PERFORM destino [THRU destino] [WITH TEST BEFORE\|AFTER] [UNTIL cond \| VARYING ... \| n TIMES]` ou em linha: `PERFORM [teste] [variação] bloco END-PERFORM` | [B]. O `PERFORM` em linha exige `END-PERFORM` (`esperado END-PERFORM`). [A] `x TIMES`: o identificador ou número antes de `TIMES` vira `T_TIMES_ID`/`T_TIMES_NUM`, senão `PERFORM A TIMES` e `PERFORM A` (parágrafo) só se distinguiriam no segundo token. |
| `PERFORM VARYING` | `VARYING ref FROM op BY op UNTIL cond [AFTER ref FROM op BY op UNTIL cond]...` | [B] |
| `GO TO` | `GO [TO] destino`; destino é nome ou número de parágrafo, qualificável com `OF`/`IN`. | [B]. Literal no destino: `esperado nome de paragrafo ou secao` [M]. |
| `ADD` | `ADD [CORR] ops TO refs [ROUNDED]...` / `ADD ops [TO op] GIVING refs` | [B]. No COBOL-85 o `TO` é opcional com `GIVING`. |
| `SUBTRACT` / `MULTIPLY` | `... ops FROM\|BY refs [GIVING refs]` | [B] |
| `DIVIDE` | `DIVIDE op INTO\|BY ... [GIVING refs] [REMAINDER ref]` | [B] |
| `ON SIZE ERROR` | `[ON] SIZE ERROR bloco`, `NOT [ON] SIZE ERROR bloco` nas quatro instruções aritméticas e no `COMPUTE`. | [B] + [A] `ON` seguido de `SIZE` vira `K_ON_SIZE`; `NOT` seguido de `ON`/`SIZE` vira `K_NOT_ON`/`K_NOT_SIZE`. |
| `COMPUTE` | `COMPUTE refs [ROUNDED] =\|EQUAL expressão [SIZE ERROR...] [END-COMPUTE]` | [B]. Falta do `=`: `esperado EQUAL` [M]. |
| `OPEN` | `OPEN {INPUT\|OUTPUT\|I-O\|EXTEND refs}...` | [B]. Modo ausente: `esperado modo de abertura` [M]. |
| `CLOSE` | `CLOSE refs [WITH LOCK]` | [B] |
| `READ` | `READ arquivo [NEXT\|RECORD] [INTO ref] [KEY IS ref] [AT END / NOT AT END / INVALID KEY / NOT INVALID KEY blocos] [END-READ]` | [B] + [A] `NOT AT`/`NOT END`/`NOT INVALID` viram `K_NOT_AT`. |
| `WRITE` / `REWRITE` | `WRITE registro [FROM op] [BEFORE\|AFTER [ADVANCING] n [LINES] \| PAGE] [INVALID KEY...] [END-WRITE]` | [B] |
| `START` | `START arquivo [KEY [IS] comparador ref] [INVALID KEY...] [END-START]` | [B]. Sem comparador: `esperado comparador` [M]. |
| `SET` | `SET refs TO op` / `SET refs UP BY\|DOWN BY op` | [B] |
| `INITIALIZE` | `INITIALIZE refs [REPLACING categoria [DATA] BY op ...]` | [B] + [A] a **primeira** categoria depois de `REPLACING` aceita qualquer palavra (`T_CATEGORIA`), inclusive `DISPLAY`; as seguintes são `ALPHANUMERIC`, `NUMERIC`, `ALPHABETIC`, `ALPHANUMERIC-EDITED`, `NUMERIC-EDITED`, `NATIONAL` (`T_INIT_CAT`). |
| `EVALUATE` | `EVALUATE sujeito [ALSO sujeito]... WHEN objetos bloco ... [WHEN OTHER bloco] [END-EVALUATE]` | Ver seção 8. |
| `STRING` | `STRING {ops [DELIMITED [BY] SIZE\|op]}... INTO ref [[WITH] POINTER ref] [[NOT] ON OVERFLOW...] [END-STRING]` | [B] + [A] para `NOT OVERFLOW`. |
| `UNSTRING` | `UNSTRING ref [DELIMITED [BY] [ALL] op [OR [ALL] op]...] INTO {ref [DELIMITER [IN] ref] [COUNT [IN] ref]}... [POINTER] [TALLYING [IN] ref] [OVERFLOW...] [END-UNSTRING]` | [B] + [A] `ALL` seguido de identificador vira `K_ALL_ID`, para não conflitar com `ALL "literal"`. |
| `INSPECT` | `INSPECT op TALLYING contadores [REPLACING ...] \| REPLACING ... \| CONVERTING op TO op [BEFORE\|AFTER [INITIAL] op]` | [B] + [A] um novo contador do `TALLYING` só começa num identificador seguido de `FOR` (`T_CONTADOR`): sem isso, `ALL "A" X FOR ...` seria lido como dois operandos. |
| `CALL` | `CALL op [USING [BY REFERENCE\|CONTENT\|VALUE] ops] [RETURNING\|GIVING ref] [[NOT] ON EXCEPTION\|OVERFLOW...] [END-CALL]` | [B] |
| `ALTER` | `ALTER p1 TO [PROCEED TO] p2 [p3 TO ...]` | [B] + [A] um novo par só começa num nome seguido de `TO` (`T_ALTER_ORIGEM`). |
| `SEARCH` | `SEARCH [ALL] tabela [VARYING ref] [AT END bloco] [WHEN cond bloco]... [END-SEARCH]` | [B] |
| `EXIT` | `EXIT [PERFORM\|SECTION\|PARAGRAPH\|PROGRAM]` | [B] + [A] `PARAGRAPH` só é palavra-chave depois de `EXIT`. |
| `NEXT SENTENCE`, `STOP RUN`, `GOBACK`, `CONTINUE` | — | [B] + [A] `NEXT` seguido de `SENTENCE` vira `K_NEXT_SENTENCE`, para não conflitar com `READ ... NEXT`. Falta de `RUN`: `esperado RUN`. |

## 8. EVALUATE

| # | Regra | Como | Mensagem |
| --- | --- | --- | --- |
| 8.1 | Sujeitos: expressão, condição, `TRUE` ou `FALSE`, separados por `ALSO`. | [B] + [A] `TRUE`/`FALSE` logo depois de `EVALUATE`, `WHEN` ou `ALSO` viram `K_OBJ_TRUE`/`K_OBJ_FALSE`; em outro lugar são constantes figurativas. | — |
| 8.2 | Pelo menos um `WHEN`. Um `WHEN` sem instruções só é aceito antes de outro `WHEN` (vários `WHEN` compartilhando um bloco). | [B] `quandos` | `esperado WHEN` |
| 8.3 | Objetos: `ANY`, `TRUE`, `FALSE`, valor, `valor THRU valor`, condição; `WHEN OTHER`. | [B] + [A] `ANY` só é palavra-chave depois de `WHEN`/`ALSO` de um `EVALUATE`. | — |
| 8.4 | `THRU` só vale para valores, não para condições. | [V] a ação confere o tipo do objeto já montado. | `esperado instrucao` |
| 8.5 | Condição parcial (`WHEN > 5`, `WHEN IS NOT NUMERIC`), completada com o sujeito, só se o sujeito correspondente for um valor (extensão do GnuCOBOL, usada pelos fontes oficiais, como CAD0002A). | [V] `conferir_parcial`: depende do sujeito, lido muitos tokens antes. | `esperado identificador` |

## 9. Condições

| # | Regra | Como |
| --- | --- | --- |
| 9.1 | Precedência `NOT` > `AND` > `OR`. | [B] camadas `cond_ou` → `cond_e` → `cond_nao` → `cond_prim`. |
| 9.2 | Relações `=`, `>`, `<`, `>=`, `<=`, `<>` e as formas por extenso `[IS] [NOT] EQUAL [TO]`, `GREATER [THAN] [OR EQUAL [TO]]`, `LESS [THAN] [OR EQUAL [TO]]`. | [B] `cmp` + [A] `OR` seguido de `EQUAL` vira `K_OR_EQUAL` (senão `GREATER OR EQUAL` seria lido como uma disjunção). |
| 9.3 | Testes de classe e sinal: `[IS] [NOT] NUMERIC\|ALPHABETIC\|ALPHABETIC-UPPER\|ALPHABETIC-LOWER\|POSITIVE\|NEGATIVE`, e `IS ZERO` / `NOT ZERO` (`ZERO` sozinho seria o literal). | [B] + [A] `ALPHABETIC-UPPER`/`-LOWER` viram `T_CLASSE_ID` só onde cabe um teste de classe. |
| 9.4 | Condição de nível 88 (nome sozinho). | [B] `cauda_opt` vazio. |
| 9.5 | Relação abreviada: `A > 1 AND < 5`, `A = 1 OR 2`. O sujeito e o operador omitidos são herdados da relação anterior. | [B] para a forma; [V] `abreviada_sem_sujeito` recusa um operador sem relação anterior (`esperado identificador`). |
| 9.6 | Parênteses: `(A = 1) AND B` (agrupa condição) × `(A + B) > C` (agrupa expressão). | [A] o adaptador acha o `)` correspondente e olha o token seguinte: se for comparador, `IS` ou operador aritmético, entrega `AP_EXPR`; senão, `AP_COND`. **Por quê:** a decisão depende de um token arbitrariamente distante; num LALR(1) as duas leituras gerariam conflito reduce/reduce. |
| 9.7 | Comparação incompleta (`IF A IS 5`). | [B] detecta; [M] `esperado comparacao ou teste de classe`. |

## 10. Expressões, operandos e referências

| # | Regra | Como |
| --- | --- | --- |
| 10.1 | Precedência: `**` (associativo à direita) > `*` `/` > `+` `-`; sinal unário vale só para o operando seguinte. | [B] `%left`/`%right` e a regra `unario`. |
| 10.2 | Literais: numérico, alfanumérico, constantes figurativas (`ZERO`, `SPACES`, `HIGH-VALUES`, `QUOTE`, `NULL`...), `ALL literal`. | [B] |
| 10.3 | Número com vírgula decimal (`3,14`) quando `DECIMAL-POINT IS COMMA`. | [A] ver 4.3. |
| 10.4 | Referência: `nome [OF\|IN nome]... [(subscritos)] [(início:tamanho)]`. | [B] `sufixo` |
| 10.5 | `LENGTH OF ref`. | [A] `LENGTH` seguido de `OF` vira `T_LENGTH_OF`. |
| 10.6 | `FUNCTION nome [(args)] [(início:tamanho)]`; os argumentos podem ser `LEADING`/`TRAILING`. | [B] + [A] a palavra depois de `FUNCTION` vira `T_NOME_FUNCAO` mesmo que seja reservada (`FUNCTION LENGTH`, `FUNCTION RANDOM`). |
| 10.7 | Numa função, só o primeiro grupo de parênteses pode ser de argumentos; os seguintes precisam ser referência parcial com `:`. | [V] `primeiro_grupo` (`esperado :`). |
| 10.8 | Nome de função ausente. | [M] `esperado nome de funcao`. |
| 10.9 | Listas separadas por espaço, `,` ou `;`. | [B] `operandos`, `referencias`. |

## 11. Mensagens de erro [M]

Formato: `arquivo:linha:coluna: erro sintatico: esperado X, encontrado 'Y'`
(ou `encontrado fim do arquivo`). A análise para no primeiro erro e o
compilador sai com código 1, sem gerar C nem executável.

Quando o Bison encontra um token que não cabe, ele chama
`yyreport_syntax_error` com a lista dos tokens que **seriam** aceitos
naquele ponto (com `parse.lac full`, essa lista é exata). O texto X é
escolhido por `mensagem_de_erro`, nesta ordem:

1. Dentro de uma declaração de dados: o que falta para fechá-la (5.2.15).
2. Subcondição entre parênteses sem `)`: o compilador original relia o
   trecho como expressão e acusava o erro mais adiante; isso é reproduzido
   por `pular_expressao`/`pular_operando`/`pular_referencia`, porque o
   Bison não volta atrás.
3. Só fim de arquivo é aceito: `fim do arquivo`.
4. Categorias reconhecidas pelo conjunto de tokens esperados: `figura PIC`,
   `.`, `instrucao`, `END-PERFORM`, `IDENTIFICATION`, `PROCEDURE`, `nivel 01
   a 49...`, `quantidade inteira para OCCURS`, `modo de abertura`,
   `organizacao do arquivo`, `modo de acesso`, `formato de armazenamento`,
   `comparacao ou teste de classe`, `comparador`, `nome de funcao`.
5. A primeira palavra obrigatória esperada, na ordem da tabela
   `obrigatorias` (`WHEN`, `BY`, `TO`, `FROM`, `INTO`, `KEY`, `UNTIL`...),
   com exceções que dependem do token anterior (por exemplo, `TO` depois de
   `ASSIGN` ou `GO` é opcional e não é sugerido).
6. `)`, depois `identificador ou literal` (onde ambos cabem e o verbo
   anterior aceita literal), `nome de paragrafo ou secao`, `identificador`,
   `literal`, `:`.
7. Caso nenhum se aplique: `instrucao`.

**Por que adaptado:** a mensagem padrão do Bison seria
`syntax error, unexpected T_ID, expecting K_TO or ','`, que expõe nomes
internos e não segue o padrão "esperado X" exigido. A tabela
reproduz, caso a caso, as mensagens do compilador anterior; a equivalência
foi verificada com os fontes do repositório e com milhares de fontes
alterados automaticamente (palavras apagadas, trocadas, duplicadas ou
inseridas), comparando a saída com a do parser anterior.

Exemplos (saída real do `build/cobol`):

| Fonte | Mensagem |
| --- | --- |
| `PROGRAM-ID. T.` sem cabeçalho | `esperado IDENTIFICATION, encontrado 'PROGRAM-ID'` |
| programa sem `PROCEDURE DIVISION` | `esperado PROCEDURE, encontrado fim do arquivo` |
| `50 A PIC 9.` | `esperado nivel 01 a 49, 66, 77 ou 88, encontrado '50'` |
| `01 A PIC 9(0).` | `esperado repeticao positiva na figura PIC, encontrado '9(0)'` |
| `01 A PIC (5)9.` | `esperado figura PIC (por exemplo, 9(5), A ou X), encontrado '(5)9'` |
| `01 A.` seguido de outro `01` | `esperado clausula PIC ou subcampo, encontrado '.'` |
| `88 OK.` | `esperado clausula VALUE, encontrado '.'` |
| `01 A PIC 9 PIC X.` | `esperado ., encontrado 'PIC'` |
| `01 A PIC 9 VALUE 1 2.` | `esperado ., encontrado '2'` |
| `05 A PIC 9 OCCURS 2.5 TIMES.` | `esperado quantidade inteira para OCCURS, encontrado '2.5'` |
| `01 A USAGE IS FOO.` | `esperado formato de armazenamento, encontrado 'FOO'` |
| `66 R A.` | `esperado RENAMES, encontrado 'A'` |
| `ORGANIZATION IS FOO` | `esperado organizacao do arquivo, encontrado 'FOO'` |
| `ACCESS MODE IS FOO` | `esperado modo de acesso, encontrado 'FOO'` |
| `MOVE 1 A.` | `esperado TO, encontrado 'A'` |
| `PERFORM UNTIL 1 = 1 DISPLAY 'X'.` | `esperado END-PERFORM, encontrado '.'` |
| `FAZER ISSO.` | `esperado instrucao, encontrado 'FAZER'` |
| `GO TO 'X'.` | `esperado nome de paragrafo ou secao, encontrado ''X''` |
| `OPEN ARQ.` | `esperado modo de abertura, encontrado 'ARQ'` |
| `IF A IS 5 ...` | `esperado comparacao ou teste de classe, encontrado '5'` |
| `DISPLAY.` | `esperado identificador ou literal, encontrado '.'` |
| `COMPUTE A + 1.` | `esperado EQUAL, encontrado '+'` |
| `START ARQ KEY IS X.` | `esperado comparador, encontrado 'X'` |
| `EVALUATE A.` | `esperado WHEN, encontrado '.'` |
| `DISPLAY FUNCTION ( ).` | `esperado nome de funcao, encontrado '('` |
| `AUTHOR. FULANO` sem ponto | `esperado ., encontrado 'PROCEDURE'` |
| instrução depois de `END PROGRAM` | `esperado fim do arquivo, encontrado 'DISPLAY'` |
| `DISPLAY 'X'` no fim do arquivo | `esperado ., encontrado fim do arquivo` |

## 12. Resumo: o que é Bison direto e o que foi adaptado

| Implementado direto no Bison [B] | Precisou de adaptação |
| --- | --- |
| Ordem e obrigatoriedade das divisões e seções | Cabeçalhos `X DIVISION` / `X SECTION` [A]: dois tokens decidem |
| Forma de todas as instruções, palavras opcionais, terminadores `END-xxx` | Palavras de duplo papel: `NOT`, `ON SIZE`, `OR EQUAL`, `NEXT SENTENCE`, `END PROGRAM`, `ALL id`, `TRUE`/`FALSE` [A] |
| Aninhamento de blocos e *dangling else* (conflitos esperados) | Rótulos de parágrafo e fim de listas pela Área A [A]: coluna e dois tokens |
| Precedência de condições (`NOT`/`AND`/`OR`) e de expressões | `(` de condição × `(` de expressão [A]: decisão depende do que vem depois do `)` |
| Cláusulas do `SELECT` e das declarações, em qualquer ordem | Texto livre (comentários, `SOURCE-COMPUTER`, cláusulas do `FD`) [A] |
| Listas de operandos, referências qualificadas, subscritos, referência parcial | Palavras-chave contextuais: `DISK`, `NUMBER`, `LEFT`/`RIGHT`, `ANY`, `PARAGRAPH`, `YYYYMMDD`, `LENGTH OF`, nome de função, categorias do `INITIALIZE`, `x TIMES`, contador do `INSPECT`, origem do `ALTER` [A] |
| Detecção de todo erro de sintaxe (posição exata, via LAC) | Vírgula decimal [A]: muda a tokenização |
| | Nível válido, figura `PIC`, `OCCURS` inteiro, `PIC`/`VALUE` obrigatórios, cláusula repetida, `VALUE` múltiplo fora do 88, `THRU` em condição, condição parcial, relação abreviada sem sujeito, argumentos de função [V]: dependem do valor do token ou de estado |
| | Área A [W]: depende da coluna, e é só aviso |
| | Texto de todas as mensagens de erro [M] |
