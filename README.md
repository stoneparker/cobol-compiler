# Compilador COBOL: análises léxica, sintática, semântica e geração de código

O parser, gerado pelo GNU Bison a partir da gramática `parser.y`, recebe do
lexer Flex o tipo, o lexema, a linha e a coluna de cada token. Ele lê fontes
em formato fixo, valida as divisões, os cabeçalhos, as declarações e a
estrutura das instruções e sentenças. Em caso de erro, exibe a posição
original e retorna código 1.

## Build e execução no WSL

Ferramentas (Ubuntu no WSL):

```sh
sudo apt install flex bison gcc
```

Build:

```sh
mkdir -p build
bison -o build/parser.tab.c parser.y
flex -o build/lex.yy.c cobol.l
gcc -O2 -I. -Ibuild build/lex.yy.c build/parser.tab.c semantico.c ast.c gerador.c origem.c -o build/cobol
```

Uso e testes:

```sh
./build/cobol saida/BUSCA01A/BUSCA01A.cbl  # gera saida/BUSCA01A/BUSCA01A (e BUSCA01A.c)
cd saida/BUSCA01A && ./BUSCA01A            # executa na pasta do programa
gcc teste_semantico.c semantico.c ast.c origem.c -o build/teste_semantico && ./build/teste_semantico > /dev/null
python3 tests/test_parser.py # testes de ponta a ponta (usam build/cobol)
```

Depois de mudar o `parser.y` ou o `cobol.l`, rode o `bison` ou o `flex` de
novo antes do `gcc`. Sem isso, o binário é montado com um `parser.tab.c` ou
um `lex.yy.c` antigo. O `bison` deve terminar sem avisos: a gramática declara
os conflitos esperados com `%expect` (veja `docs/arquitetura.md`, seção 5.4).
As regras e validações da análise sintática estão listadas em
`docs/analise_sintatica.md`.
As funções do runtime usadas pelo C gerado estão descritas em
`docs/runtime.md`.

Opções do compilador:

| Opção | Efeito |
| --- | --- |
| `-d pasta` | pasta dos programas gerados (padrão: a pasta do fonte; criada se não existir) |
| `-o nome` | nome do executável dentro da pasta (padrão: nome do fonte sem extensão); com `/`, caminho completo |
| `-C` | gera só o código C (`nome.c`), sem chamar o GCC |
| `-x` | executa o programa logo depois de compilar |
| `-q` | não imprime as tabelas das análises, só os diagnósticos |
| `-I pasta` | procura copybooks (`COPY`) e subprogramas (`CALL`) também nesta pasta (pode repetir) |
| `-m` | gera só o C de um subprograma (módulo sem `main`); usado internamente pelo `CALL` |

Exemplo: `./build/cobol -q -x saida/exemplo/exemplo.cob` compila e executa em seguida.

O executável mostra, nesta ordem: a separação de colunas, a tabela de
tokens, o resultado da análise sintática, o da análise semântica (tabela de
símbolos e contagem de diagnósticos) e o da geração de código. Cada etapa só
roda se a anterior não tiver erros. O código de saída é 1 quando há erro
léxico, sintático, semântico de severidade E ou S ou de geração; nesse caso
nenhum executável é gerado. Caso contrário, o código de saída é 0.

Quando a análise termina sem erros, o executável imprime no stdout o resultado
de cada divisão reconhecida: o `PROGRAM-ID` e os parágrafos da
`IDENTIFICATION`, as seções e os `SELECT` da `ENVIRONMENT`, as seções, os
`FD` e os itens da `DATA` recuados pela hierarquia de níveis (`[grupo]` marca
itens sem `PIC`) e, na `PROCEDURE`, as seções, os parágrafos e cada instrução
de primeiro nível com a linha de origem. Depois imprime as contagens. Em caso
de erro, o resultado das divisões não é impresso e o diagnóstico vai para o
stderr.

O parser exige `IDENTIFICATION DIVISION` e `PROCEDURE DIVISION`. As divisões
`ENVIRONMENT` e `DATA` são opcionais e seguem essa ordem. A gramática inclui
os comandos básicos e formas de aritmética (com `ON SIZE ERROR` e `GIVING`),
controle, arquivos, strings (`STRING`, `UNSTRING`, `INSPECT`), `CALL`, `COPY`,
`SEARCH`, referência parcial (`NOME(1:3)`), funções intrínsecas e vírgula
decimal com `DECIMAL-POINT IS COMMA`. A figura de `PIC` é um único token do
lexer, o que permite figuras editadas como `-ZZZZZZZZZ9.99`. O comentário
`*>` também é aceito.

## Análise semântica

