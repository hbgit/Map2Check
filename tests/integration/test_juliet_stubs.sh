#!/bin/bash
# test_juliet_stubs.sh — the Juliet print sinks of tests/juliet/juliet_stubs.c
# must read what they print.
#
# They were no-ops, so a flaw whose only use is the print never happened: 36
# of 70 CWE-416 bad programs (use after free through printLine or
# printStructLine) came out TRUE. Each case below is built the way
# run_juliet_evaluation.sh builds a testcase (clang -O0 -g, linked with the
# stubs) and checked with --memtrack.
#
# Needs the Juliet submodule (testcasesupport) and MAP2CHECK_PATH.
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
MAP2CHECK="${MAP2CHECK_PATH:-/workspace/install_castle_ci}/map2check"
CLANG="${CLANG:-/usr/bin/clang-16}"
LLVM_LINK="${LLVM_LINK:-/usr/bin/llvm-link-16}"
JULIET_DIR="${JULIET_DIR:-$SCRIPT_DIR/../juliet/juliet-test-suite-c}"
SUPPORT="$JULIET_DIR/testcasesupport"
STUBS="$SCRIPT_DIR/../juliet/juliet_stubs.c"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
PASSED=0
FAILED=0

[ -f "$SUPPORT/std_testcase.h" ] || { echo "FATAL: no Juliet testcasesupport at $SUPPORT"; exit 1; }
"$CLANG" -c -emit-llvm -g -O0 -I "$SUPPORT" "$STUBS" -o "$TMP/stubs.bc" ||
  { echo "FATAL: juliet_stubs.c does not compile"; exit 1; }

# case_ <name> <TRUE|FALSE-DEREF> < source
case_() {
  local name=$1 expect=$2 out got
  cat > "$TMP/$name.c"
  "$CLANG" -c -emit-llvm -g -O0 -I "$SUPPORT" "$TMP/$name.c" -o "$TMP/$name.bc" &&
    "$LLVM_LINK" "$TMP/$name.bc" "$TMP/stubs.bc" -o "$TMP/$name.linked.bc" ||
    { echo "  FAIL $name: does not build"; FAILED=$((FAILED+1)); return; }
  out=$(cd "$TMP" && timeout -k 10 120 "$MAP2CHECK" --memtrack --timeout 60 \
    "$TMP/$name.linked.bc" 2>&1 | sed 's/\x1b\[[0-9;]*m//g')
  if echo "$out" | grep -q 'FALSE-DEREF'; then got=FALSE-DEREF
  elif echo "$out" | grep -q 'VERIFICATION SUCCEEDED'; then got=TRUE
  else got=$(echo "$out" | grep -oE 'FALSE-[A-Z]+|VERIFICATION [A-Z]+' | tail -1); fi
  if [ "$got" = "$expect" ]; then
    echo "  PASS $name: $got"; PASSED=$((PASSED+1))
  else
    echo "  FAIL $name: expected $expect, got ${got:-no verdict}"; FAILED=$((FAILED+1))
  fi
}

echo "============================================================"
echo "Juliet stubs: the print sinks read their data"
echo "============================================================"

case_ printLine_freed FALSE-DEREF <<'EOF'
#include "std_testcase.h"
int main(void) { char *d = (char *)malloc(8); if (!d) return 1;
  strcpy(d, "abc"); free(d); printLine(d); return 0; }
EOF
case_ printWLine_freed FALSE-DEREF <<'EOF'
#include "std_testcase.h"
int main(void) { wchar_t *d = (wchar_t *)malloc(8 * sizeof(wchar_t)); if (!d) return 1;
  d[0] = L'a'; d[1] = L'\0'; free(d); printWLine(d); return 0; }
EOF
case_ printStructLine_freed FALSE-DEREF <<'EOF'
#include "std_testcase.h"
int main(void) { twoIntsStruct *d = (twoIntsStruct *)malloc(sizeof(twoIntsStruct));
  if (!d) return 1; d->intOne = 1; d->intTwo = 2; free(d); printStructLine(d); return 0; }
EOF
case_ printBytesLine_past_end FALSE-DEREF <<'EOF'
#include "std_testcase.h"
int main(void) { unsigned char *d = (unsigned char *)malloc(4); if (!d) return 1;
  memset(d, 1, 4); printBytesLine(d, 5); free(d); return 0; }
EOF
case_ print_live_ok TRUE <<'EOF'
#include "std_testcase.h"
int main(void) { char *d = (char *)malloc(8); twoIntsStruct s = {1, 2};
  if (!d) return 1; strcpy(d, "abc"); printLine(d); printLine(NULL);
  printStructLine(&s); printBytesLine((unsigned char *)d, 4); free(d); return 0; }
EOF

echo ""
echo "============================================================"
echo "Results: $PASSED passed, $FAILED failed"
echo "============================================================"
[ $FAILED -eq 0 ]
