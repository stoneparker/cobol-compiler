# Runtime (`runtime/cobol_rt.c`): referência das funções

O `cobol_rt.c` é o conjunto de funções que todo programa gerado usa. O
gerador escreve só *onde* está cada dado e *qual* função chamar; as regras
do COBOL (como um número é guardado, como o `MOVE` converte, como a PIC
editada formata, como um arquivo é lido) ficam aqui.

Este documento é a referência função a função. A visão geral (por que o
runtime existe, a representação dos números, o ciclo de vida de um
programa e um exemplo completo) está em
[`arquitetura.md`, seção 9](arquitetura.md#9-runtime-runtimecobol_rtc).

## Sumário

1. [Como o runtime entra no programa](#1-como-o-runtime-entra-no-programa)
2. [Tipos, constantes e variáveis globais](#2-tipos-constantes-e-variáveis-globais)
3. [Erros e proteções](#3-erros-e-proteções)
4. [Aritmética decimal (`Dec`)](#4-aritmética-decimal-dec)
5. [Leitura de valores](#5-leitura-de-valores)
6. [Armazenamento, `MOVE` e edição](#6-armazenamento-move-e-edição)
7. [Subscritos e referência parcial](#7-subscritos-e-referência-parcial)
8. [Comparações e testes de classe](#8-comparações-e-testes-de-classe)
9. [`DISPLAY` e `ACCEPT`](#9-display-e-accept)
10. [Funções intrínsecas](#10-funções-intrínsecas)
11. [`STRING`, `UNSTRING` e `INSPECT`](#11-string-unstring-e-inspect)
12. [Arquivos](#12-arquivos)
13. [Início e fim do programa](#13-início-e-fim-do-programa)
14. [Tabela: comando COBOL → funções](#14-tabela-comando-cobol--funções)

Na coluna **Usada por**, "gerado" quer dizer que o C gerado chama a função
diretamente; "interna" quer dizer que só outras funções do runtime a
chamam.

---

## 1. Como o runtime entra no programa

Todo `.c` gerado começa com:

```c
#include "/caminho/do/projeto/runtime/cobol_rt.c"
```

- Tudo é `static`: o programa vira uma única unidade de compilação, não há
  biblioteca para ligar e o GCC descarta o que não for usado.
- Os nomes começam com `rt_`/`RT_` para não colidir com os nomes gerados
  (`A_n`, `AT_n`, `P0`...).
- O caminho vem de `localizar_runtime()` no `cobol.l`; a variável de
  ambiente `COBOL_RUNTIME` pode indicar outro arquivo.
- Uma alteração no runtime vale para os programas na próxima compilação
  deles; o compilador não precisa ser recompilado.
- O runtime usa `__int128` (GCC/Clang) e `long double` com `<math.h>`.

---

## 2. Tipos, constantes e variáveis globais

### `Dec`: número decimal de ponto fixo

```c
typedef struct { i128 m; int e; } Dec;   /* valor = m / 10^e */
```

Todo valor numérico intermediário (operandos, resultados de expressões,
argumentos de funções) é um `Dec`. A mantissa de 128 bits comporta até 38
dígitos; o runtime limita os cálculos a `RT_MAX_DIGITOS` (37) para ter
folga. Exemplo: `-12.5` é `{m = -125, e = 1}`.

### `Atrib`: o que a PIC diz sobre um item

| Campo | Significado |
| --- | --- |
| `tipo` | `'X'` alfanumérico, `'A'` alfabético, `'9'` numérico (`USAGE DISPLAY`), `'E'` numérico editado, `'G'` grupo, `'F'` figurativa ou `ALL literal` (padrão que se repete) |
| `digitos` | `'9'`: total de dígitos (`S9(3)V99` → 5) |
| `escala` | `'9'`: dígitos depois do `V` (`S9(3)V99` → 2) |
| `sinal` | a PIC tem `S` |
| `sinal_sep`, `sinal_ini` | `SIGN SEPARATE`, `SIGN LEADING` |
| `pic` | `'E'`: a figura expandida, um símbolo por posição (`ZZ9.99`, não `Z(2)9.99`) |
| `justificado` | `JUSTIFIED RIGHT` |
| `branco_zero` | `BLANK WHEN ZERO` |

O gerador emite um `Atrib` constante (`AT_n`) para cada item.

### `Campo`: um pedaço de memória com seus atributos

```c
typedef struct { unsigned char *d; int tam; const Atrib *a; } Campo;
```

É assim que toda função do runtime recebe um dado: ponteiro para os bytes,
tamanho e atributos. Um item de tabela, uma referência parcial ou um
literal também são `Campo`s.

### Constantes e macros

| Nome | O que é |
| --- | --- |
| `RT_AX` | atributos de um alfanumérico genérico (usado em literais e resultados de funções) |
| `RT_AF` | atributos de figurativa/`ALL`: o conteúdo se repete até preencher o destino |
| `RT_CAMPO(ptr, n, atr)` | monta um `Campo` |
| `RT_LIT(s, n)` | `Campo` alfanumérico com o texto `s` (literal `"ABC"`) |
| `RT_FIG(s, n)` | `Campo` figurativo (`SPACES` → `RT_FIG(" ", 1)`, `ALL "*"` → `RT_FIG("*", 1)`, `ZERO` → `RT_FIG("0", 1)`) |
| `RT_DEC(m, e)` | monta um `Dec` (`RT_DEC(125, 1)` = 12,5) |
| `RT_MAX_DIGITOS` | 37: limite de dígitos nos cálculos |
| `RT_ESCALA_DIVISAO` | 24: casas decimais buscadas numa divisão |
| `RT_ORIGEM_BASE` | 100000: codificação de linha de copybook (seção 3) |
| `RT_MAX_ACCEPT_SEM_ENTRADA` | 10: `ACCEPT`s tolerados depois do fim da entrada |

### Variáveis globais

| Variável | Quem escreve | Para que serve |
| --- | --- | --- |
| `rt_virgula` | `rt_iniciar` | `DECIMAL-POINT IS COMMA`: troca o papel de `.` e `,` na leitura, exibição e edição |
| `rt_erro_calculo` | `rt_divide`, `rt_de_ld` (liga); C gerado (zera antes de cada instrução aritmética) | divisão por zero ou resultado não numérico; o C gerado o consulta para `ON SIZE ERROR` |
| `rt_programa` | `rt_iniciar` | nome do programa nas mensagens de erro |
| `rt_origens`, `rt_total_origens` | `main` gerado | nomes do fonte e dos copybooks, para `rt_abortar` dizer de que arquivo é uma linha |
| `rt_arquivos` | `rt_registrar` | lista dos arquivos do programa, fechados por `rt_parar` |

---

## 3. Erros e proteções

### `rt_abortar(int linha, const char *formato, ...)`

Saída de emergência para erros em tempo de execução. Descarrega o `stdout`,
escreve no `stderr` e encerra com código 1:

```
PROG: erro em tempo de execucao (linha 24 do fonte): subscrito 11 fora dos limites (1 a 10)
```

- `linha` é a linha do fonte COBOL, passada pelo gerador. Se for
  `≥ RT_ORIGEM_BASE`, a linha pertence a um copybook:
  `linha / RT_ORIGEM_BASE` indexa `rt_origens` e `linha % RT_ORIGEM_BASE` é
  a linha dentro dele (`(linha 3 de COD001A.cpy)`). Com `linha = 0`, a
  posição é omitida.
- `formato` segue o `printf`.
- Usada por: interna (`rt_indice`, `rt_parcial`, `rt_status`,
  `rt_aceitar`, `rt_entrar_perform`).

### `rt_entrar_perform(void)`

Chamada no início de cada `executar()` gerado. Como cada `PERFORM` é uma
chamada de função C, uma recursão sem fim (um parágrafo que faz `PERFORM`
de si mesmo, um menu que se chama de novo) estouraria a pilha com
*segmentation fault*. Na primeira chamada, a função guarda o endereço da
base da pilha e o limite (`ulimit -s`, no máximo 64 MiB, 8 MiB se
ilimitado); quando a pilha passa de 3/4 desse limite, encerra com
`PERFORM aninhado demais (pilha esgotada)...`.

- Usada por: gerado.

---

## 4. Aritmética decimal (`Dec`)

As operações não perdem precisão dentro do limite de 37 dígitos. Quando o
resultado não cabe, as casas decimais menos significativas são descartadas
primeiro (truncamento); a parte inteira é preservada.

| Função | O que faz | Usada por |
| --- | --- | --- |
| `rt_p10(n)` | 10ⁿ como `i128` | interna |
| `rt_abs(m)` | valor absoluto de uma mantissa | interna |
| `rt_ndig(m)` | quantidade de dígitos de `m` (`0` → 1) | interna |
| `rt_normalizar(a)` | remove zeros à direita das casas decimais (`{1200, 3}` → `{12, 1}`); zero vira `{0, 0}` | interna |
| `rt_reduzir(a, e)` | muda para `e` casas **truncando**, nunca arredonda | interna; gerado em `FUNCTION INTEGER-PART` |
| `rt_alinhar(&a, &b)` | põe `a` e `b` na mesma escala (a maior), reduzindo-a se a mantissa estourar | interna |
| `rt_soma(a, b)` | `a + b` | gerado (`ADD`, expressões) |
| `rt_subtrai(a, b)` | `a - b` | gerado (`SUBTRACT`, expressões) |
| `rt_multiplica(a, b)` | `a × b`; se o produto passar de 37 dígitos, corta casas decimais dos fatores antes | gerado (`MULTIPLY`, expressões) |
| `rt_divide(a, b)` | `a ÷ b` com até 24 casas decimais (menos, se não couber), truncado. Divisor zero: liga `rt_erro_calculo` e devolve 0 | gerado (`DIVIDE`, expressões, `FUNCTION MEAN`) |
| `rt_potencia(a, b)` | `a ** b`. Expoente inteiro até 64 (em módulo): multiplicações exatas, e expoente negativo vira `1 / aⁿ`. Outros expoentes: `powl` em `long double` | gerado (`**`, `FUNCTION EXP10`) |
| `rt_negativo(a)` | `-a` | gerado (sinal unário, `FUNCTION ABS`) |
| `rt_compara_num(a, b)` | -1, 0 ou 1 | gerado (condições numéricas) |
| `rt_inteiro(a)` | parte inteira truncada como `long long` | gerado (`PERFORM n TIMES`, subscritos, funções) |
| `rt_escala(a, e, arredondar)` | leva para `e` casas: trunca, ou arredonda (meio para longe do zero) com `arredondar = 1` | interna (`rt_guardar`); gerado no resto do `DIVIDE ... REMAINDER` |
| `rt_para_ld(a)` | converte para `long double` | gerado (funções `SQRT`, `LOG`, `SIN`...) |
| `rt_de_ld(x)` | converte de `long double` com até 18 casas, arredondando. `NaN`/infinito ligam `rt_erro_calculo` e devolvem 0 | gerado (mesmas funções) |

Exemplo verificado: `rt_divide(1, 3)` dá `0.333333333333333333333333` (24
casas).

---

## 5. Leitura de valores

### `Dec rt_valor(Campo c)`

O valor numérico de qualquer campo. É a porta de entrada de todo operando
numérico no C gerado.

- **Numérico (`'9'`)**: lê os dígitos e aplica a escala da PIC. Aceita o
  sinal embutido no último (ou primeiro, com `LEADING`) dígito: `'p'` a
  `'y'` = dígito negativo (convenção ASCII do GnuCOBOL), e também a
  convenção EBCDIC (`'{'`, `'A'`–`'I'` positivos, `'}'`, `'J'`–`'R'`
  negativos). Com `SIGN SEPARATE`, lê o `+`/`-` na posição indicada.
  Espaços e outros caracteres valem zero, para não quebrar com áreas não
  inicializadas.
- **Figurativa (`'F'`)**: 0.
- **Qualquer outro** (alfanumérico, editado, grupo): interpreta o texto
  com `rt_dec_texto`.
- Usada por: gerado.

Exemplo: o campo `S9(3)V99` com os bytes `0125p` vale `-12.5`.

### `Dec rt_dec_texto(const unsigned char *s, int n)`

Lê um número de um texto livre: dígitos, ponto decimal (vírgula com
`DECIMAL-POINT IS COMMA`), sinal `-`, `CR` ou `DB` (em qualquer posição),
dígito com sinal embutido. Ignora espaços, tabulações, `+`, `$`, `*` e o
separador de milhar. Para no primeiro caractere que não reconhece.
Exemplo: `"$1,234.50CR"` → `-1234.5`.

- Usada por: interna (`rt_valor`, `rt_aceitar`); gerado em
  `FUNCTION NUMVAL`/`NUMVAL-C`.

### `Dec rt_dec_str(const char *s)`

`rt_dec_texto` para uma string C terminada em `\0`. O gerador a usa para
os literais numéricos (`rt_dec_str("12.5")`) e para as constantes
`FUNCTION PI` e `FUNCTION E`.

---

## 6. Armazenamento, `MOVE` e edição

### `int rt_guardar(Campo d, Dec v, int arredondar, int checar)`

Guarda um valor numérico em um campo, conforme a categoria do destino. É a
função de escrita mais usada.

- **Numérico (`'9'`)**: ajusta a escala (truncando, ou arredondando com
  `arredondar = 1`, que é o `ROUNDED`), escreve os dígitos e o sinal (embutido
  ou separado; sem `S` na PIC, o sinal é descartado). Se a parte inteira
  não cabe, os dígitos da esquerda são cortados.
- **Editado (`'E'`)**: ajusta a escala e chama `rt_editar`.
- **Figurativa**: não faz nada.
- **Alfanumérico, alfabético, grupo**: grava os dígitos do valor, sem sinal
  nem ponto, alinhados à esquerda.
- **Retorno**: 1 se a parte inteira não coube (condição de `SIZE ERROR`),
  senão 0. Com `checar = 1`, nesse caso o destino **não é alterado**, como
  manda o COBOL quando há `ON SIZE ERROR`; com `checar = 0`, os dígitos
  excedentes são cortados.
- Usada por: gerado (aritmética, `VALUE`, `SET`, contadores) e interna.

Exemplos verificados:

| Destino | Valor | Resultado |
| --- | --- | --- |
| `S9(3)V99` | `-12.5` | bytes `0125p` |
| `9(3)` | `1234`, `checar = 0` | `234` |
| `9(3)` | `1234`, `checar = 1` | devolve 1, campo inalterado |
| `9(3)` | `2.5` com `ROUNDED` | `003` |

### `void rt_mover(Campo d, Campo s)`

O `MOVE`. Converte conforme as categorias de origem e destino:

| Origem → destino | Regra |
| --- | --- |
| figurativa → numérico/editado | `ZERO` grava zero; outras figurativas preenchem com o padrão |
| figurativa → outros | repete o padrão até o fim (`ALL "*"` → `******`) |
| grupo ↔ qualquer | cópia de bytes, sem conversão, alinhada à esquerda e completada com espaços |
| qualquer → numérico/editado | `rt_guardar(d, rt_valor(s))` |
| numérico → alfanumérico | os dígitos, sem sinal e sem ponto (`-12.50` em `S9(3)V99` → `01250`) |
| alfanumérico → alfanumérico | cópia alinhada à esquerda (ou à direita, com `JUSTIFIED`), truncada ou completada com espaços |

Origem e destino podem se sobrepor (a cópia passa por um buffer
temporário). Usada por: gerado (`MOVE`, `VALUE` alfanumérico, `INITIALIZE
... REPLACING`) e interna.

### `void rt_editar(Campo d, Dec v)`

Formata `v` segundo a figura editada (`d.a->pic`). Trata:

- `9` (dígito sempre impresso), `Z` (zero à esquerda vira espaço), `*`
  (zero à esquerda vira `*`);
- ponto e vírgula (trocados com `DECIMAL-POINT IS COMMA`), `B` (espaço),
  `0` e `/` (inseridos);
- sinais `+`, `-`, `CR`, `DB` (fixos);
- `$` fixo e **inserção flutuante** (`$$$`, `+++`, `---`): o símbolo fica
  imediatamente à esquerda do primeiro dígito significativo;
- `BLANK WHEN ZERO`, e figura só de `Z` com valor zero: campo em branco;
- `P` (posição de escala, sem caractere).

Exemplos verificados: `-ZZ,ZZ9.99` com `-37.5` → `-    37.50`;
`$$$,$$9.99` com `1234.5` → ` $1,234.50`.

Usada por: interna (`rt_guardar`).

### Funções auxiliares de armazenamento

| Função | O que faz | Usada por |
| --- | --- | --- |
| `rt_limpar(d)` | valor inicial padrão: zero em numérico e editado, espaços no resto | gerado (itens sem `VALUE`, `INITIALIZE`) |
| `rt_preencher(d, padrao)` | repete `padrao` até encher `d` (padrão vazio: espaços) | interna (`rt_mover`) |
| `rt_copiar_texto(d, s, n)` | copia `n` bytes alinhando à esquerda (ou à direita com `JUSTIFIED`), truncando ou completando com espaços | interna |
| `rt_digitos(v, escala, saida, max)` | os dígitos de `v` na escala dada, sem sinal e sem ponto; devolve quantos | interna; gerado para usar uma função numérica como texto |
| `rt_digitos_campo(c, saida)` | os dígitos de um campo numérico, sem o sinal | interna |
| `rt_posicoes_edicao(pic, ...)` | conta as posições de dígito antes e depois do ponto numa figura editada e acha o símbolo flutuante | interna |

---

## 7. Subscritos e referência parcial

### `long rt_indice(Dec v, long maximo, int linha)`

Converte um subscrito para inteiro e confere se está entre 1 e `maximo`
(o `OCCURS`). Fora disso, aborta com `subscrito N fora dos limites (1 a
M)`. O gerador calcula o endereço do elemento com o valor devolvido.

### `Campo rt_parcial(Campo c, Dec inicio, int com_tamanho, Dec tamanho, int linha)`

Referência parcial `X(inicio:tamanho)`. Sem tamanho (`com_tamanho = 0`),
vai até o fim do campo. Confere os limites e aborta com `referencia parcial
(i:t) fora do campo de N posicoes`. O resultado é sempre alfanumérico e
aponta para a mesma memória do campo original (escrever nele altera o
campo).

Ambas: usadas pelo gerado.

---

## 8. Comparações e testes de classe

### `int rt_compara_alfa(Campo a, Campo b)`

Comparação alfanumérica byte a byte, devolvendo -1, 0 ou 1. O menor é
completado com espaços (`"AB" = "AB  "`), e uma figurativa é repetida até o
tamanho do outro (`X = ALL "*"`). Usada por: gerado. As comparações
numéricas usam `rt_compara_num` (seção 4); o gerador escolhe uma das duas
pelas categorias dos operandos.

### `int rt_classe(Campo c, const char *classe)`

Testes de classe e sinal; devolve 1 se verdadeiro.

| `classe` | Verdadeiro quando |
| --- | --- |
| `"NUMERIC"` | todos os bytes são dígitos; num numérico com `S`, aceita o sinal (embutido ou separado) na posição correta. Campo vazio é falso |
| `"ALPHABETIC"` | só letras e espaços |
| `"ALPHABETIC-UPPER"` / `"ALPHABETIC-LOWER"` | só maiúsculas / minúsculas e espaços |
| `"POSITIVE"`, `"NEGATIVE"`, `"ZERO"` | pelo valor numérico (`rt_valor`) |

Usada por: gerado.

---

## 9. `DISPLAY` e `ACCEPT`

| Função | O que faz |
| --- | --- |
| `rt_exibir(c)` | escreve um campo no `stdout`. Numérico `DISPLAY` sai como no GnuCOBOL: todos os dígitos da PIC, sinal explícito se a PIC tem `S`, ponto decimal visível (`S9(3)V99` com `-12.5` → `-012.50`). Os outros tipos saem byte a byte |
| `rt_exibir_dec(v)` | escreve um `Dec` sem zeros à esquerda (resultado de expressão ou função em `DISPLAY`) |
| `rt_fim_linha()` | quebra de linha e `fflush`. O gerador a omite com `NO ADVANCING` |
| `rt_aceitar(c)` | lê uma linha do `stdin` (até 4095 caracteres, sem `\r\n`). Em destino numérico ou editado, interpreta o número com `rt_dec_texto`; senão copia o texto. Depois do fim da entrada, devolve vazio; na 11ª vez seguida, aborta com `ACCEPT sem dados`, para que um menu em laço não fique preso |
| `rt_aceitar_data(c, tipo)` | `ACCEPT ... FROM`: `RT_DATA` (`AAMMDD`), `RT_DATA_LONGA` (`AAAAMMDD`), `RT_DIA` (`AADDD`), `RT_DIA_LONGO` (`AAAADDD`), `RT_HORA` (`HHMMSScc`), `RT_DIA_SEMANA` (1 = segunda ... 7 = domingo). Grava com `rt_mover` |

Todas: usadas pelo gerado. `rt_aceitar` descarrega o `stdout` antes de ler,
para que a pergunta apareça antes da espera.

---

## 10. Funções intrínsecas

As funções que devolvem texto gravam o resultado num **anel de 16 buffers
temporários** (`rt_temporario(n)`): cada chamada usa o próximo buffer e
libera o que estava nele. Isso basta para as funções aninhadas de uma
mesma instrução, mas um resultado não deve ser guardado por ponteiro para
uso posterior.

| `FUNCTION` | Função do runtime | Observação |
| --- | --- | --- |
| `UPPER-CASE`, `LOWER-CASE` | `rt_f_maiusculas(c, maiusculas)` | |
| `REVERSE` | `rt_f_inverter(c)` | |
| `TRIM` [`LEADING`\|`TRAILING`] | `rt_f_aparar(c, modo)` | modo 0 = ambos, 1 = esquerda, 2 = direita. Texto só de espaços dá um espaço, como no GnuCOBOL. Não copia: aponta para dentro do campo |
| `CONCATENATE` | `rt_f_concatenar(n, partes)` | |
| `CURRENT-DATE` | `rt_f_data_atual()` | 21 caracteres: `AAAAMMDDHHMMSScc±HHMM` |
| `CHAR` | `rt_f_caractere(n)` | caractere de código `n - 1` |
| `MAX`, `MIN` | `rt_f_max(n, v, maximo)` | |
| `SUM` | `rt_f_soma(n, v)` | `MEAN` e `RANGE` são montadas pelo gerador com `rt_f_soma`, `rt_f_max` e `rt_divide` |
| `INTEGER` | `rt_f_inteiro(v)` | maior inteiro ≤ v (`-2.5` → `-3`) |
| `INTEGER-PART` | `rt_reduzir(v, 0)` | trunca (`-2.5` → `-2`) |
| `MOD` | `rt_f_mod(a, b)` | `a - b × INTEGER(a / b)`: `MOD(-7, 3) = 2` |
| `REM` | `rt_f_resto(a, b)` | `a - b × INTEGER-PART(a / b)`: `REM(-7, 3) = -1` |
| `FACTORIAL` | `rt_f_fatorial(v)` | exato até onde couber em 37 dígitos |
| `RANDOM` [`(semente)`] | `rt_f_aleatorio(com_semente, semente)` | valor em [0, 1). Sem semente, a primeira chamada usa o relógio |
| `INTEGER-OF-DATE` | `rt_f_inteiro_da_data(aaaammdd)` | dias desde 31/12/1600 (`20260101` → `155229`). Mês inválido dá 0 |
| `DATE-OF-INTEGER` | `rt_f_data_do_inteiro(n)` | inversa da anterior |
| `SQRT`, `LOG`, `LOG10`, `EXP`, `SIN`, `COS`, `TAN`, `ASIN`, `ACOS`, `ATAN` | `rt_de_ld(fn(rt_para_ld(v)))` | via `long double`; precisão de cerca de 18 dígitos |
| `NUMVAL`, `NUMVAL-C` | `rt_dec_texto` | |

Auxiliares: `rt_temporario(n)` (o anel), `rt_texto_de(c)` (um numérico
`DISPLAY` usado como texto vira seus dígitos sem sinal; os outros tipos
passam sem mudança) e `rt_bissexto(ano)`.

`ABS`, `SIGN`, `LENGTH`, `ORD`, `EXP10`, `PI`, `E`, `ANNUITY` e
`WHEN-COMPILED` não têm função própria: o gerador escreve a expressão
diretamente com `RT_DEC`, `rt_negativo`, `rt_potencia` e `rt_dec_str`.

---

## 11. `STRING`, `UNSTRING` e `INSPECT`

### `int rt_string(Campo alvo, Campo *ponteiro, int n, Campo *valores, Campo *delimitadores, int linha)`

`STRING`. Para cada um dos `n` valores, copia para o alvo até o seu
delimitador (`DELIMITED BY op`) ou inteiro (`DELIMITED BY SIZE`, indicado
por um delimitador de tamanho 0), a partir da posição do `POINTER` (ou 1).
O resto do alvo **não é alterado**, como manda o COBOL. Atualiza o
`POINTER`. Devolve 1 em `OVERFLOW` (alvo cheio, ou ponteiro fora do
alvo), para o gerador executar o `ON OVERFLOW`.

### `int rt_unstring(Campo origem, int nd, Campo *delims, int *todos, int na, Campo *alvos, Campo **delim_em, Campo **contadores, Campo *ponteiro, Campo *contagem)`

`UNSTRING`. Percorre a origem a partir do `POINTER` e, para cada um dos `na`
alvos, procura o primeiro dos `nd` delimitadores (`todos[i]` = `ALL`: as
repetições seguidas contam como um só) e move o trecho para o alvo com
`rt_mover`. Sem delimitadores, cada alvo recebe tantos caracteres quanto o
seu tamanho. Preenche, quando pedidos, `DELIMITER IN` (o delimitador
achado, ou espaços), `COUNT IN` (tamanho do trecho), o `POINTER` e o
`TALLYING` (somado ao valor anterior). Devolve 1 em `OVERFLOW`: sobrou
texto na origem depois do último alvo.

### `void rt_inspect(Campo alvo, int n, RtInspecao *cl)`

`INSPECT ... TALLYING` e `REPLACING`. Cada uma das `n` cláusulas é um
`RtInspecao`:

| Campo | Significado |
| --- | --- |
| `tipo` | `RT_CARACTERES` (`CHARACTERS`), `RT_TODOS` (`ALL`), `RT_INICIAIS` (`LEADING`), `RT_PRIMEIRO` (`FIRST`) |
| `contador` | item do `TALLYING` (nulo em `REPLACING`) |
| `valor` | o texto procurado (`tem_valor`) |
| `por` | o texto que substitui (`tem_por`) |
| `limite`, `limite_valor` | `BEFORE` (1) / `AFTER` (2) `INITIAL valor` |

O alvo é percorrido uma vez, da esquerda para a direita. Em cada posição, a
primeira cláusula que casa (dentro da sua região `BEFORE`/`AFTER`) conta
e/ou substitui e avança o tamanho do valor; se nenhuma casa, avança uma
posição. `LEADING` só casa enquanto as ocorrências são contíguas desde o
início da região; `FIRST` casa uma vez só. No máximo 32 cláusulas.

### `void rt_converter(Campo alvo, Campo de, Campo para, int limite, Campo valor)`

`INSPECT ... CONVERTING de TO para [BEFORE|AFTER INITIAL valor]`: troca cada
caractere de `de` pelo da mesma posição em `para`. Com `para` figurativo
(`TO ALL "X"`), o padrão se repete.

### Auxiliares

| Função | O que faz |
| --- | --- |
| `rt_procurar(s, n, padrao, de)` | posição da primeira ocorrência de `padrao` em `s` a partir de `de`, ou -1 |
| `rt_regiao(alvo, limite, valor, &ini, &fim)` | o trecho afetado por `BEFORE`/`AFTER INITIAL valor`. Se o valor não existe, `BEFORE` vale o campo todo e `AFTER` não vale nenhum trecho |

As quatro funções principais são usadas pelo gerado; as auxiliares são
internas.

---

## 12. Arquivos

### `Arquivo`

Uma estrutura por `SELECT`, emitida pelo gerador (`ARQ_n`):

| Campo | Significado |
| --- | --- |
| `nome`, `destino` | nome no `SELECT` e no `ASSIGN TO` |
| `destino_variavel`, `destino_campo` | `ASSIGN TO item`: o nome do arquivo é lido do item ao abrir |
| `organizacao` | `RT_SEQUENCIAL`, `RT_LINHA` (`LINE SEQUENTIAL`), `RT_INDEXADO`, `RT_RELATIVO` |
| `opcional` | `SELECT OPTIONAL` |
| `registro`, `tam_registro` | área do registro do `FD` |
| `tem_status`, `status` | item do `FILE STATUS` |
| `f`, `aberto`, `modo`, `fim`, `ausente` | estado em tempo de execução |
| `ultima_pos`, `ultimo_tam` | posição e tamanho do último registro lido (para o `REWRITE`) |

Organizações indexada e relativa são tratadas como sequenciais (gravação
de tamanho fixo).

### Funções

| Função | Comando | Comportamento |
| --- | --- | --- |
| `rt_registrar(a)` | (inicialização) | põe o arquivo na lista que `rt_parar` fecha no fim |
| `rt_abrir(a, modo, linha)` | `OPEN` | `modo`: `RT_ENTRADA`, `RT_SAIDA`, `RT_ES` (`I-O`), `RT_EXTENSAO`. O nome físico vem, nesta ordem, do item (`ASSIGN TO` variável), da variável de ambiente `DD_<destino>`, da variável `<destino>` (se o destino não tem ponto) ou do próprio destino. `EXTEND` cria o arquivo se ele não existe. `OPTIONAL` ausente em `INPUT`/`I-O`: abre "vazio", status `05`, e o primeiro `READ` dá fim de arquivo |
| `rt_fechar(a, linha)` | `CLOSE` | |
| `rt_ler(a, linha)` | `READ` | devolve 0 (leu), 1 (fim: `AT END`) ou 2 (erro). `LINE SEQUENTIAL`: lê até `\n`, ignora `\r`, corta o que passa do registro e completa com espaços. Sequencial: lê `tam_registro` bytes |
| `rt_escrever(a, registro, avanco, linhas, pagina, linha)` | `WRITE` | `LINE SEQUENTIAL`: corta os espaços à direita e termina com `\n`; `avanco` 1 = `BEFORE`, 2 = `AFTER` `n LINES` (quebras de linha extras) ou `PAGE` (`\f`). Sequencial: grava o registro inteiro |
| `rt_regravar(a, registro, linha)` | `REWRITE` | exige `OPEN I-O` e um `READ` anterior; volta à posição do último registro lido e o sobrescreve (em `LINE SEQUENTIAL`, mantendo o tamanho da linha lida) |
| `rt_status(a, codigo, linha, msg)` | interna | grava o código no `FILE STATUS`, se existir. Código `3x` ou `4x` **sem** `FILE STATUS` declarado aborta o programa com a mensagem; com `FILE STATUS`, o programa segue e decide |

Códigos de status usados:

| Código | Situação |
| --- | --- |
| `00` | sucesso |
| `05` | `OPTIONAL` ausente aberto |
| `10` | fim do arquivo |
| `35` | `OPEN INPUT`/`I-O` de arquivo que não existe |
| `37` | `OPEN OUTPUT`/`EXTEND` que não conseguiu abrir o arquivo (permissão, pasta inexistente) |
| `41` | `OPEN` de arquivo já aberto |
| `42` | `CLOSE` de arquivo não aberto |
| `43` | `REWRITE` sem `READ` anterior ou fora de `I-O` |
| `47` | `READ` sem `OPEN INPUT`/`I-O` |
| `48` | `WRITE` sem `OPEN OUTPUT`/`I-O`/`EXTEND` |

---

## 13. Início e fim do programa

| Função | O que faz | Usada por |
| --- | --- | --- |
| `rt_iniciar(programa, virgula)` | guarda o nome do programa (para as mensagens) e liga `DECIMAL-POINT IS COMMA` | `main` gerado; num subprograma, a primeira chamada |
| `rt_parar(codigo)` | `STOP RUN`: descarrega o `stdout`, fecha todos os arquivos registrados e encerra com `codigo` (o valor de `RETURN-CODE`) | gerado (`STOP RUN`, fim de `main`, e `GOBACK`/`EXIT PROGRAM` no programa principal; num subprograma eles voltam por `longjmp`) |

Sequência em um programa principal:

```
main()
 ├─ rt_origens = ORIGENS; rt_total_origens = N;   (se houver copybooks)
 ├─ rt_iniciar("PROG", virgula)
 ├─ inicializar()       memset com espaços, rt_limpar, rt_guardar/rt_mover dos VALUE, rt_registrar
 ├─ executar(0, -1)     a PROCEDURE DIVISION; cada entrada chama rt_entrar_perform()
 └─ rt_parar(codigo)
```

---

## 14. Tabela: comando COBOL → funções

| Comando | Funções do runtime chamadas pelo C gerado |
| --- | --- |
| `VALUE`, item sem `VALUE`, `INITIALIZE` | `rt_guardar`, `rt_mover`, `rt_limpar` |
| `MOVE` | `rt_mover` (e `rt_indice`/`rt_parcial` nos endereços) |
| `ADD`, `SUBTRACT`, `MULTIPLY`, `DIVIDE`, `COMPUTE` | `rt_valor`, `rt_soma`/`rt_subtrai`/`rt_multiplica`/`rt_divide`/`rt_potencia`, `rt_guardar` (com `checar` se houver `SIZE ERROR`), `rt_erro_calculo`, `rt_escala` (`REMAINDER`) |
| `IF`, `EVALUATE`, `PERFORM UNTIL`, `SEARCH` | `rt_compara_num`, `rt_compara_alfa`, `rt_classe`, `rt_valor` |
| `PERFORM` | `rt_entrar_perform`, `rt_inteiro` (`n TIMES`) |
| `SET` | `rt_guardar`, `rt_soma`/`rt_subtrai` (`UP BY`/`DOWN BY`) |
| `DISPLAY` | `rt_exibir`, `rt_exibir_dec`, `rt_fim_linha` |
| `ACCEPT` | `rt_aceitar`, `rt_aceitar_data` |
| `STRING`, `UNSTRING` | `rt_string`, `rt_unstring` |
| `INSPECT` | `rt_inspect`, `rt_converter` |
| `OPEN`, `CLOSE`, `READ`, `WRITE`, `REWRITE` | `rt_abrir`, `rt_fechar`, `rt_ler`, `rt_escrever`, `rt_regravar` |
| `FUNCTION ...` | seção 10 |
| `STOP RUN`, `GOBACK` | `rt_parar` |