O parser monta a AST definida em `ast.h` e a entrega a `analisar_semantica`
(`semantico.c`), que aplica as regras da seção 4: compatibilidade de `MOVE`,
unicidade e qualificação com `OF`, destinos de `PERFORM` e `GO TO` e
associação de `OPEN`, `READ`, `WRITE` e `CLOSE` com `FILE-CONTROL` e `FD`.
Também verifica a aritmética (`ADD`, `SUBTRACT`, `MULTIPLY`, `DIVIDE` e
`COMPUTE`): os nomes precisam estar declarados, os operandos precisam ser
numéricos e o item que recebe o resultado precisa ser numérico, ou numérico
editado (como `ZZ9,99`) quando vem de `GIVING`, `REMAINDER` ou `COMPUTE`.
Um nome usado como qualificador (`B` em `A OF B`) conta como utilizado.
Os diagnósticos saem no stderr com a severidade da seção 6 (`[I]`, `[W]`,
`[E]`, `[S]`).

A AST cobre `MOVE`, `DISPLAY`, `ACCEPT`, `PERFORM`, `GO TO`, `IF`,
`STOP RUN`, `OPEN`, `READ`, `WRITE`, `CLOSE`, `ADD`, `SUBTRACT`, `MULTIPLY`,
`DIVIDE` e `COMPUTE`. Ao montá-la, o parser:

- não cria nó para os demais comandos (`EVALUATE`, `STRING`, `SET`...), nem
  para a aritmética com `CORRESPONDING`, mas
  os comandos aninhados neles (corpo de `PERFORM` em linha, `AT END`,
  `ON SIZE ERROR`) entram na lista do parágrafo e continuam verificados;
- usa no `IF` a primeira comparação simples da condição, ou o nome de
  condição (nível 88) quando a condição começa por ele. Sem nenhum dos dois,
  os comandos do `IF` entram na lista do parágrafo, sem o nó `IF`;
- traduz o registro do `WRITE` para o arquivo do `FD` em que ele foi
  declarado;
- representa constantes figurativas como literais (`ZERO` como `0`,
  `SPACES` como `" "`) e ignora operandos que não cabem na AST, como
  `FUNCTION`, expressões e `LENGTH OF`;
- trata `GOBACK` como `STOP RUN` no programa principal; num subprograma
  chamado por `CALL`, ele volta para quem chamou.

O teste `teste_semantico.c` exercita a semântica com ASTs montadas à mão.

## COPY e diagnósticos (seção 6)

`COPY nome [OF|IN biblioteca] [SUPPRESS] [REPLACING a BY b ...].` interrompe
a leitura do arquivo atual e inclui o copybook no texto. A inclusão é feita no
pré-processamento de formato fixo, linha a linha, então valem as mesmas
regras de colunas, comentários e continuação. O `COPY` pode aparecer em
qualquer divisão, inclusive dentro de outro copybook (até 16 níveis).

- **Busca:** pasta do arquivo que contém o `COPY`, pastas de `-I`, pastas da
  variável `COBCPY` (separadas por `:`) e a pasta atual. Em cada uma, o
  compilador tenta o nome puro e as extensões `.cpy`, `.CPY`, `.cbl`, `.cob`
  e `.copy`. Com `OF biblioteca`, também tenta `pasta/biblioteca/nome`.
- **`REPLACING`:** aceita pseudo-texto (`==:PREFIXO:== BY ==WS==`), literais e
  palavras. A troca respeita os limites de palavra e não altera o conteúdo de
  literais, a não ser que o padrão seja um literal. `LEADING`/`TRAILING`
  geram erro.
- **Origem:** cada linha incluída guarda o arquivo e a linha de onde veio
  (`origem.c`). Tokens, erros léxicos, sintáticos e semânticos, avisos de
  geração e erros em tempo de execução apontam o copybook quando o problema
  está nele. Ex.: `[E] Erro semantico em RUIM.cpy, linha 2, coluna 8: ...`.
- **Erros de COPY** (severidade E, impedem o executável): copybook não
  encontrado, inclusão recursiva, `COPY` sem ponto final e `REPLACING` mal
  formado. Formato: `prog.cob:5:8: erro de COPY: copybook 'X' nao
  encontrado (...)`.

Formato dos diagnósticos por etapa:

| Etapa | Formato |
| --- | --- |
| léxico | `arquivo: Erro lexico linha L, coluna C: ...` |
| COPY | `arquivo:L:C: erro de COPY: ...` |
| sintático | `arquivo:L:C: erro sintatico: ...` / `arquivo:L:C: aviso: ...` |
| semântico | `[I\|W\|E\|S] ... em arquivo, linha L, coluna C: ...` |
| geração | `arquivo:L:C: erro de geracao: ...` / `aviso de geracao: ...` |

## Geração de código (seção 5)

