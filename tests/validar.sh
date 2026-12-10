#!/bin/bash
# Compila e executa os sete fontes oficiais com entradas fixas.
# Uso (na raiz do repositorio, depois do build):  tests/validar.sh
# Os programas, os .dat de entrada e os arquivos gravados ficam numa pasta
# temporaria, mostrada no inicio; nada e gravado no repositorio.
set -u
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
COBOL=${COBOL:-$RAIZ/build/cobol}
FONTES=$RAIZ/saida   # cada fonte em saida/<programa>/<programa>.cbl
TMP=$(mktemp -d)
echo "Pasta de trabalho: $TMP"

compilar() { # fonte [opcoes...]
  local fonte=$1; shift
  "$COBOL" -q -d "$TMP/saida" "$@" "$fonte" > /dev/null 2> "$TMP/diag.txt"
  local r=$?
  echo "compilacao: codigo de saida $r"
  grep -iE '\[(W|E|S)\]|erro|aviso' "$TMP/diag.txt" | sed 's/^/  /'
  return $r
}

executar() { # programa entrada
  local prog=$1 entrada=$2
  printf '%b' "$entrada" | "$TMP/saida/$prog" > "$TMP/saida.txt" 2>&1
  local r=$?
  sed 's/^/  | /' "$TMP/saida.txt"
  echo "execucao: codigo de saida $r"
}

secao() { echo; echo "==================== $1 ===================="; }

cd "$TMP" || exit 1

secao "BUSCA01A (arquivo LINE SEQUENTIAL, busca por CPF)"
printf '%-30s%02d%011d\n' 'ANA SILVA' 30 11111111111 'BRUNO COSTA' 45 22222222222 \
  'CARLA DIAS' 27 33333333333 > CADASTRO2.dat
compilar "$FONTES/BUSCA01A/BUSCA01A.cbl" && {
  echo "entrada: CPF 22222222222 (2o registro)"; executar BUSCA01A '22222222222\n'
  echo "entrada: CPF 99999999999 (inexistente)"; executar BUSCA01A '99999999999\n'
}

secao "CAD0004A (gravacao de CADASTRO.dat)"
rm -f CADASTRO.dat
compilar "$FONTES/CAD0004A/CAD0004A.cbl" && {
  echo "entrada: MARIA SOUZA/25/123.456.789-00/S, JOAO PEREIRA/7/987.654.321-99/N"
  executar CAD0004A 'MARIA SOUZA\n25\n123.456.789-00\nS\nJOAO PEREIRA\n7\n987.654.321-99\nN\n'
  echo "CADASTRO.dat:"; sed 's/^/  > /' CADASTRO.dat
}

secao "CAIXAREG (decimal com virgula, PIC editada)"
compilar "$FONTES/CAIXAREG/CAIXAREG.cbl" && {
  echo "entrada: 0 (recusado), 10,50, 20, 5,25, S, 0 (recusado), 3,75"
  executar CAIXAREG '0\n10,50\n20\n5,25\nS\n0\n3,75\n'
}

secao "CALCMD01 (media com COMPUTE)"
compilar "$FONTES/CALCMD01/CALCMD01.cbl" && {
  echo "entrada: 10,5 20,25 40 / 3"; executar CALCMD01 '10,5\n20,25\n40\n3\n'
}

secao "CAD0005A (fonte oficial com conflito de merge nas linhas 97-101)"
compilar "$FONTES/CAD0005A/CAD0005A.cbl"
echo "copia com o conflito resolvido (lado HEAD), so para testar o restante:"
sed '/^<<<<<<< /d; /^=======$/,/^>>>>>>> /d' "$FONTES/CAD0005A/CAD0005A.cbl" > CAD0005A.cbl
printf '%-30s%-15s\n' 'ANA' '11 1111-1111' 'BRUNO' '22 2222-2222' > CADAGENDA.dat
compilar CAD0005A.cbl && {
  echo "entrada: 1 CARLA 33 3333-3333 (cadastrar)"; executar CAD0005A '1\nCARLA\n33 3333-3333\n'
  echo "entrada: 2 (listar)"; executar CAD0005A '2\n'
}

secao "CAD0002A (COPY COPY002A + subprograma com LINKAGE)"
compilar "$FONTES/CAD0002A/CAD0002A.cbl" && echo "(compila tambem sozinho)"
echo "chamado por saida/CHAMA02/CHAMA02.cbl (CALL 'CAD0002A'):"
compilar "$FONTES/CHAMA02/CHAMA02.cbl" && {
  echo "entrada: JOAO1 (recusado), JOAO SILVA, 15 (recusado), 30, 32/01/1995"
  echo "         (recusado), 15/02/1995, ANALISTA, semarroba (recusado), joao@x.com,"
  echo "         119999999, RUA A 10, SAO PAULO, SP, 01000000, FIM"
  executar CHAMA02 'JOAO1\nJOAO SILVA\n15\n30\n32/01/1995\n15/02/1995\nANALISTA\nsemarroba\njoao@x.com\n119999999\nRUA A 10\nSAO PAULO\nSP\n01000000\nFIM\n'
}

secao "PROG024A (COPY COD001A + CALL 'PROGDATA', biblioteca)"
rm -f BIBLIOTECA.txt
printf '%05d%-40s%-20s%-1s%-10s\n' 1 'DOM CASMURRO' 'MACHADO DE ASSIS' S '' \
  2 'O CORTICO' 'ALUISIO AZEVEDO' S '' > BIBLIOTECA.dat
compilar "$FONTES/PROG024A/PROG024A.cbl" && {
  echo "entrada: 2/1 (emprestar), 1/3/MEMORIAS POSTUMAS/MACHADO DE ASSIS (cadastrar),"
  echo "         3/1 (devolver), 4 (listar), 9 (sair)"
  executar PROG024A '2\n1\n1\n3\nMEMORIAS POSTUMAS\nMACHADO DE ASSIS\n3\n1\n4\n9\n' | grep -v '^  | \*\( [0-9] -\|=\|==\)' 
  echo "BIBLIOTECA.dat:"; sed 's/^/  > /' BIBLIOTECA.dat
  echo "BIBLIOTECA.txt:"; sed 's/^/  > /' BIBLIOTECA.txt
}
