#!/bin/bash
# Compila e executa os programas de teste.
# Uso (na raiz, depois do build): tests/rodar_testes.sh [programa...]
# Sem argumentos roda todos; com argumentos, so os citados (ex.: BUSCA01A).
#
# Cada programa tem a sua pasta saida/<programa>/, com o fonte
# (<programa>.cbl ou .cob) e os arquivos que ele le (*.dat). A compilacao gera
# ali <programa>.c e o executavel (e os .c dos subprogramas de CALL), que o
# git ignora. Copybooks e subprogramas ficam nas pastas irmas
# (saida/COD001A/COD001A.cpy, saida/PROGDATA/PROGDATA.cbl), onde o compilador
# os procura.
# Cada programa roda numa copia temporaria dos .dat, para nao alterar os
# arquivos versionados; os arquivos gravados ficam nessa pasta temporaria,
# mostrada no fim. No terminal, o programa roda interativo: a saida e os
# erros aparecem na tela e os ACCEPT esperam o que for digitado. Sem
# terminal (ex.: `... < /dev/null`), roda com a entrada padrao vazia e limite
# de 10 s, e a saida fica em out.txt e err.txt na pasta temporaria.
set -u
RAIZ=$(cd "$(dirname "$0")/.." && pwd)
COBOL=${COBOL:-$RAIZ/build/cobol}
SAIDA=$RAIZ/saida
TMP=$(mktemp -d)

fontes=()
for d in "$SAIDA"/*/; do
  n=$(basename "$d")
  for f in "$d$n.cbl" "$d$n.cob"; do [ -f "$f" ] && fontes+=("$f"); done
done
if [ $# -gt 0 ]; then
  escolhidos=()
  for p in "$@"; do
    achou=0
    for f in "${fontes[@]}"; do
      [ "$(basename "${f%.*}")" = "$p" ] && { escolhidos+=("$f"); achou=1; }
    done
    [ $achou = 1 ] || echo "programa nao encontrado: $p" >&2
  done
  fontes=("${escolhidos[@]}")
fi

: > "$TMP/resultado.tsv"
for f in "${fontes[@]}"; do
  n=$(basename "${f%.*}")
  d=$(dirname "$f")
  t=$TMP/$n
  mkdir -p "$t"
  rm -f "$d/$n" "$d"/*.c
  "$COBOL" -q "$f" > /dev/null 2> "$t/compilacao.txt"; rc=$?
  if [ ! -x "$d/$n" ]; then
    ex=NAO_COMPILA
    msg=$(grep -m1 -iE 'erro|\[E\]' "$t/compilacao.txt" | sed 's#.*/##' | cut -c1-120)
  else
    find "$d" -maxdepth 1 -type f -name '*.dat' -exec cp {} "$t/" \;
    if [ -t 0 ]; then
      echo "==================== $n ===================="
      (cd "$t" && "$d/$n"); ex=$?
      : > "$t/err.txt"
    else
      (cd "$t" && timeout 10 "$d/$n" > out.txt 2> err.txt); ex=$?
      [ $ex = 124 ] && ex=TIMEOUT
    fi
    msg=$(tr '\n' ' ' < "$t/err.txt" | sed "s#^$n: ##" | cut -c1-120)
  fi
  printf '%s\t%s\t%s\t%s\n' "$n" "$rc" "$ex" "$msg" >> "$TMP/resultado.tsv"
  echo "$n: compilacao $rc, execucao $ex${msg:+ ($msg)}"
done

echo
echo "Arquivos gravados pelos programas: $TMP/<programa>"
echo "Programas: $(wc -l < "$TMP/resultado.tsv")"
awk -F'\t' '{ if ($3=="NAO_COMPILA") c="nao compila"; else if ($3=="0") c="executou (codigo 0)";
  else if ($3=="TIMEOUT") c="tempo esgotado"; else c="executou com erro (codigo " $3 ")"; print c }' \
  "$TMP/resultado.tsv" | sort | uniq -c
