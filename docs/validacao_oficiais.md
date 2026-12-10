# Validação dos fontes oficiais

Data: 09/12/2026. Ambiente: WSL (Linux 6.18), GCC, Flex.
Cada fonte fica em `saida/<programa>/<programa>.cbl`, mantido como foi
recebido. Os fontes são idênticos aos do repositório
https://github.com/Coboldicas/codigo_fonte_cobol.

Também estão em `saida/`, cada um na sua pasta e copiados sem alteração do
mesmo repositório, os arquivos de que os fontes oficiais dependem (não
fazem parte dos sete):

- `COPY002A.cpy`: copybook do `CAD0002A`;
- `COD001A.cpy`: copybook do `PROG024A`;
- `PROGDATA.cbl`: subprograma chamado pelo `PROG024A` com `CALL 'PROGDATA'`.

`saida/CHAMA02/CHAMA02.cbl` é um chamador mínimo, escrito para o teste. O
`CAD0002A` é um subprograma (`LINKAGE SECTION`, `PROCEDURE DIVISION USING`,
`GOBACK`). O chamador original dele, `CAD0001A`, depende do `SORT001A`, que no
repositório de origem tem conflito de merge não resolvido.

## Como reproduzir

```sh
# build/cobol: bison, flex e gcc (comandos no README)
tests/validar.sh   # compila e executa os sete com as entradas abaixo
```

O script cria uma pasta temporária com os `.dat` de entrada, compila cada
fonte e executa o programa com as entradas fixas. Ele mostra a saída, o
código de saída e os arquivos gravados.

## Resumo

| Fonte | Recursos exercitados | Compilação | Execução |
| --- | --- | --- | --- |
| BUSCA01A | `LINE SEQUENTIAL`, `READ INTO`/`AT END`, `PERFORM UNTIL ... OR` | ok (0 erros, 2 info) | correta |
| CAD0004A | `OPEN OUTPUT`, `WRITE`, `ACCEPT` numérico | ok | correta |
| CAIXAREG | `DECIMAL-POINT IS COMMA`, `PIC 9(5)V99`, `COMPUTE`, `PIC ZZZ.ZZZ.ZZZ,ZZ` | ok | correta |
| CALCMD01 | `COMPUTE` com divisão, `PERFORM` recursivo de seção, `IF` aninhado | ok | correta |
| CAD0005A | `EVALUATE`, tabela `OCCURS`, `WITH NO ADVANCING`, literal continuado | **erro léxico: conflito de merge no fonte** | correta na cópia com o conflito resolvido |
| CAD0002A | `COPY`, `LINKAGE`/`USING`/`GOBACK`, `EVALUATE WHEN LESS 18` e `WHEN IS NOT NUMERIC`, `INSPECT FUNCTION REVERSE`, `INITIALIZE REPLACING`, referência parcial | ok (1 aviso W) | correta (via `CALL`) |
| PROG024A | `COPY`, `CALL 'PROGDATA' USING`, `RETURN-CODE`, `OPEN EXTEND`, tabela de 50 linhas | ok (1 aviso W) | correta |

Análise do C gerado: os `.c` compilam com `gcc -std=gnu11 -Wall -Wextra
-pedantic`. O único aviso é o uso de `__int128` (extensão do GCC adotada na
aritmética decimal). As execuções com `-fsanitize=address,undefined` não
acusaram erros de memória nem comportamento indefinido.

## Ponto a confirmar: CAD0005A

As linhas 97 a 101 do `CAD0005A.cbl` contêm marcas de conflito do git:

```
<<<<<<< HEAD
                    DISPLAY 'OPÇÃO INVÁLIDA!'
=======
                    DISPLAY 'OPÇÃO INVÁLIDA!' 
>>>>>>> cb85f5b (Adiciona estrutura do projeto COBOL Dicas)
```

