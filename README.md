# Compilador COBOL: análises léxica, sintática, semântica e geração de código

O parser descendente recursivo em C recebe do lexer Flex o tipo, o lexema,
a linha e a coluna de cada token. Ele lê fontes em formato fixo, valida as
divisões, os cabeçalhos, as declarações e a estrutura das instruções e
sentenças. Em caso de erro, exibe a posição original e retorna código 1.

## Build e execução no WSL

Com Make:

```sh
make                      # gera build/cobol
./build/cobol programa.cob   # analisa e gera saida/programa (e saida/programa.c)
./saida/programa             # executa o programa compilado
make test                 # teste da semantica e testes em Python
```

Sem Make:

```sh
flex cobol.l
gcc lex.yy.c parser.c semantico.c ast.c gerador.c -o cobol_lexer
./cobol_lexer programa.cob
./saida/programa
```

Opções do compilador:

| Opção | Efeito |
| --- | --- |
| `-d pasta` | pasta dos programas gerados (padrão: `saida`, criada se não existir) |
| `-o nome` | nome do executável dentro da pasta (padrão: nome do fonte sem extensão); com `/`, caminho completo |
| `-C` | gera só o código C (`nome.c`), sem chamar o GCC |
| `-x` | executa o programa logo depois de compilar |
| `-q` | não imprime as tabelas das análises, só os diagnósticos |

Exemplo: `./build/cobol -q -x tests/exemplo.cob` compila e executa em seguida.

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
controle, arquivos, strings (`STRING`, `UNSTRING`, `INSPECT`), `CALL`,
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
- trata `GOBACK` como `STOP RUN`.

O teste `teste_semantico.c` exercita a semântica com ASTs montadas à mão.

A expansão de `COPY` e a geração de código pertencem às etapas seguintes.

## Geração de código (seção 5)

A especificação permite gerar C diretamente, sem código intermediário. O
módulo `gerador.c` percorre a AST já validada pela análise semântica, gera
`saida/nome.c` e chama `gcc -O1 -w -o saida/nome saida/nome.c -lm`. O C gerado inclui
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
- **Condições.** `IF` e `EVALUATE` (`TRUE`, `ALSO`, `THRU`, `ANY`, `OTHER`)
  com `AND/OR/NOT`, condições abreviadas (`A = 1 OR 2`), nomes de nível 88
  (vários valores e faixas, `SET ... TO TRUE`) e testes de classe
  (`NUMERIC`, `ALPHABETIC`, `POSITIVE`...).
- **E/S.** `DISPLAY` (com `NO ADVANCING`; numéricos com sinal e ponto
  decimal, como no GnuCOBOL), `ACCEPT` do teclado e `FROM DATE/DAY/TIME/
  DAY-OF-WEEK`. Arquivos `LINE SEQUENTIAL` (uma linha por registro) e
  `SEQUENTIAL` (registros de tamanho fixo) com `OPEN`, `READ ... INTO`, `AT
  END`, `WRITE ... FROM`, `ADVANCING`, `REWRITE`, `CLOSE` e `FILE STATUS`.
- **Strings e funções.** `STRING`, `UNSTRING`, `INSPECT` (`TALLYING`,
  `REPLACING`, `CONVERTING`, `BEFORE/AFTER INITIAL`), `INITIALIZE`,
  `SEARCH`/`SEARCH ALL` e funções intrínsecas (`UPPER-CASE`, `LOWER-CASE`,
  `REVERSE`, `TRIM`, `LENGTH`, `MOD`, `REM`, `INTEGER`, `MAX`, `MIN`, `SUM`,
  `SQRT`, `RANDOM`, `NUMVAL`, `CURRENT-DATE`, `INTEGER-OF-DATE` etc.).

Erros em tempo de execução, como subscrito fora dos limites ou arquivo
inexistente sem `FILE STATUS`, encerram o programa com código 1 e informam a
linha do fonte COBOL. Ex.: `PROG: erro em tempo de execucao (linha 13 do
fonte): arquivo ARQ (dados.txt): arquivo nao encontrado (status 35)`.

Limitações conhecidas, avisadas na compilação (`arquivo:linha:coluna: aviso
de geracao: ...`): `CALL`, `ALTER` e `START` são ignorados; arquivos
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

## Testes

A preencher!!