A especificação permite gerar C diretamente, sem código intermediário. O
módulo `gerador.c` percorre a AST já validada pela análise semântica, gera
`nome.c` na pasta do fonte e chama `gcc -O1 -w -o nome nome.c -lm` nessa pasta. O C gerado inclui
`runtime/cobol_rt.c`, que implementa a semântica do COBOL. O compilador
procura o runtime ao lado do executável (`runtime/` ou `../runtime/`); a
variável `COBOL_RUNTIME` indica outro caminho.

Tradução adotada:

- **Dados.** Cada item 01/77 vira um vetor de bytes no formato `USAGE
  DISPLAY`: números como dígitos ASCII, com o sinal embutido no último
  dígito ou separado (`SIGN SEPARATE`). Os registros de um `FD` compartilham
  o mesmo vetor, e `REDEFINES` aponta para a mesma memória. `OCCURS` (com
  subscritos e `INDEXED BY`) e referência parcial `NOME(i:n)` verificam os
  limites em tempo de execução. `VALUE` inicializa os itens; sem `VALUE`,
  numéricos começam com zero e os demais com espaços.
- **Aritmética.** Decimal de ponto fixo com mantissa de 128 bits (até 37
  dígitos), com truncamento ou `ROUNDED` no destino, `ON SIZE ERROR` /
  `NOT ON SIZE ERROR`, `GIVING` e `REMAINDER`. `COMPUTE` aceita `+ - * / **`
  com precedência e parênteses.
- **MOVE.** Conversão entre categorias: alfanumérico com preenchimento e
  truncamento (ou `JUSTIFIED RIGHT`), numérico alinhado pelo ponto decimal,
  PIC editada (`Z * 9 . , B 0 / + - CR DB $` e símbolos flutuantes) e
  `BLANK WHEN ZERO`. `MOVE`/`ADD`/`SUBTRACT CORRESPONDING` também são aceitos.
- **Controle.** A PROCEDURE DIVISION vira uma função `executar(de, ate)`. Cada
  parágrafo ou seção é um rótulo. `GO TO` é `goto`. `PERFORM` (de parágrafo,
  seção ou `THRU`) chama a função com a faixa e volta ao fim do último
  parágrafo. Também são tratados `PERFORM ... TIMES/UNTIL/VARYING ...
  AFTER`, `WITH TEST AFTER`, `PERFORM` em linha, `EXIT PERFORM/PARAGRAPH/
  SECTION/PROGRAM`, `NEXT SENTENCE`, `STOP RUN` e `GOBACK`.
- **Condições.** `IF` e `EVALUATE` (`TRUE`, `ALSO`, `THRU`, `ANY`, `OTHER`,
  `WHEN` parcial como `WHEN LESS 18` e `WHEN IS NOT NUMERIC`)
  com `AND/OR/NOT`, condições abreviadas (`A = 1 OR 2`), nomes de nível 88
  (vários valores e faixas, `SET ... TO TRUE`) e testes de classe
  (`NUMERIC`, `ALPHABETIC`, `POSITIVE`...).
- **E/S.** `DISPLAY` (com `NO ADVANCING`; numéricos com sinal e ponto
  decimal, como no GnuCOBOL), `ACCEPT` do teclado e `FROM DATE/DAY/TIME/
  DAY-OF-WEEK`. Arquivos `LINE SEQUENTIAL` (uma linha por registro) e
  `SEQUENTIAL` (registros de tamanho fixo) com `OPEN`, `READ ... INTO`, `AT
  END`, `WRITE ... FROM`, `ADVANCING`, `REWRITE`, `CLOSE` e `FILE STATUS`.
- **CALL estático.** `CALL 'NOME' USING a b` chama o subprograma `NOME`. O
  compilador procura `NOME.cbl`/`.cob` na pasta do fonte, na pasta irmã
  `../NOME/` (como em `saida/NOME/NOME.cbl`), nas pastas de `-I` e na pasta
  atual. Ele gera o C desse fonte como módulo (`NOME.c`, na pasta do executável,
  função `COB_NOME`) num processo separado (`-m`) e liga tudo num executável
  só. Subprogramas que chamam outros também funcionam. Os argumentos são
  passados por referência e a `LINKAGE SECTION` do módulo aponta para eles.
  A `WORKING-STORAGE` do módulo é inicializada na primeira chamada e mantida
  entre chamadas. `GOBACK` e `EXIT PROGRAM` voltam para quem chamou.
  `RETURN-CODE` (registro especial `S9(9)`) volta para o chamador e é o
  código de saída do `STOP RUN`. Programa não encontrado: aviso na
  compilação, e o `CALL` executa o `ON EXCEPTION`, se houver, ou nada. Um
  `CALL` com o nome numa variável é ignorado com aviso.