Regra (seção 2.1): a coluna 7 só admite `*`, `/`, `-`, `D` ou espaço. O
compilador informa três erros léxicos (`indicador invalido '<' / '=' / '>'
na coluna 7`), sai com código 1 e não gera executável. Os dois lados do conflito são iguais, exceto por um espaço
no fim da linha. Com o conflito resolvido (cópia temporária, sem alterar o
oficial), o programa compila e executa corretamente.

## Entradas, resultados esperados e observados

Os resultados esperados foram calculados pela semântica do COBOL (como no
GnuCOBOL). Os observados são a saída do `validar.sh`; em todos os casos
foram iguais aos esperados.

### BUSCA01A

Entrada `CADASTRO2.dat` (registro de 43 posições: nome 30, idade 2, CPF 11):
ANA SILVA/30/11111111111, BRUNO COSTA/45/22222222222, CARLA DIAS/27/33333333333.

| Entrada | Esperado e observado | Código de saída |
| --- | --- | --- |
| CPF `22222222222` | `CPF ENCONTRADO!`, `QUANTIDADE DE REGISTROS LIDOS: 02` | 0 |
| CPF `11111111111` | `CPF ENCONTRADO!`, lidos `01` | 0 |
| CPF `99999999999` | `CPF NÃO ENCONTRADO!`, lidos `03` | 0 |
| arquivo vazio | `CPF NÃO ENCONTRADO!`, lidos `00` | 0 |
| sem `CADASTRO2.dat` | `BUSCA01A: erro em tempo de execucao (linha 46 do fonte): arquivo ARQUIVO-ENTRADA (CADASTRO2.dat): arquivo nao encontrado (status 35)` | 1 |

### CAD0004A

Entrada: `MARIA SOUZA`, `25`, `123.456.789-00`, `S`, `JOAO PEREIRA`, `7`,
`987.654.321-99`, `N`. O programa mostra os quatro prompts duas vezes e sai
com código 0. `CADASTRO.dat` gravado (idade completada com zeros):

```
MARIA SOUZA                   025123.456.789-00
JOAO PEREIRA                  007987.654.321-99
```

### CAIXAREG

| Entrada | Esperado e observado |
| --- | --- |
| `0` (item 1) | `VALOR DO ITEM 1 ZERADO` e nova pergunta |
| `10,50`, `20`, `5,25` | `VALOR TOTAL DA COMPRA: 000035,75` |
| `S`, `0`, `3,75` | o desconto 0 é recusado (pergunta de novo) |
| — | itens `10,50`, `20,00`, `5,25`; compra `35,75`; desconto `3,75`; final `32,00` (máscara `ZZZ.ZZZ.ZZZ,ZZ`, alinhada à direita em 14 posições) |
| `99999,99`, `12345,6`, `0,01`, `N` | `99.999,99`, `12.345,60`, `,01`; compra e final `112.345,60`; desconto em branco (valor zero com máscara só de Z) |

### CALCMD01

| Entrada | Esperado e observado |
| --- | --- |
| `0`, `10`, `20`, `30`, divisor `3` | `VALOR01 INVALIDO` e nova pergunta; `TOTAL   : 00000060,0000`; `VALOR MEDIO: 00000020,0000` |
| `10,5`, `20,25`, `40`, divisor `3` | `TOTAL   : 00000070,7500`; `VALOR MEDIO: 00000023,5833` (truncado, sem `ROUNDED`) |
| `10`, `20`, `30`, divisor `0` | `VALOR MEDIO: 00000060,0000`: a divisão por zero sem `ON SIZE ERROR` mantém o valor anterior |

### CAD0005A (cópia com o conflito resolvido)

Entrada `CADAGENDA.dat`: ANA/11 1111-1111, BRUNO/22 2222-2222.

| Entrada | Esperado e observado |
| --- | --- |
| `2` | lista os 2 contatos (`*  NOME: ANA ... -  TELEFONE: 11 1111-1111`), `QTDE. REGISTROS: 02` |
| `1`, `CARLA`, `33 3333-3333` | `CADAGENDA.dat` passa a ter 3 linhas |
| `1`, `DANI`, `22 2222-2222` | `NUMERO DO TELEFONE JA ESTA CADASTRADO`; o arquivo não muda |
| `7` | `OPÇÃO INVÁLIDA!` |
| `1`, nome vazio | `FIM DE PROGRAMA` |

