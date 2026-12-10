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

Os conflitos shift/reduce estão explicados em detalhe na seção 12. A
visão de arquitetura (técnica LALR(1), opções do Bison) está em
[`arquitetura.md`, seção 5](arquitetura.md#5-análise-sintática). Aqui o foco
são as regras da linguagem.

### Como achar as regras no `parser.y`

A última coluna das tabelas abaixo dá **onde a regra está definida** no
`parser.y`: o nome do não-terminal da gramática (`programa`, `i_move`...),
da função C (`validar_figura()`...) ou o trecho exato dentro de uma
função, seguido do número da linha. Quando a regra está espalhada em
vários lugares, a coluna lista os principais.

Os números valem para a versão atual do `parser.y` e mudam quando o
arquivo é editado. O nome continua valendo: para achar de novo, procure
`^nome:` (regra) ou `nome(` (função), por exemplo
`grep -n '^i_move:' parser.y`. O `build/parser.tab.c` é gerado pelo
`bison` a partir do `parser.y` e não deve ser editado.

O `parser.y` tem cinco partes, nesta ordem:

| Linhas | Parte | Conteúdo |
| --- | --- | --- |
| 1–68 | `%code requires` | tipos usados nos valores semânticos (`Faixa`, `Cauda`, `Sufixo`...) |
| 69–972 | `%code` | a struct `Parser` e as funções auxiliares em C: diagnósticos (`erro_em` 224, `aviso` 233, `area_a` 247), construção da AST, blocos (`abrir` 539, `entrar` 554, `sair` 560), `EVALUATE` (671), DATA DIVISION (`falta_na_declaracao` 717, `validar_figura` 735, `iniciar_declaracao` 851) |
| 973–1135 | declarações do Bison | opções (`%define`, `%expect` 974), `%union`, os `%token` (palavras reservadas a partir de 1003; tokens contextuais a partir de 1062), precedência (`%left`/`%right` 1105) e `%type` |
| 1136–2919 | **regras da gramática** (entre os `%%`) | Programa 1138, IDENTIFICATION 1152, ENVIRONMENT 1219, DATA 1323, PROCEDURE 1557, Instruções 1657, Condições 2597, Expressões 2724, Operandos e referências 2774 |
| 2920–3504 | epílogo em C | adaptador de tokens: tabela `palavras[]` 2925, `palavra_sintatica` 3007, `rotulo` 3056, `classificar_palavra` 3094, `classificar_identificador` 3142, `classificar` 3185, `yylex` 3242; mensagens de erro (`mensagem_de_erro` 3401, `yyreport_syntax_error` 3471); `analisar_sintaxe` 3482 |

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

| # | Regra | Como | Mensagem quando falha | Onde no `parser.y` (linha) |
| --- | --- | --- | --- | --- |
| 2.1 | O programa é `IDENTIFICATION DIVISION`, `[ENVIRONMENT DIVISION]`, `[DATA DIVISION]`, `PROCEDURE DIVISION`, nessa ordem. | [B] `programa: identificacao ambiente_opt dados_opt procedimento` | `esperado IDENTIFICATION` / `esperado PROCEDURE` [M] | `programa`: 1142 |
| 2.2 | `ID DIVISION` é sinônimo de `IDENTIFICATION DIVISION`. | [A] `ID` vira `K_ID_DIV` quando seguido de `DIVISION` (ou `K_ID_INICIO` no começo do arquivo), porque `ID` também é um identificador válido no resto do programa. | — | `K_ID_DIV` em `classificar_identificador()`: 3151 |
| 2.3 | Cada cabeçalho de divisão é `nome DIVISION .`. | [B] + [A] `IDENTIFICATION`, `ENVIRONMENT`, `DATA` e `PROCEDURE` seguidos de `DIVISION` viram `K_*_DIV`, para o cabeçalho ser reconhecido já na primeira palavra, sem confundir com outros usos dela (`DATA` em `INITIALIZE ... REPLACING ... DATA BY`). | `esperado DIVISION`, `esperado .` [M] | `cab_identificacao`: 1177; `K_*_DIV` em `classificar_palavra()`: 3100 |
| 2.4 | `PROGRAM-ID. nome [IS] [INITIAL\|COMMON] [PROGRAM].` é obrigatório; o nome pode ser palavra ou literal (`"PROG-1"`), e as aspas são retiradas do nome. | [B] para a forma; ação para remover as aspas. | `esperado PROGRAM-ID` [M] | `identificacao`: 1156; retirada das aspas: 1163 |
| 2.5 | `END PROGRAM nome.` é opcional, e nada pode vir depois dele. | [B] `fim_programa_opt` + [A] `END` seguido de `PROGRAM` vira `K_END_PROGRAM` (senão `END` seria o `AT END` de um `READ` sem ponto). | `esperado fim do arquivo` [M] | `fim_programa_opt`: 1647; `K_END_PROGRAM` em `classificar_palavra()`: 3115 |
| 2.6 | Arquivo que termina antes da `PROCEDURE DIVISION` ou no meio de uma sentença. | [B] | `esperado PROCEDURE` / `esperado .`, com `encontrado fim do arquivo` | `programa`: 1142; `mensagem_de_erro()`: 3401 |
| 2.7 | Cabeçalhos de divisão e de seção, parágrafos, níveis 01/77 e `FD`/`SD` devem começar na Área A (colunas 8 a 11). | [W] `area_a`: o Bison não vê a coluna; é aviso, não erro, porque fontes reais recuam esses itens. | `aviso: nivel '01' fora da Area A (colunas 8 a 11)` | `area_a()`: 247; exemplo de uso (parágrafo): 1203; nível 01/77 em `iniciar_declaracao()`: 860 |

## 3. IDENTIFICATION DIVISION

| # | Regra | Como | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| 3.1 | Parágrafos opcionais `AUTHOR`, `INSTALLATION`, `DATE-WRITTEN`, `DATE-COMPILED`, `SECURITY`, `REMARKS`, em qualquer quantidade. | [B] `paragrafos_ident` | `paragrafos_ident`: 1198; `paragrafo_ident`: 1202; `par_ident`: 1217 |
| 3.2 | O conteúdo desses parágrafos é **texto livre** (entrada de comentário), que pode conter pontos (`2018.02.26`) e palavras reservadas, até o próximo parágrafo ou cabeçalho de divisão. | [A] o `yylex` junta o trecho inteiro num único token `T_TEXTO` (`fim_comentario`). Uma gramática não consegue dizer "aceite qualquer coisa, inclusive palavras-chave, até X". | `fim_comentario()`: 3072; `T_TEXTO` no `yylex()`: 3260 |
| 3.3 | O texto livre precisa terminar com ponto. | [V] ação de `comentario_opt` (`esperado .`) | `comentario_opt`: 1206 |

## 4. ENVIRONMENT DIVISION

| # | Regra | Como | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| 4.1 | `CONFIGURATION SECTION` e `INPUT-OUTPUT SECTION` opcionais, nessa ordem. | [B] | `ambiente_opt`: 1223; `configuracao_opt`: 1233; `entrada_saida_opt`: 1258 |
| 4.2 | `SOURCE-COMPUTER`, `OBJECT-COMPUTER`, `SPECIAL-NAMES`, `REPOSITORY` e `I-O-CONTROL` têm conteúdo livre até o ponto. | [A] `T_TEXTO` (`fim_paragrafo_livre`), pelo mesmo motivo de 3.2. | `paragrafo_configuracao`: 1240; `paragrafo_livre`: 1248; `fim_paragrafo_livre()`: 3077 |
| 4.3 | `SPECIAL-NAMES. DECIMAL-POINT IS COMMA.` liga a vírgula decimal. | [A] o adaptador marca `virgula_decimal` ao varrer o texto livre; a partir daí `3,14` (três tokens colados) vira um único `T_NUM`. Isso muda a tokenização, então tem de acontecer antes do Bison. | liga a vírgula em `fim_paragrafo_livre()`: 3083; `T_NUM` em `classificar()`: 3225 |
| 4.4 | `FILE-CONTROL.` seguido de zero ou mais `SELECT`. | [B] | `controle_arquivos_opt`: 1263; `selecoes`: 1273 |
| 4.5 | `SELECT [OPTIONAL] nome ASSIGN [TO] [DISK] destino` com destino literal ou nome. | [B] + [A] `DISK` só é palavra-chave (`T_DISK`) depois de `ASSIGN [TO]` e antes de um literal; em qualquer outro lugar é identificador. | `selecao`: 1275; `destino_fisico`: 1295; `T_DISK` em `classificar_identificador()`: 3160 |
| 4.6 | Cláusulas do `SELECT`, em qualquer ordem: `[ORGANIZATION [IS]] LINE SEQUENTIAL\|SEQUENTIAL\|INDEXED\|RELATIVE`, `ACCESS [MODE] [IS] SEQUENTIAL\|RANDOM\|DYNAMIC`, `[ALTERNATE] RECORD KEY [IS] ref [WITH DUPLICATES]`, `[FILE] STATUS [IS] ref`, `LOCK [MODE] [IS] nome`. | [B] `clausula_select` | `clausulas_select`: 1297; `clausula_select`: 1299 |
| 4.7 | Organização ou modo de acesso inválido. | [B] detecta; [M] `esperado organizacao do arquivo` / `esperado modo de acesso` | `organizacao`: 1310; `modo_acesso`: 1317 |
| 4.8 | O `SELECT` termina com ponto. | [B] | `selecao`: 1275 |

## 5. DATA DIVISION

### 5.1 Seções

| # | Regra | Como | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| 5.1.1 | Seções `FILE`, `WORKING-STORAGE`, `LOCAL-STORAGE`, `LINKAGE`, `SCREEN`, `REPORT`, cada uma `nome SECTION.`. | [B] + [A] `FILE`, `WORKING-STORAGE`... seguidos de `SECTION` viram `K_*_SEC`. Sem isso, `FILE` (seção) e `FILE STATUS` (cláusula do `SELECT`) ficariam ambíguos. | `secao_dados`: 1339; `sec_dados_kw`: 1361; `K_*_SEC` em `classificar_palavra()`: 3107 |
| 5.1.2 | Só a `FILE SECTION` aceita `FD`/`SD`. | [B] `itens_arquivo` contém `descritor_arquivo`; `declaracoes` não. | `itens_arquivo`: 1363; `declaracoes`: 1365 |
| 5.1.3 | `FD nome [cláusulas].` As cláusulas (`BLOCK CONTAINS`, `RECORD CONTAINS`, `LABEL RECORDS`, `RECORDING MODE`...) são aceitas sem análise. | [A] tudo até o ponto vira um `T_TEXTO` (`fim_descritor`). | `descritor_arquivo`: 1369; `fim_descritor()`: 3089 |

### 5.2 Declaração de item

Forma: `nível [nome\|FILLER] [REDEFINES ref] cláusulas... .`

| # | Regra | Como | Mensagem | Onde no `parser.y` (linha) |
| --- | --- | --- | --- | --- |
| 5.2.1 | O nível deve ser 01–49, 66, 77 ou 88. | [V] `iniciar_declaracao`: a gramática vê só "inteiro"; o intervalo é um valor. | `esperado nivel 01 a 49, 66, 77 ou 88` | `iniciar_declaracao()`: 851; `declaracao`: 1388 |
| 5.2.2 | O nome é opcional (equivale a `FILLER`) quando a primeira cláusula vem logo depois: `05 PIC X(10) VALUE SPACES.` | [B] `corpo_declaracao` | — | `corpo_declaracao`: 1403 |
| 5.2.3 | Cláusulas em qualquer ordem: `PIC`/`PICTURE [IS]`, `VALUE`/`VALUES [IS\|ARE]`, `OCCURS`, `[USAGE [IS]] formato`, `[SIGN [IS]] LEADING\|TRAILING [SEPARATE [CHARACTER]]`, `JUSTIFIED\|JUST [RIGHT]`, `BLANK [WHEN] ZERO`, `SYNC [LEFT\|RIGHT]`, `EXTERNAL`, `GLOBAL`. | [B] `clausula` + [A] `LEFT`/`RIGHT` só são palavras-chave depois de `SYNC`/`JUSTIFIED`. | — | `clausula`: 1428; `T_LEFT`/`T_RIGHT` em `classificar_identificador()`: 3164 |
| 5.2.4 | Formatos de `USAGE`: `COMP`, `COMP-1` a `COMP-5`, `COMPUTATIONAL[-n]`, `BINARY`, `PACKED-DECIMAL`, `DISPLAY`, `INDEX`, `POINTER`. `USAGE` pode ser omitido. | [B] `uso_palavra` | `esperado formato de armazenamento` [M] | `uso_palavra`: 1533 |
| 5.2.5 | No máximo uma `PIC`, um `VALUE` e um `USAGE` implícito por item. | [V] a ação da segunda ocorrência chama `fim_das_clausulas`. Dá para escrever isso em gramática, mas só enumerando todas as ordens possíveis das cláusulas. | `esperado .` | segunda `PIC` em `clausula_pic`: 1451; segundo `VALUE` em `clausula_value`: 1464; segundo `USAGE` em `clausula`: 1436 |
| 5.2.6 | A figura `PIC` usa só os símbolos `9 A X S V P Z B 0 / , . + - * $ CR DB E N`, e cada `(n)` vem depois de um símbolo, com `n` inteiro positivo. | [V] `validar_figura`: a figura é um único token (`T_FIG`, produzido pelo estado `FIGURA_PIC` do lexer); seu conteúdo é texto. | `esperado figura PIC (por exemplo, 9(5), A ou X)` / `esperado repeticao positiva na figura PIC` | `validar_figura()`: 735; chamada em `clausula_pic`: 1456 |
| 5.2.7 | Item elementar precisa de `PIC`. Dispensam `PIC`: itens de grupo (o próximo nível é maior), nível 88 e os formatos `INDEX`, `POINTER`, `COMP-1`, `COMP-2`. Nível 77 sem `PIC` é sempre erro. | [V] `falta_na_declaracao`: depende do nível do **próximo** item e do `USAGE`, que a gramática não relaciona. | `esperado clausula PIC ou subcampo` | `falta_na_declaracao()`: 717; `fim_das_clausulas()`: 728 |
| 5.2.8 | Nível 88 precisa de `VALUE`. | [V] `falta_na_declaracao` | `esperado clausula VALUE` | `falta_na_declaracao()`: 717 |
| 5.2.9 | Vários valores e faixas (`VALUE 1 2 3`, `VALUE "A" THRU "Z"`, com ou sem vírgula) só no nível 88. | [B] para a lista; [V] para restringir ao nível 88. | `esperado .` | `valores`: 1476; restrição ao 88: 1480 |
| 5.2.10 | `OCCURS n [TO m] [TIMES] [DEPENDING [ON] ref] [ASCENDING\|DESCENDING [KEY] [IS] refs]... [INDEXED BY nomes]`. | [B] | — | `clausula_occurs`: 1495; `indexado_opt`: 1518 |
| 5.2.11 | A quantidade do `OCCURS` é inteira. | [V] o token numérico pode ser decimal (`2.5`). | `esperado quantidade inteira para OCCURS` | `quantidade`: 1499 |
| 5.2.12 | Os nomes de `INDEXED BY` viram itens 77 implícitos. | ação (`novo_indice`) | — | `novo_indice()`: 812; `indice_occurs`: 1525 |
| 5.2.13 | Nível 66: `66 nome RENAMES ref [THRU ref].` | [A] `66` depois de um ponto vira `T_NIVEL66`, para a regra própria não conflitar com a declaração comum. `PIC`/`VALUE` no lugar do nome dão erro na ação [V]. | `esperado RENAMES` | `declaracao` (alternativa `T_NIVEL66`): 1393; `T_NIVEL66` em `classificar()`: 3230 |
| 5.2.14 | Toda declaração termina com ponto. | [B] | `esperado .` | `declaracao`: 1388 |
| 5.2.15 | Dentro de uma declaração, o erro informado é o que falta para fechá-la (VALUE, PIC, ponto), na ordem de 5.2.8 → 5.2.7 → ponto. | [M] enquanto `decl.ativa` está ligado, `mensagem_de_erro` delega a `falta_na_declaracao`. | — | `decl.ativa` em `mensagem_de_erro()`: 3411 |
| 5.2.16 | `RETURN-CODE` usado e não declarado vira um item `S9(9) VALUE 0`. | ação (`registro_especial_retorno`) | — | `registro_especial_retorno()`: 825; chamada em `programa`: 1146 |

## 6. PROCEDURE DIVISION: estrutura

| # | Regra | Como | Mensagem | Onde no `parser.y` (linha) |
| --- | --- | --- | --- | --- |
| 6.1 | `PROCEDURE DIVISION [USING [BY REFERENCE\|BY VALUE] refs] .` | [B] | — | `procedimento`: 1561; `using_opt`: 1574 |
| 6.2 | O corpo é uma sequência de cabeçalhos de seção (`nome SECTION.`), parágrafos (`nome.`) e sentenças. | [B] `corpo_procedimento` | — | `corpo_procedimento`: 1589; `item_procedimento`: 1591 |
| 6.3 | Nome de parágrafo ou seção é identificador **ou número** (`100-INICIO`, `0100`). | [B] `rotulo` | — | `rotulo`: 1615 |
| 6.4 | Um rótulo só é reconhecido como rótulo quando seguido de `.` ou `SECTION`; a coluna (≤ 11) distingue Área A e Área B. | [A] `rotulo()` entrega `T_ID_A`/`T_ID_B`/`T_INT_A`/`T_INT_B`. **Por quê:** em `DISPLAY A B.` o `B.` termina a lista; em `DISPLAY A` + nova linha `B.` na Área A, o `B` é parágrafo. São dois tokens à frente e uma coluna: o Bison não vê nenhum dos dois. Nas listas de operandos, um item seguinte sem separador usa `operando_x`/`referencia_x`, que não aceitam rótulo da Área A. | — | `rotulo()`: 3056; `T_ID_A`/`T_ID_B` em `classificar_identificador()`: 3177; `referencia_x`: 2815; `operando_x`: 2786 |
| 6.5 | Sentença = uma ou mais instruções terminadas por ponto. Ponto isolado é sentença vazia. | [B] | `esperado .` | `sentenca`: 1617; ponto isolado em `item_procedimento`: 1607 |
| 6.6 | Sentenças antes do primeiro parágrafo formam um parágrafo sem nome. | ação | — | `sentenca` (parágrafo sem nome): 1620 |
| 6.7 | Uma palavra que não inicia instrução, onde se espera instrução. | [B] detecta; [M] | `esperado instrucao` | `instrucao`: 1661; `mensagem_de_erro()`: 3401 |
| 6.8 | Instruções aninhadas (corpo de `IF`, `PERFORM`, `AT END`...) terminam no ponto, no terminador explícito (`END-IF`...) ou no terminador da instrução que as contém. | [B] blocos + conflitos shift/reduce resolvidos por "o mais interno leva" (`%expect 395`; ver seção 12). | — | `bloco`: 1655; `%expect`: 974 |

## 7. Instruções

Em todas: palavras opcionais (`IS`, `TO`, `THEN`, `ON`, `WITH`...) são
produções `*_opt` [B], terminadores `END-xxx` são opcionais [B], e uma
palavra obrigatória ausente gera `esperado <palavra>` [M].

| Instrução | Forma aceita | Como / observação | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| `DISPLAY` | `DISPLAY operandos [AT pos \| LINE n COLUMN m] [UPON nome] [[WITH] NO ADVANCING]` | [B]. Exige pelo menos um operando (`esperado identificador ou literal`). `NUMBER` só é palavra-chave depois de `LINE`/`COLUMN` [A]. | `i_display`: 1670; `posicao_tela`: 1689 |
| `ACCEPT` | `ACCEPT ref [posição] [FROM nome [YYYYMMDD\|YYYYDDD]]`; `DATE`, `DAY`, `TIME` e `DAY-OF-WEEK` têm significado especial, outros nomes são aceitos sem efeito | [B] + [A] `YYYYMMDD`/`YYYYDDD` são palavras-chave só depois de `ACCEPT ... FROM x`. | `i_accept`: 1700; `aceitar_origem_opt`: 1710 |
| `MOVE` | `MOVE [CORRESPONDING] operando TO refs` | [B]. Falta de `TO`: `esperado TO`. | `i_move`: 1728 |
| `IF` | `IF condição [THEN] bloco [ELSE bloco] [END-IF]` | [B]. O *dangling else* é resolvido pelo shift do Bison. | `i_if`: 1751; `senao_opt`: 1763 |
| `PERFORM` | `PERFORM destino [THRU destino] [WITH TEST BEFORE\|AFTER] [UNTIL cond \| VARYING ... \| n TIMES]` ou em linha: `PERFORM [teste] [variação] bloco END-PERFORM` | [B]. O `PERFORM` em linha exige `END-PERFORM` (`esperado END-PERFORM`). [A] `x TIMES`: o identificador ou número antes de `TIMES` vira `T_TIMES_ID`/`T_TIMES_NUM`, senão `PERFORM A TIMES` e `PERFORM A` (parágrafo) só se distinguiriam no segundo token. | `i_perform`: 1808; `corpo_perform`: 1813 |
| `PERFORM VARYING` | `VARYING ref FROM op BY op UNTIL cond [AFTER ref FROM op BY op UNTIL cond]...` | [B] | `variacao_perform_opt`: 1835; `variacao`: 1857 |
| `GO TO` | `GO [TO] destino`; destino é nome ou número de parágrafo, qualificável com `OF`/`IN`. | [B]. Literal no destino: `esperado nome de paragrafo ou secao` [M]. | `i_go`: 1776; `destino`: 1781 |
| `ADD` | `ADD [CORR] ops TO refs [ROUNDED]...` / `ADD ops [TO op] GIVING refs` | [B]. No COBOL-85 o `TO` é opcional com `GIVING`. | `i_arit`: 1876; `add_meio`: 1899 |
| `SUBTRACT` / `MULTIPLY` | `... ops FROM\|BY refs [GIVING refs]` | [B] | `i_arit`: 1876; `arit_meio`: 1904 |
| `DIVIDE` | `DIVIDE op INTO\|BY ... [GIVING refs] [REMAINDER ref]` | [B] | `i_arit`: 1876; `div_prep`: 1910 |
| `ON SIZE ERROR` | `[ON] SIZE ERROR bloco`, `NOT [ON] SIZE ERROR bloco` nas quatro instruções aritméticas e no `COMPUTE`. | [B] + [A] `ON` seguido de `SIZE` vira `K_ON_SIZE`; `NOT` seguido de `ON`/`SIZE` vira `K_NOT_ON`/`K_NOT_SIZE`. | `tratamento_tamanho`: 1936; `frase_tamanho`: 1938 |
| `COMPUTE` | `COMPUTE refs [ROUNDED] =\|EQUAL expressão [SIZE ERROR...] [END-COMPUTE]` | [B]. Falta do `=`: `esperado EQUAL` [M]. | `i_compute`: 1956 |
| `OPEN` | `OPEN {INPUT\|OUTPUT\|I-O\|EXTEND refs}...` | [B]. Modo ausente: `esperado modo de abertura` [M]. | `i_open`: 1976; `grupo_open`: 1982 |
| `CLOSE` | `CLOSE refs [WITH LOCK]` | [B] | `i_close`: 1993 |
| `READ` | `READ arquivo [NEXT\|RECORD] [INTO ref] [KEY IS ref] [AT END / NOT AT END / INVALID KEY / NOT INVALID KEY blocos] [END-READ]` | [B] + [A] `NOT AT`/`NOT END`/`NOT INVALID` viram `K_NOT_AT`. | `i_read`: 2035; `tratamento_arquivo`: 2064 |
| `WRITE` / `REWRITE` | `WRITE registro [FROM op] [BEFORE\|AFTER [ADVANCING] n [LINES] \| PAGE] [INVALID KEY...] [END-WRITE]` | [B] | `i_write`: 2080; `corpo_write`: 2087 |
| `START` | `START arquivo [KEY [IS] comparador ref] [INVALID KEY...] [END-START]` | [B]. Sem comparador: `esperado comparador` [M]. | `i_start`: 2128 |
| `SET` | `SET refs TO op` / `SET refs UP BY\|DOWN BY op` | [B] | `i_set`: 2147 |
| `INITIALIZE` | `INITIALIZE refs [REPLACING categoria [DATA] BY op ...]` | [B] + [A] a **primeira** categoria depois de `REPLACING` aceita qualquer palavra (`T_CATEGORIA`), inclusive `DISPLAY`; as seguintes são `ALPHANUMERIC`, `NUMERIC`, `ALPHABETIC`, `ALPHANUMERIC-EDITED`, `NUMERIC-EDITED`, `NATIONAL` (`T_INIT_CAT`). | `i_initialize`: 2006; `substituicoes_opt`: 2016 |
| `EVALUATE` | `EVALUATE sujeito [ALSO sujeito]... WHEN objetos bloco ... [WHEN OTHER bloco] [END-EVALUATE]` | Ver seção 8. | `i_evaluate`: 2170 |
| `STRING` | `STRING {ops [DELIMITED [BY] SIZE\|op]}... INTO ref [[WITH] POINTER ref] [[NOT] ON OVERFLOW...] [END-STRING]` | [B] + [A] para `NOT OVERFLOW`. | `i_string`: 2265; `grupos_string`: 2275 |
| `UNSTRING` | `UNSTRING ref [DELIMITED [BY] [ALL] op [OR [ALL] op]...] INTO {ref [DELIMITER [IN] ref] [COUNT [IN] ref]}... [POINTER] [TALLYING [IN] ref] [OVERFLOW...] [END-UNSTRING]` | [B] + [A] `ALL` seguido de identificador vira `K_ALL_ID`, para não conflitar com `ALL "literal"`. | `i_unstring`: 2423; `alvos_unstring`: 2446 |
| `INSPECT` | `INSPECT op TALLYING contadores [REPLACING ...] \| REPLACING ... \| CONVERTING op TO op [BEFORE\|AFTER [INITIAL] op]` | [B] + [A] um novo contador do `TALLYING` só começa num identificador seguido de `FOR` (`T_CONTADOR`): sem isso, `ALL "A" X FOR ...` seria lido como dois operandos. | `i_inspect`: 2330; `corpo_inspect`: 2341 |
| `CALL` | `CALL op [USING [BY REFERENCE\|CONTENT\|VALUE] ops] [RETURNING\|GIVING ref] [[NOT] ON EXCEPTION\|OVERFLOW...] [END-CALL]` | [B] | `i_call`: 2476; `using_call_opt`: 2488 |
| `ALTER` | `ALTER p1 TO [PROCEED TO] p2 [p3 TO ...]` | [B] + [A] um novo par só começa num nome seguido de `TO` (`T_ALTER_ORIGEM`). | `i_alter`: 2532; `alteracoes`: 2543 |
| `SEARCH` | `SEARCH [ALL] tabela [VARYING ref] [AT END bloco] [WHEN cond bloco]... [END-SEARCH]` | [B] | `i_search`: 2551; `quandos_busca`: 2574 |
| `EXIT` | `EXIT [PERFORM\|SECTION\|PARAGRAPH\|PROGRAM]` | [B] + [A] `PARAGRAPH` só é palavra-chave depois de `EXIT`. | `i_exit`: 1785; `opcao_exit`: 1790 |
| `NEXT SENTENCE`, `STOP RUN`, `GOBACK`, `CONTINUE` | — | [B] + [A] `NEXT` seguido de `SENTENCE` vira `K_NEXT_SENTENCE`, para não conflitar com `READ ... NEXT`. Falta de `RUN`: `esperado RUN`. | `i_next`: 1798; `i_stop`: 1774; `i_goback`: 1802; `i_continue`: 1804 |

## 8. EVALUATE

| # | Regra | Como | Mensagem | Onde no `parser.y` (linha) |
| --- | --- | --- | --- | --- |
| 8.1 | Sujeitos: expressão, condição, `TRUE` ou `FALSE`, separados por `ALSO`. | [B] + [A] `TRUE`/`FALSE` logo depois de `EVALUATE`, `WHEN` ou `ALSO` viram `K_OBJ_TRUE`/`K_OBJ_FALSE`; em outro lugar são constantes figurativas. | — | `sujeitos`: 2184; `sujeito`: 2186; `K_OBJ_TRUE` em `classificar_palavra()`: 3124 |
| 8.2 | Pelo menos um `WHEN`. Um `WHEN` sem instruções só é aceito antes de outro `WHEN` (vários `WHEN` compartilhando um bloco). | [B] `quandos` | `esperado WHEN` | `quandos`: 2202; `quando_sem`: 2208; `quando_com`: 2210 |
| 8.3 | Objetos: `ANY`, `TRUE`, `FALSE`, valor, `valor THRU valor`, condição; `WHEN OTHER`. | [B] + [A] `ANY` só é palavra-chave depois de `WHEN`/`ALSO` de um `EVALUATE`. | — | `obj_quando`: 2241; `T_ANY` em `classificar_identificador()`: 3156 |
| 8.4 | `THRU` só vale para valores, não para condições. | [V] a ação confere o tipo do objeto já montado. | `esperado instrucao` | `THRU` em `obj_quando`: 2252 |
| 8.5 | Condição parcial (`WHEN > 5`, `WHEN IS NOT NUMERIC`), completada com o sujeito, só se o sujeito correspondente for um valor (extensão do GnuCOBOL, usada pelos fontes oficiais, como CAD0002A). | [V] `conferir_parcial`: depende do sujeito, lido muitos tokens antes. | `esperado identificador` | `conferir_parcial()`: 671; `cauda_parcial`: 2689 |

## 9. Condições

| # | Regra | Como | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| 9.1 | Precedência `NOT` > `AND` > `OR`. | [B] camadas `cond_ou` → `cond_e` → `cond_nao` → `cond_prim`. | `condicao`: 2602; `cond_ou`: 2604; `cond_e`: 2609; `cond_nao`: 2614; `cond_prim`: 2619 |
| 9.2 | Relações `=`, `>`, `<`, `>=`, `<=`, `<>` e as formas por extenso `[IS] [NOT] EQUAL [TO]`, `GREATER [THAN] [OR EQUAL [TO]]`, `LESS [THAN] [OR EQUAL [TO]]`. | [B] `cmp` + [A] `OR` seguido de `EQUAL` vira `K_OR_EQUAL` (senão `GREATER OR EQUAL` seria lido como uma disjunção). | `cmp`: 2704; `cmp_relacional`: 2713; `K_OR_EQUAL` em `classificar_palavra()`: 3121 |
| 9.3 | Testes de classe e sinal: `[IS] [NOT] NUMERIC\|ALPHABETIC\|ALPHABETIC-UPPER\|ALPHABETIC-LOWER\|POSITIVE\|NEGATIVE`, e `IS ZERO` / `NOT ZERO` (`ZERO` sozinho seria o literal). | [B] + [A] `ALPHABETIC-UPPER`/`-LOWER` viram `T_CLASSE_ID` só onde cabe um teste de classe. | `cauda_rel`: 2678; `classe0`: 2700; `classe_z`: 2701; `T_CLASSE_ID` em `classificar_identificador()`: 3175 |
| 9.4 | Condição de nível 88 (nome sozinho). | [B] `cauda_opt` vazio. | `cauda_opt`: 2673 |
| 9.5 | Relação abreviada: `A > 1 AND < 5`, `A = 1 OR 2`. O sujeito e o operador omitidos são herdados da relação anterior. | [B] para a forma; [V] `abreviada_sem_sujeito` recusa um operador sem relação anterior (`esperado identificador`). | `abreviada_sem_sujeito`: 2634; relação abreviada em `cond_prim`: 2622 |
| 9.6 | Parênteses: `(A = 1) AND B` (agrupa condição) × `(A + B) > C` (agrupa expressão). | [A] o adaptador acha o `)` correspondente e olha o token seguinte: se for comparador, `IS` ou operador aritmético, entrega `AP_EXPR`; senão, `AP_COND`. **Por quê:** a decisão depende de um token arbitrariamente distante; num LALR(1) as duas leituras gerariam conflito reduce/reduce. | `AP_COND`/`AP_EXPR` em `classificar()`: 3208; `AP_COND` em `cond_prim`: 2626 |
| 9.7 | Comparação incompleta (`IF A IS 5`). | [B] detecta; [M] `esperado comparacao ou teste de classe`. | `cauda_rel`: 2678; `mensagem_de_erro()`: 3401 |

## 10. Expressões, operandos e referências

| # | Regra | Como | Onde no `parser.y` (linha) |
| --- | --- | --- | --- |
| 10.1 | Precedência: `**` (associativo à direita) > `*` `/` > `+` `-`; sinal unário vale só para o operando seguinte. | [B] `%left`/`%right` e a regra `unario`. | `%left`/`%right`: 1105; `expressao`: 2730; `unario`: 2739 |
| 10.2 | Literais: numérico, alfanumérico, constantes figurativas (`ZERO`, `SPACES`, `HIGH-VALUES`, `QUOTE`, `NULL`...), `ALL literal`. | [B] | `literal`: 2793; `constante`: 2804; `fig`: 2808 |
| 10.3 | Número com vírgula decimal (`3,14`) quando `DECIMAL-POINT IS COMMA`. | [A] ver 4.3. | `T_NUM` em `classificar()`: 3225 |
| 10.4 | Referência: `nome [OF\|IN nome]... [(subscritos)] [(início:tamanho)]`. | [B] `sufixo` | `referencia`: 2813; `sufixo`: 2833 |
| 10.5 | `LENGTH OF ref`. | [A] `LENGTH` seguido de `OF` vira `T_LENGTH_OF`. | `T_LENGTH_OF` em `classificar_identificador()`: 3149 |
| 10.6 | `FUNCTION nome [(args)] [(início:tamanho)]`; os argumentos podem ser `LEADING`/`TRAILING`. | [B] + [A] a palavra depois de `FUNCTION` vira `T_NOME_FUNCAO` mesmo que seja reservada (`FUNCTION LENGTH`, `FUNCTION RANDOM`). | `func_cadeia`: 2851; `farg`: 2877; `T_NOME_FUNCAO` em `classificar_identificador()`: 3145 |
| 10.7 | Numa função, só o primeiro grupo de parênteses pode ser de argumentos; os seguintes precisam ser referência parcial com `:`. | [V] `primeiro_grupo` (`esperado :`). | `primeiro_grupo` em `func_cadeia`: 2867 |
| 10.8 | Nome de função ausente. | [M] `esperado nome de funcao`. | `mensagem_de_erro()`: 3401 |
| 10.9 | Listas separadas por espaço, `,` ou `;`. | [B] `operandos`, `referencias`. | `operandos`: 2889; `referencias`: 2899; `separador`: 2895 |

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

Onde está cada parte, no `parser.y`:

| Parte | Linha |
| --- | --- |
| `erro_em()`: imprime `arquivo:L:C: erro sintatico: esperado X, encontrado 'Y'` e faz `longjmp` | 224 |
| `yyreport_syntax_error()`: chamada pelo Bison no erro; recebe os tokens esperados | 3471 |
| `mensagem_de_erro()`: escolhe o texto X (a ordem de 1 a 7 acima) | 3401 |
| passo 1, dentro de declaração: `falta_na_declaracao()` | 3411 (chamada); 717 (função) |
| passo 2: `pular_referencia()`, `pular_operando()`, `pular_expressao()` | 3298, 3333, 3397 |
| passo 5: tabela `obrigatorias[]` | 3279 |
| `aviso()` e `area_a()` (avisos W, não interrompem) | 233, 247 |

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

## 12. Conflitos shift/reduce

O `parser.y` declara `%expect 395` (linha 974): a gramática tem 395
conflitos shift/reduce conhecidos, todos resolvidos do jeito certo pelo
Bison. Esta seção explica o que isso significa.

### 12.1 Como o parser do Bison trabalha

O parser gerado é uma máquina com uma **pilha**. Ele lê os tokens da
esquerda para a direita e, a cada passo, escolhe entre duas ações:

- **shift (empilhar):** põe o próximo token na pilha e avança na entrada;
- **reduce (reduzir):** percebe que o topo da pilha forma o lado direito
  completo de uma regra e troca esses símbolos pelo lado esquerdo. É nesse
  momento que a ação `{ ... }` da regra roda.

Exemplo com `expressao: expressao '+' expressao`, lendo `A + B`:

```
pilha                    entrada   ação
                         A + B     shift A
A                        + B       reduce: A vira expressao
expressao                + B       shift +
expressao +              B         shift B
expressao + B                      reduce: B vira expressao
expressao + expressao              reduce: tudo vira expressao
expressao                          fim
```

Para escolher, o parser olha **o estado atual e um único token adiante**
(o "1" de LALR(1)). A tabela gerada pelo Bison diz a ação para cada par
estado + próximo token.

### 12.2 O que é um conflito

Um **conflito shift/reduce** acontece quando, num mesmo estado e com o
mesmo próximo token, a gramática permite as duas ações. Existem então
duas árvores válidas para a mesma entrada, e um token adiante não basta
para escolher.

### 12.3 O exemplo clássico: *dangling else*

Em COBOL, o `END-IF` é opcional. A regra do `IF` (`i_if`, linha 1751),
sem as ações, é:

```yacc
i_if: K_IF condicao then_opt bloco senao_opt end_if_opt ;
senao_opt: %empty | K_ELSE bloco ;          /* linha 1763 */
end_if_opt: %empty | K_END_IF ;             /* linha 1770 */
```

Este fonte:

```cobol
IF A = 1
   IF B = 2
      DISPLAY "X"
ELSE
   DISPLAY "Y".
```

Quando o parser termina o `DISPLAY "X"` e o próximo token é `ELSE`:

```
pilha:  IF A=1   IF B=2   DISPLAY "X"        ← topo: o IF interno, ainda aberto
token:  ELSE
```

- **reduce:** fecha o `IF` interno agora, sem `ELSE` (`senao_opt` vazio).
  O `ELSE` sobra para o `IF` **externo**:
  ```
  IF A = 1
     IF B = 2 DISPLAY "X"        ← IF interno termina aqui
  ELSE DISPLAY "Y"               ← ELSE do IF externo
  ```
- **shift:** empilha o `ELSE` e continua o `IF` **interno**:
  ```
  IF A = 1
     IF B = 2 DISPLAY "X"
              ELSE DISPLAY "Y"   ← ELSE do IF interno
  ```

As duas árvores valem pela gramática, e o próximo token é o mesmo: é o
conflito. O mesmo acontece com um `END-IF` depois de dois `IF` aninhados:
ele pode fechar o interno (shift) ou sobrar para o externo (reduce).

### 12.4 Por que o Bison escolhe shift, e por que está certo

Num conflito shift/reduce **sem regra de precedência**, o Bison escolhe
**shift** por padrão. Shift quer dizer **continuar a construção atual**;
reduce quer dizer **fechá-la antes de consumir o token**. Como a
construção aberta no topo da pilha é sempre a mais interna, o efeito do
shift é que **o token passa a pertencer à construção mais interna ainda
aberta**: o `ELSE` fica com o `IF` mais próximo.

É a regra do COBOL (e do C e do Pascal): um `ELSE` pertence ao `IF` mais
próximo que ainda não tem `ELSE`. Quem quiser o `ELSE` no `IF` externo
escreve `END-IF` para fechar o interno. O padrão do Bison coincide com a
linguagem, e por isso esses conflitos são aceitos.

Três cuidados para não generalizar demais:

1. **"Mais interno" é efeito, não definição.** Tecnicamente, shift só
   quer dizer "empilhe o token e continue lendo".
2. **Nem todo conflito shift/reduce se resolve com shift.** O "sempre
   shift" vale só quando não há precedência declarada. Com `%left` ou
   `%right`, o Bison decide pela precedência e muitas vezes escolhe
   reduce. Exemplo: `A - B - C` com `%left '+' '-'` (linha 1105):
   ```
   pilha:  A - B          token: -
   shift  → A - (B - C)   (errado para subtração)
   reduce → (A - B) - C   ← o %left manda reduzir
   ```
   Aqui "a construção mais recente" levaria ao resultado errado. Esses
   casos não geram aviso e não entram no `%expect`.
3. **O shift padrão só é certo porque a linguagem quer "o mais interno".**
   Numa linguagem que quisesse o contrário, seria preciso reescrever a
   gramática ou declarar precedência.

### 12.5 De onde vêm os 395 conflitos

São todos do mesmo tipo "o mais interno leva", em várias construções
(cada uma gera conflitos em vários estados da tabela):

| Construção | Exemplo | O shift faz |
| --- | --- | --- |
| `ELSE` e terminadores opcionais (`END-IF`, `END-READ`, `END-PERFORM`...) | `IF ... IF ... ELSE` | o `ELSE`/`END-xxx` fica com a instrução mais interna |
| frases condicionais | `READ` dentro de `IF`, seguido de `AT END` | `AT END`, `NOT AT END`, `ON SIZE ERROR`, `INVALID KEY`, `ON OVERFLOW` ficam com a instrução mais interna que os aceita |
| blocos (`bloco`, linha 1655) | `IF A = 1 DISPLAY X MOVE 1 TO B` | o bloco continua enquanto vier outro verbo |
| listas do `STRING` | `STRING A B DELIMITED ...` | a lista continua enquanto vier operando |
| subscritos | `TAB (I)` | `(` logo depois de um nome é subscrito dele |
| `EXIT PERFORM` | `EXIT PERFORM` | é uma instrução só, não `EXIT` seguido de `PERFORM` |

**`%expect 395` é uma proteção.** Com ele, o Bison não avisa sobre esses
conflitos, mas **dá erro se o número mudar**. Se alguém editar a gramática
e criar um conflito novo (que pode ser um erro de verdade), o `bison`
reclama, e o conflito precisa ser analisado antes de o número ser
atualizado.

### 12.6 Shift/reduce × reduce/reduce

| | shift/reduce | reduce/reduce |
| --- | --- | --- |
| o que é | dúvida entre continuar e fechar uma construção | dúvida entre **duas regras diferentes** para fechar |
| escolha padrão do Bison | shift (aqui sempre a certa) | a regra que aparece primeiro no arquivo (quase sempre um erro de gramática) |
| neste projeto | 395, todos do tipo "o mais interno leva" | **nenhum** |

O caso `(A = 1) AND B` × `(A + B) > C` geraria um reduce/reduce: dentro do
parêntese, `A` poderia ser reduzido como início de condição ou de
expressão. Por isso ele é resolvido no adaptador (`AP_COND`/`AP_EXPR`,
regra 9.6), antes de chegar ao Bison.

### 12.7 Como ver os conflitos

```sh
bison -Wcounterexamples -v parser.y
```

- `-Wcounterexamples`: para cada conflito, mostra uma entrada de exemplo
  com as duas árvores possíveis, como em 12.3.
- `-v`: gera o `parser.output`, com todos os estados. Procurando
  `conflict`, aparece cada estado em conflito, com as opções de shift e
  de reduce.

Como prova de entendimento, vale o exercício: pegar um conflito do
`parser.output`, escrever a entrada COBOL que o provoca e dizer qual
árvore o Bison escolhe.

---

## 13. Resumo: o que é Bison direto e o que foi adaptado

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
