# Análise sintática do COBOL

O parser descendente recursivo em C recebe do lexer Flex o tipo, o lexema,
a linha e a coluna de cada token. Ele lê fontes em formato fixo, valida as
divisões, os cabeçalhos, as declarações e a estrutura das instruções e
sentenças. Em caso de erro, exibe a posição original e retorna código 1.

## Build e execução no WSL

Com Flex, GCC e Make instalados, execute:

```sh
make
./build/cobol_parser programa.cob
make test
```

Sem Make, o build equivalente ao da primeira entrega é:

```sh
flex cobol.l
gcc lex.yy.c parser.c -o cobol_lexer
./cobol_lexer programa.cob
```

A suíte de testes usa Python 3. O executável lê o fonte do arquivo indicado
ou da entrada padrão, mostra a separação de colunas e a tabela de tokens e,
se o lexer aceitar o fonte, executa a análise sintática.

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

Esta etapa valida a forma das referências. A resolução de nomes, a
verificação de tipos, a expansão de `COPY` e a geração de código pertencem às
etapas seguintes.

## Regras da especificação tratadas como aviso

Alguns fontes da disciplina e programas reais divergem da especificação em
pontos que compiladores como o GnuCOBOL aceitam. Nesses casos o parser emite
um aviso (severidade W da seção 6) no stderr, no formato
`arquivo:linha:coluna: aviso: ...`, e não impede a compilação:

- Seção 2.1: divisões, seções, parágrafos e níveis 01/77 fora da Área A
  (colunas 8 a 11). Os fontes `prog002` e `prog003` declaram os níveis 77 e
  01 na coluna 12.
- Seção 3.3: item elementar da `WORKING-STORAGE` sem `VALUE`. O `prog003`
  declara `77 WKS-OPCAO PIC A(01).`. Na `FILE SECTION` e na `LINKAGE` o
  `VALUE` não se aplica. O nível 88 continua exigindo `VALUE`.

Essas decisões precisam ser confirmadas com o professor.

## Testes

Os testes usam fontes locais e cópias dos dois fontes de erro da primeira
entrega em `tests/regressao/`, para que a contagem de erros léxicos não
dependa das versões da raiz. A validação dos sete fontes oficiais da
apresentação continua pendente.