### CAD0002A (chamado por `CHAMA02`)

Entrada: `JOAO1` (recusado: nome com dígito), `JOAO SILVA`, `15` (recusado:
menor de 18, `WHEN LESS 18`), `30`, `32/01/1995` (recusado: `WHEN GREATER
31`), `15/02/1995`, `ANALISTA`, `semarroba` (recusado: sem `@`),
`joao@x.com`, `119999999`, `RUA A 10`, `SAO PAULO`, `SP`, `01000000`,
`FIM`.

Observado: mensagens `NOME INVALIDO`, `CADASTRO NAO PERMITIDO PARA MENORES DE
18`, `DIA INVALIDO`, `EMAIL INVALIDO`, `DADOS CADASTRADOS COM SUCESSO!`.
O chamador recebe pela `LINKAGE`:

```
RC=+000000000
REGISTROS: 01
01|JOAO SILVA                    |30|15021995|ANALISTA
joao@x.com                                        |119999999|RUA A 10
SAO PAULO                     |SP|01000000
```

Com um segundo cadastro na mesma execução, a idade e a data não são
perguntadas de novo, e o primeiro dado digitado depois do nome vai para o
cargo. Isso vem do próprio programa: as flags `WRK-IDADE-VALIDA` e
`WRK-DATA-NASC-VALIDA` continuam `'S'`, e o `PERFORM ... UNTIL` testa antes
de executar. O GnuCOBOL se comporta igual.

### PROG024A

Entrada `BIBLIOTECA.dat` (76 posições): 00001 DOM CASMURRO/MACHADO DE ASSIS/S,
00002 O CORTICO/ALUISIO AZEVEDO/S. Menu: `2`/`1` (emprestar),
`1`/`3`/`MEMORIAS POSTUMAS`/`MACHADO DE ASSIS` (cadastrar), `3`/`1`
(devolver), `4` (listar), `9` (sair).

A data vem do `PROGDATA` (`ACCEPT ... FROM DATE YYYYMMDD`) pelo `CALL`; na
execução, `09/12/2026`. Arquivos gravados (código de saída 0):

```
BIBLIOTECA.dat
00001DOM CASMURRO                            MACHADO DE ASSIS    S09/12/2026
00002O CORTICO                               ALUISIO AZEVEDO     S
00003MEMORIAS POSTUMAS                       MACHADO DE ASSIS    S

BIBLIOTECA.txt (OPEN EXTEND: o log cresce a cada execução)
EMPRESTAR |09/12/2026|00001|DOM CASMURRO                            |MACHADO DE ASSIS    |N|09/12/2026|
CADASTRAR |09/12/2026|00003|MEMORIAS POSTUMAS                       |MACHADO DE ASSIS    |S|          |
DEVOLVER  |09/12/2026|00001|DOM CASMURRO                            |MACHADO DE ASSIS    |S|09/12/2026|09/12/2026
```

## Avisos que aparecem na compilação

- `CAD0002A` linha 212: `MOVE WRK-NOME(WRK-IND2:1) TO WRK-CHAR-ATUAL` é
  avisado como truncamento de 30 para 1 posição. A referência parcial tem
  1 posição; o aviso considera o tamanho do item inteiro. Não impede a
  compilação.
- `PROG024A` linha 576: `MOVE RETURN-CODE TO WRK-RETURN-CODE` (`S9(9)` para
  `S9(4)`): possível truncamento. Também não impede a compilação.

## Corpus do Coboldicas

Os fontes do repositório estão em `saida/<programa>/`, uma pasta por fonte:
82 `.cbl`, 1 `.cob` e 2 copybooks `.cpy`, copiados sem alteração do commit `1ffb3bf`
(23/06/2026). Ficaram de fora o que o compilador não usa: `README.md`,
`.gitignore`, o banner `.png`, o mapa CICS `.bms` e os quatro `.jcl` de
mainframe. O compilador encontra os copybooks e os subprogramas chamados
por `CALL` nas pastas irmãs (`../NOME/`), por exemplo:
`./build/cobol saida/PROG024A/PROG024A.cbl`.

