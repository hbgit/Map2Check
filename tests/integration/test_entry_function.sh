#!/bin/bash
# test_entry_function.sh -- C programs analysed from a function other than
# main (issue #72).
#
# --entry-function f builds __map2check_entry_harness__ (NonDetPass), which
# calls f with unconstrained arguments: nondet scalars, and for each pointer
# one fresh object of the pointee's type with nondet contents. Before, the
# option was read only with --wasm: a C library ran from main() all the same,
# and without a main() did not link -- UNKNOWN after the whole budget.
set -u

MAP2CHECK_DIR="${MAP2CHECK_PATH:-/workspace/install_e2e}"
MAP2CHECK="$MAP2CHECK_DIR/map2check"
BUDGET="${ENTRY_TEST_BUDGET:-60}"
TMPDIR=$(mktemp -d)
PASSED=0
FAILED=0
cleanup() { rm -rf "$TMPDIR"; }
trap cleanup EXIT

cat > "$TMPDIR/aritmetica.c" <<'EOF'
#include <stdbool.h>
#include <stdint.h>
int32_t soma(int32_t a, int32_t b) { return a + b; }
int32_t soma_segura(int32_t a, int32_t b, bool *teve_overflow) {
  int32_t resultado = a + b; /* the overflow happens here, before the test */
  *teve_overflow = (a > 0 && b > 0 && resultado < 0) ||
                   (a < 0 && b < 0 && resultado >= 0);
  return resultado;
}
int32_t mul_segura(int32_t a, int32_t b, bool *teve_overflow) {
  int64_t produto = (int64_t)a * (int64_t)b;
  *teve_overflow = produto > INT32_MAX || produto < INT32_MIN;
  return (int32_t)produto;
}
int le(const int *v) { return v[0]; }
int le_alem(const int *v) { return v[1]; } /* one int was passed */
EOF

# check <name> <expectation> [map2check flags...]
#   expectation: TRUE, FALSE:<property text>, RC:<exit code>
check() {
  local name=$1 expect=$2; shift 2
  local work out rc verdict property ok=0
  work=$(mktemp -d)
  out=$(cd "$work" && timeout -k 10 $((BUDGET + 60)) "$MAP2CHECK" \
      --timeout "$BUDGET" "$@" "$TMPDIR/aritmetica.c" 2>&1 < /dev/null)
  rc=$?
  rm -rf "$work"
  verdict=$(echo "$out" | sed 's/\x1b\[[0-9;]*m//g' |
      grep -oE 'VERIFICATION (SUCCEEDED|FAILED|UNKNOWN)' | tail -1)
  property=$(echo "$out" | sed 's/\x1b\[[0-9;]*m//g' |
      grep -A2 'Violated property' | tail -1 | tr -d '\t')
  case $expect in
    TRUE) [ "$verdict" = "VERIFICATION SUCCEEDED" ] && ok=1 ;;
    FALSE:*) [ "$verdict" = "VERIFICATION FAILED" ] &&
               echo "$property" | grep -q "${expect#FALSE:}" && ok=1 ;;
    RC:*) [ "$rc" = "${expect#RC:}" ] && ok=1 ;;
  esac
  if [ $ok = 1 ]; then
    echo "  PASS  $name: ${verdict:-rc=$rc} $property"; PASSED=$((PASSED+1))
  else
    echo "  FAIL  $name: expected $expect, got ${verdict:-no verdict} (rc=$rc) $property"
    FAILED=$((FAILED+1))
  fi
}

echo "============================================================"
echo "Map2Check --entry-function on a C library"
echo "============================================================"
check soma_overflow FALSE:OVERFLOW --check-overflow --entry-function soma
check soma_segura_overflow FALSE:OVERFLOW --check-overflow --entry-function soma_segura
check mul_segura_memory TRUE --memtrack --entry-function mul_segura
check pointer_one_object TRUE --memtrack --entry-function le
check pointer_past_object FALSE:FALSE-DEREF --memtrack --entry-function le_alem
check no_main RC:1 --check-overflow
check unknown_function RC:1 --check-overflow --entry-function nope

echo ""
echo "Results: $PASSED passed, $FAILED failed"
[ $FAILED -eq 0 ]
