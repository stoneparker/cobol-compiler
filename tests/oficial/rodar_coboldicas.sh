#!/bin/bash
# Compila e executa todos os programas de tests/oficial/coboldicas.
# Uso (na raiz, depois de `make`): tests/oficial/rodar_coboldicas.sh [pasta]
# A pasta padrao e saida/, a mesma do compilador: la ficam os executaveis,
# os .c gerados e os diagnosticos (<programa>.diag); cada execucao roda em
# saida/execucao/<programa>/, com a saida (out.txt), os erros (err.txt) e os
# arquivos lidos ou gravados pelo programa.
# Cada programa roda numa pasta propria com a entrada padrao vazia e limite
# de 10 s. Se faltar um arquivo de entrada (status 35), ele e criado vazio e
# o programa roda de novo, para exercitar OPEN/READ/AT END/CLOSE.
# Resultado em <pasta>/resultado.tsv: programa, codigo da compilacao,
# codigo da execucao (NAO_COMPILA, TIMEOUT ou o numero), arquivos criados e
# mensagem de erro em tempo de execucao.
set -u
RAIZ=$(cd "$(dirname "$0")/../.." && pwd)
COBOL=${COBOL:-$RAIZ/build/cobol}
SRC=$RAIZ/tests/oficial/coboldicas
W=${1:-$RAIZ/saida}
mkdir -p "$W/execucao"
: > "$W/resultado.tsv"
for f in "$SRC"/*.cbl "$SRC"/*.cob; do
  n=$(basename "${f%.*}")
  rm -f "$W/$n"
  timeout 120 "$COBOL" -q -d "$W" "$f" > /dev/null 2> "$W/$n.diag"; rc=$?
  if [ ! -x "$W/$n" ]; then
    printf '%s\t%s\tNAO_COMPILA\t\t%s\n' "$n" "$rc" \
      "$(grep -m1 -iE 'erro|\[E\]' "$W/$n.diag" | sed 's#.*/coboldicas/##' | cut -c1-120)" \
      >> "$W/resultado.tsv"
    continue
  fi
  d=$W/execucao/$n; rm -rf "$d"; mkdir -p "$d"; criados=""
  for _ in 1 2 3 4 5 6; do
    (cd "$d" && timeout 10 "$W/$n" < /dev/null > out.txt 2> err.txt); ex=$?
    falta=$(grep -o '([^()]*): arquivo nao encontrado (status 35)' "$d/err.txt" | sed 's/^(\(.*\)): .*/\1/')
    [ -n "$falta" ] && [ ! -e "$d/$falta" ] || break
    : > "$d/$falta"; criados="$criados $falta"
  done
  [ $ex = 124 ] && ex=TIMEOUT
  printf '%s\t%s\t%s\t%s\t%s\n' "$n" "$rc" "$ex" "$criados" \
    "$(tr '\n' ' ' < "$d/err.txt" | sed "s#^$n: ##" | cut -c1-120)" >> "$W/resultado.tsv"
done
echo "Pasta: $W"
echo "Programas: $(wc -l < "$W/resultado.tsv")"
awk -F'\t' '{ if ($3=="NAO_COMPILA") c="nao compila"; else if ($3=="0") c="executou (codigo 0)";
  else if ($3=="TIMEOUT") c="tempo esgotado"; else c="executou com erro (codigo " $3 ")"; print c }' \
  "$W/resultado.tsv" | sort | uniq -c