- **Strings e funções.** `STRING`, `UNSTRING`, `INSPECT` (`TALLYING`,
  `REPLACING`, `CONVERTING`, `BEFORE/AFTER INITIAL`), `INITIALIZE`,
  `SEARCH`/`SEARCH ALL` e funções intrínsecas (`UPPER-CASE`, `LOWER-CASE`,
  `REVERSE`, `TRIM`, `LENGTH`, `MOD`, `REM`, `INTEGER`, `MAX`, `MIN`, `SUM`,
  `SQRT`, `RANDOM`, `NUMVAL`, `CURRENT-DATE`, `INTEGER-OF-DATE` etc.).

Erros em tempo de execução, como subscrito fora dos limites ou arquivo
inexistente sem `FILE STATUS`, encerram o programa com código 1 e informam a
linha do fonte COBOL (ou do copybook). Ex.: `PROG: erro em tempo de execucao
(linha 13 do fonte): arquivo ARQ (dados.txt): arquivo nao encontrado (status 35)`.

Limitações conhecidas, avisadas na compilação (`arquivo:linha:coluna: aviso
de geracao: ...`): `CALL` com nome em variável, `ALTER` e `START` são
ignorados; arquivos
`INDEXED` e `RELATIVE` são tratados como sequenciais; `USAGE COMP` e `COMP-3`
são armazenados como `DISPLAY`, então o tamanho do registro pode diferir do
GnuCOBOL. Uma função intrínseca não suportada é erro de geração e impede o
executável.

## Regras da especificação tratadas como aviso

As especificações do trabalho da disciplina e programas reais divergem da especificação em
pontos que compiladores como o GnuCOBOL aceitam. Nesses casos o parser emite
um aviso (severidade W da seção 6) no stderr, no formato
`arquivo:linha:coluna: aviso: ...`, e não impede a compilação:

- Seção 2.1: divisões, seções, parágrafos e níveis 01/77 fora da Área A
  (colunas 8 a 11). Os fontes `prog002` e `prog003` declaram os níveis 77 e
  01 na coluna 12.
- Seção 3.3: item elementar sem `VALUE`. O `prog003` declara
  `77 WKS-OPCAO PIC A(01).`. A análise semântica registra isso como
  informativo (`[I]`), ou como erro se `semantico.c` for compilado com
  `-DVALUE_OBRIGATORIO`. O nível 88 continua exigindo `VALUE`.

## Validação dos fontes oficiais

Cada programa de teste tem a sua pasta em `saida/<programa>/`, com o fonte
(`<programa>.cbl` ou `.cob`) e, quando ele lê arquivos, os `.dat` de
entrada escritos à mão. A compilação gera na mesma pasta o `.c` e o
executável (e os `.c` dos subprogramas de `CALL`), que o git ignora.
Copybooks e subprogramas também têm pasta própria
(`saida/COD001A/COD001A.cpy`, `saida/PROGDATA/PROGDATA.cbl`), e o
compilador os procura nas pastas irmãs (`../NOME/`). Assim, não é preciso
usar `-I`.

```
saida/PROG024A/
  PROG024A.cbl      fonte
  BIBLIOTECA.dat    arquivo lido pelo programa
  PROG024A.c        gerado: C do programa
  PROGDATA.c        gerado: C do subprograma chamado (saida/PROGDATA/)
  PROG024A          gerado: executável
```

`tests/rodar_testes.sh` compila e executa todos os programas de `saida/`
(os 83 do Coboldicas, o chamador `CHAMA02`, `exemplo` e `validacao`) e
resume o resultado. Com nomes de programas como argumentos, roda só esses
(ex.: `tests/rodar_testes.sh BUSCA01A`). No terminal, cada programa roda de
forma interativa: a saída aparece na tela e os `ACCEPT` esperam o que você
digitar. O programa roda numa cópia temporária dos `.dat`, para não alterar
os arquivos versionados; os arquivos gravados ficam nessa pasta temporária,
cujo caminho é mostrado no fim. Sem terminal (`... < /dev/null`), cada
programa roda com a entrada vazia e limite de 10 s.

`tests/validar.sh` compila e executa os sete fontes oficiais com entradas
fixas. As entradas, os resultados esperados e os observados estão em
`docs/validacao_oficiais.md`.

Para executar à mão, entre na pasta do programa, porque os arquivos são
abertos pelo nome relativo à pasta atual:

```sh
./build/cobol saida/BUSCA01A/BUSCA01A.cbl
cd saida/BUSCA01A
./BUSCA01A                 # digite o CPF, ex.: 22222222222
```

Um programa que grava em arquivos (ex.: PROG024A, que regrava
`BIBLIOTECA.dat`) altera a cópia versionada quando é executado à mão;
`git checkout saida/` restaura os arquivos.

## Testes

A preencher!!
