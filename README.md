# Compilador COBOL: análises léxica, sintática e semântica

O parser descendente recursivo em C recebe do lexer Flex o tipo, o lexema,
a linha e a coluna de cada token. Ele lê fontes em formato fixo, valida as
divisões, os cabeçalhos, as declarações e a estrutura das instruções e
sentenças. Em caso de erro, exibe a posição original e retorna código 1.

## Build e execução no WSL

Com Make:

```sh
make                      # gera build/cobol
./build/cobol programa.cob
make test                 # teste da semantica e testes em Python
```

Sem Make:

```sh
flex cobol.l
gcc lex.yy.c parser.c semantico.c ast.c -o cobol_lexer
./cobol_lexer programa.cob
```

O executável mostra, nesta ordem: a separação de colunas, a tabela de
tokens, o resultado da análise sintática e o da análise semântica (tabela de
símbolos e contagem de diagnósticos). Cada etapa só roda se a anterior não
tiver erros. O código de saída é 1 quando há erro léxico, sintático ou
semântico de severidade E ou S, e 0 caso contrário.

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