Para compilar e executar todos: `tests/rodar_testes.sh`. A pasta
`saida/<programa>/` guarda, versionados, o fonte e os arquivos de entrada
(`.dat`) escritos à mão para os programas que leem arquivos. A compilação
gera ali o `.c` e o executável. No terminal, cada programa roda de forma
interativa, e o que os `ACCEPT` pedem é digitado durante a execução. Sem
terminal, roda com a entrada padrão vazia e limite de 10 s. Em ambos os
casos, o programa roda numa cópia temporária dos `.dat`.

Resultado em 10/12/2026 sem terminal (83 programas do Coboldicas e o
chamador `CHAMA02`): 59 executam até o fim com código 0, 10 param por falta
de entrada no teclado (os mesmos da tabela abaixo) e 15 não compilam. Com
os `.dat` de `saida/`, os programas que leem arquivos processam registros
de exemplo, em vez de arquivos vazios. Alguns resultados dependem da data
do dia: PROG025A calcula os dias de atraso dos boletos, e REL0001A,
REL0002A, PROG023D, PROG023E e PROG028A gravam data e hora.

Resultado em 09/12/2026 (83 programas):

| Situação | Qtde | Programas |
| --- | --- | --- |
| compila e executa até o fim (código 0) | 58 | inclui os que leem arquivos: com o arquivo vazio, exercitam `OPEN`/`READ`/`AT END`/`CLOSE` |
| compila; para por falta de entrada no teclado (código 1) | 10 | CAD0004A, CAIXAREG, CALCMD01, GAMESNAK, PROG004A, PROG009A, PROG022A, PROG028A, PROG033A, PROG040A |
| não compila: conflito de merge no fonte | 7 | CAD0005A, PROG002A, PROG010A, PROG023C, SORT001A, VALIDA1B e CAD0001A (chama SORT001A) |
| não compila: erro no próprio fonte | 4 | ASCII001 (`WS-CODIGO` não declarado), CBREAKEX (código começa na coluna 7, fora do formato fixo), CLIESQL01 (arquivo vazio), TELABMS (macro BMS de CICS, não é COBOL) |
| não compila: regra da especificação | 1 | PROG042A: `0007-INCLUIR-QUANTIDADE-PRODUTO` tem 31 caracteres; a seção 2.2 limita a 30 (o GnuCOBOL aceita) |
| não compila: recurso não suportado | 3 | PROGTEST (`SCREEN SECTION`), PROG006A e clientes-sql (`EXEC SQL`, que exige pré-compilador de banco) |

Nenhuma execução terminou por falha do programa gerado: não houve
segmentation fault nem tempo esgotado. Seis programas compilam com avisos
de construções ignoradas: PROG018A (`ALTER`) e NCURSESDEMO, PROGTEST2,
PROGTEST3, main e ncurses_demo (`CALL` de rotinas da biblioteca ncurses em C).

Duas proteções do runtime surgiram desta execução. Antes delas, CALCMD01 e
PROG033A davam segmentation fault, e cinco programas ficavam presos.

- `ACCEPT` depois do fim da entrada padrão devolve vazio. Na 11ª tentativa
  sem entrada, o programa encerra com código 1 e `ACCEPT sem dados: a entrada
  padrao terminou...`. Isso evita laços infinitos, como um menu que pergunta
  de novo a cada opção inválida.
- `PERFORM` recursivo sem fim (ex.: `MENU` que faz `PERFORM MENU`) encerra
  com `PERFORM aninhado demais (pilha esgotada)` ao atingir 3/4 do limite de
  pilha (`ulimit -s`), em vez de estourar a pilha do C.

Antes do suporte a `COPY` e `CALL`, 54 programas geravam executável; agora
são 68, e nenhum que compilava deixou de compilar.
