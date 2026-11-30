#!/bin/bash
# rescore_juliet.sh — rescore a finished Juliet run with classify_for_cwe.
#
#   rescore_juliet.sh <results_dir> [out_csv]
#
# Runs before the CWE-aware scoring wrote a bare FALSE for every FALSE-*
# verdict and counted a leak as the flaw of any CWE. The raw output of every
# run is kept in <results_dir>/raw, and a definitive verdict depends on that
# output alone, so the property of each FALSE is read back from it and the row
# rescored. No run is repeated. The other verdicts are kept as recorded.
#
# Writes out_csv (default <results_dir>/juliet_scope_c_results.rescored.csv)
# and prints, per CWE, TP FP TN FN, the inconclusive runs, precision and recall.
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=../lib/verdict_classifier.sh
. "$SCRIPT_DIR/../lib/verdict_classifier.sh"

DIR="${1:?usage: rescore_juliet.sh <results_dir> [out_csv]}"
CSV="$DIR/juliet_scope_c_results.csv"
OUT="${2:-$DIR/juliet_scope_c_results.rescored.csv}"
[ -f "$CSV" ] || { echo "no $CSV" >&2; exit 1; }

echo "cwe,name,variant,vulnerable,mode,verdict,elapsed_s,classification" > "$OUT"
tail -n +2 "$CSV" | while IFS=, read -r cwe name variant vuln mode verdict elapsed _cls; do
  if [ "$verdict" = "FALSE" ]; then
    raw="$DIR/raw/${name//\//__}.$variant.txt"
    [ -f "$raw" ] || { echo "missing raw log: $raw" >&2; exit 1; }
    verdict=$(classify_map2check_verdict "$(cat "$raw")" 0 0 0)
  fi
  case "$verdict" in
    COMPILE-FAIL | LINK-FAIL) cls="$verdict" ;;
    *) cls=$(classify_for_cwe "$cwe" "$vuln" "$verdict") ;;
  esac
  echo "$cwe,$name,$variant,$vuln,$mode,$verdict,$elapsed,$cls"
done >> "$OUT" || exit 1

python3 - "$OUT" <<'PY'
import collections, csv, sys
per = collections.defaultdict(collections.Counter)
for r in csv.DictReader(open(sys.argv[1])):
    per[r['cwe']][r['classification']] += 1
print('cwe   runs    TP    FP    TN    FN  inconcl  precision  recall')
for cwe in sorted(per, key=int):
    c = per[cwe]
    tp, fp, tn, fn = c['TP'], c['FP'], c['TN'], c['FN']
    inc = sum(c.values()) - tp - fp - tn - fn
    p = f'{100 * tp / (tp + fp):.1f}%' if tp + fp else '-'
    r = f'{100 * tp / (tp + fn):.1f}%' if tp + fn else '-'
    print(f'{cwe:<5}{sum(c.values()):>5}{tp:>6}{fp:>6}{tn:>6}{fn:>6}{inc:>9}{p:>11}{r:>8}')
PY
echo "written: $OUT"
