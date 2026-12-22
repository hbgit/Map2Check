#!/bin/bash
# run_wasm_juliet.sh -- Juliet test cases compiled to WebAssembly, through
# map2check --wasm.
#
# Each case of the manifest (default: corpus-50.csv, made by select_corpus.py)
# is compiled with wasi-sdk for wasm32-wasip1, together with the Juliet
# support code, in two variants, as tests/juliet/run_juliet_evaluation.sh does
# for the native suite:
#   bad  = -DINCLUDEMAIN -DOMITGOOD  (expect FALSE)
#   good = -DINCLUDEMAIN -DOMITBAD   (expect TRUE)
# and run with --wasm --memtrack under a budget of INNER_TIMEOUT seconds
# (290 by default, the JBCS paper's), killed at OUTER_TIMEOUT.
#
# Resumes from $RESULTS_DIR/results.csv. Expects the repository at /workspace
# and MAP2CHECK_PATH pointing at an install tree (map2check-v9-eval image).
set -u
M2C=${MAP2CHECK_PATH:?}/map2check
WASI=${WASI_CLANG:-/opt/wasi-sdk-33.0-x86_64-linux/bin/clang}
J=/workspace/tests/juliet/juliet-test-suite-c
CSV_IN=${CSV_IN:-/workspace/tests/juliet/wasm/corpus-50.csv}
OUT=${RESULTS_DIR:?}
INNER=${INNER_TIMEOUT:-290}
OUTER=${OUTER_TIMEOUT:-330}
. /workspace/tests/lib/verdict_classifier.sh
mkdir -p "$OUT/raw" "$OUT/wasm"
CSV=$OUT/results.csv
[ -f "$CSV" ] || echo "case,cwe,variant,expected,verdict,rc,time_s" > "$CSV"

tail -n +2 "$CSV_IN" | while IFS=, read -r c cwe _; do
  src=$(find "$J/testcases" -name "$c.c" | head -1)
  [ -n "$src" ] || { echo "$c,$cwe,-,-,NOSOURCE,-,-" >> "$CSV"; continue; }
  for v in bad:OMITGOOD:FALSE good:OMITBAD:TRUE; do
    IFS=: read -r name def expected <<< "$v"
    grep -q "^$c,$cwe,$name," "$CSV" && continue
    wasm=$OUT/wasm/$c.$name.wasm
    if ! "$WASI" --target=wasm32-wasip1 -O0 -DINCLUDEMAIN -D"$def" \
        -I"$J/testcasesupport" "$src" "$J/testcasesupport/io.c" \
        -o "$wasm" > "$OUT/raw/$c.$name.cc.log" 2>&1; then
      echo "$c,$cwe,$name,$expected,COMPILE_ERROR,-,0" >> "$CSV"; continue
    fi
    work=$(mktemp -d); start=$(date +%s); rc=0
    (cd "$work" && timeout -k 10 "$OUTER" "$M2C" --wasm --memtrack \
        --smt-solver z3 --timeout "$INNER" "$wasm") \
        > "$OUT/raw/$c.$name.log" 2>&1 < /dev/null || rc=$?
    t=$(( $(date +%s) - start )); rm -rf "$work"
    verdict=$(classify_map2check_verdict "$(cat "$OUT/raw/$c.$name.log")" \
        "$rc" "$t" "$INNER")
    echo "$c,$cwe,$name,$expected,$verdict,$rc,$t" >> "$CSV"
  done
done
echo "wasm-juliet finished" >> "$OUT/done.txt"
