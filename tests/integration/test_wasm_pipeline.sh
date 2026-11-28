#!/bin/bash
# test_wasm_pipeline.sh -- verdicts of map2check --wasm on small WebAssembly
# programs, one property at a time.
#
# Strict: a safe program must not come out FALSE, and a buggy one must. The
# earlier version accepted VERIFICATION FAILED on the safe program ("may be an
# internal KLEE path"), and that is how every module, even
# `int main(void){return 0;}`, came out FALSE without a test noticing.
#
# Expectations:
#   TRUE      VERIFICATION SUCCEEDED
#   FALSE:<p> VERIFICATION FAILED, the property line containing <p>
#   FALSE:<p>@<f>  ... and the reported site (the module's call stack,
#             innermost first) containing <f>
#   NOTFALSE  SUCCEEDED or UNKNOWN (a safe program KLEE cannot exhaust)
#   RC:<n>    refused with exit code <n>
#   LIMIT     a documented limitation: the verdict is printed, not checked
#
# Runs inside the map2check-dev image (wasi-sdk, WABT), MAP2CHECK_PATH at an
# install tree.
set -u

MAP2CHECK_DIR="${MAP2CHECK_PATH:-/workspace/install_e2e}"
MAP2CHECK="$MAP2CHECK_DIR/map2check"
WASI_CLANG="${WASI_SDK_PATH:-/opt/wasi-sdk-33.0-x86_64-linux}/bin/clang"
BUDGET="${WASM_TEST_BUDGET:-60}"
TMPDIR=$(mktemp -d)
PASSED=0
FAILED=0
cleanup() { rm -rf "$TMPDIR"; }
trap cleanup EXIT

# case <name> <expectation> <compile flags> [map2check flags...] < source
case_() {
  local name=$1 expect=$2 cflags=$3; shift 3
  cat > "$TMPDIR/$name.c"
  # shellcheck disable=SC2086
  if ! "$WASI_CLANG" --target=wasm32-wasip1 -O0 $cflags "$TMPDIR/$name.c" \
      -o "$TMPDIR/$name.wasm" > "$TMPDIR/$name.cc" 2>&1; then
    echo "  FAIL  $name: does not compile"; FAILED=$((FAILED+1)); return
  fi
  local work out rc verdict property site
  work=$(mktemp -d)
  out=$(cd "$work" && timeout -k 10 $((BUDGET + 60)) "$MAP2CHECK" --wasm \
      --timeout "$BUDGET" "$@" "$TMPDIR/$name.wasm" 2>&1 < /dev/null)
  rc=$?
  rm -rf "$work"
  verdict=$(echo "$out" | sed 's/\x1b\[[0-9;]*m//g' |
      grep -oE 'VERIFICATION (SUCCEEDED|FAILED|UNKNOWN)' | tail -1)
  property=$(echo "$out" | sed 's/\x1b\[[0-9;]*m//g' |
      grep -A2 'Violated property' | tail -1 | tr -d '\t')
  site=$(echo "$out" | sed 's/\x1b\[[0-9;]*m//g' |
      grep -A1 'Violated property' | tail -1 | sed 's/.* function //')
  local ok=0 want=${expect#FALSE:}
  case $expect in
    TRUE) [ "$verdict" = "VERIFICATION SUCCEEDED" ] && ok=1 ;;
    FALSE:*@*) [ "$verdict" = "VERIFICATION FAILED" ] &&
               echo "$property" | grep -q "${want%@*}" &&
               echo "$site" | grep -q -- "${want#*@}" && ok=1 ;;
    FALSE:*) [ "$verdict" = "VERIFICATION FAILED" ] &&
               echo "$property" | grep -q "$want" && ok=1 ;;
    NOTFALSE) [ -n "$verdict" ] && [ "$verdict" != "VERIFICATION FAILED" ] && ok=1 ;;
    RC:*) [ "$rc" = "${expect#RC:}" ] && ok=1 ;;
    LIMIT) echo "  INFO  $name: ${verdict:-rc=$rc} (documented limitation)"; return ;;
  esac
  if [ $ok = 1 ]; then
    echo "  PASS  $name: ${verdict:-rc=$rc} ${property} ${site:+at $site}"
    PASSED=$((PASSED+1))
  else
    echo "  FAIL  $name: expected $expect, got ${verdict:-no verdict} (rc=$rc) ${property}"
    FAILED=$((FAILED+1))
  fi
}

echo "============================================================"
echo "Map2Check WASM pipeline: verdicts"
echo "============================================================"

# --- safe programs: TRUE ----------------------------------------------------
case_ trivial TRUE "" --memtrack <<'EOF'
int main(void) { return 0; }
EOF
case_ heap_ok TRUE "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { int *p = malloc(10 * sizeof(int)); if (!p) return 1;
  p[0] = 42; p[9] = 99; free(p); return 0; }
EOF
case_ realloc_ok TRUE "" --memtrack <<'EOF'
#include <stdlib.h>
#include <string.h>
int main(void) { char *p = calloc(4, 1); p = realloc(p, 64); memset(p, 'a', 64);
  char *q = strdup("hi"); int r = p[63] + q[1]; free(q); free(p); return r == 0; }
EOF
# stdio: indirect calls (funcref table) and fd_write
case_ printf_ok TRUE "" --memtrack <<'EOF'
#include <stdio.h>
int main(void) { printf("%d %s\n", 42, "ok"); return 0; }
EOF
# wasi-libc's strlen reads an aligned word at a time, past the terminator of
# a 9-byte block; harmless, and not an overflow (Juliet CWE416
# return_freed_ptr, good variant, was FALSE)
case_ strlen_tail_ok TRUE "" --memtrack <<'EOF'
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(void) { char *p = malloc(9); if (!p) return 1; strcpy(p, "GoodSink");
  printf("%s %zu\n", p, strlen(p)); free(p); return 0; }
EOF
case_ div_ok TRUE "" --memtrack <<'EOF'
int main(void) { volatile int z = 0, x = 10; if (z != 0) return x / z; return 0; }
EOF
# abort() prunes the path, as in the native pipeline
case_ abort_ok TRUE "" --memtrack <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int main(void) { char in[4]; if (!fgets(in, sizeof in, stdin)) return 0;
  if (in[0] == 'x') abort(); return 0; }
EOF
case_ exit_ok TRUE "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { char *p = malloc(8); p[7] = 0; free(p); exit(3); }
EOF
# safe, but stdin is symbolic and KLEE need not exhaust it in the budget
case_ stdin_ok NOTFALSE "" --memtrack <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int main(void) { char in[8]; int *h = malloc(10 * sizeof(int)); int d = -1;
  if (fgets(in, sizeof in, stdin)) d = atoi(in);
  if (d >= 0 && d < 10) h[d] = 1;
  free(h); return 0; }
EOF

# --- bugs: FALSE ------------------------------------------------------------
case_ heap_overflow FALSE:FALSE-DEREF@write_past "" --memtrack <<'EOF'
#include <stdlib.h>
__attribute__((noinline)) void write_past(int *p) { p[10] = 999; }
int main(void) { int *p = malloc(10 * sizeof(int)); if (!p) return 1;
  p[0] = 42; write_past(p); free(p); return 0; }
EOF
case_ heap_underwrite FALSE:FALSE-DEREF "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { char *p = malloc(8); if (!p) return 1; p[-1] = 1; free(p); return 0; }
EOF
case_ use_after_free FALSE:FALSE-DEREF "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { char *p = malloc(4); p[0] = 1; free(p); return p[0]; }
EOF
case_ double_free FALSE:FALSE-FREE@main "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { char *p = malloc(4); free(p); free(p); return 0; }
EOF
case_ free_not_at_start FALSE:FALSE-FREE "" --memtrack <<'EOF'
#include <stdlib.h>
int main(void) { char *p = malloc(8); free(p + 2); return 0; }
EOF
case_ realloc_overflow FALSE:FALSE-DEREF "" --memtrack <<'EOF'
#include <stdlib.h>
#include <string.h>
int main(void) { char *p = calloc(4, 1); p = realloc(p, 64); memset(p, 'a', 65);
  free(p); return 0; }
EOF
case_ stdin_overflow FALSE:FALSE-DEREF "" --memtrack <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int main(void) { char in[8]; int *h = malloc(10 * sizeof(int)); int d = -1;
  if (fgets(in, sizeof in, stdin)) d = atoi(in);
  if (d >= 0) h[d] = 1;
  free(h); return 0; }
EOF
case_ null_deref FALSE:FALSE-DEREF "" --memtrack <<'EOF'
#include <stddef.h>
struct s { int a, b; };
int main(void) { volatile struct s *p = NULL; p->b = 1; return 0; }
EOF
case_ outside_memory FALSE:FALSE-DEREF "" --memtrack <<'EOF'
int main(void) { volatile int *p = (int *)0x7ffffff0; *p = 1; return 0; }
EOF

# --- library modules (issue #72) ------------------------------------------
LIB='#include <stdint.h>
#include <stdlib.h>
__attribute__((export_name("soma"))) int32_t soma(int32_t a, int32_t b) { return a + b; }
static char *buf;
__attribute__((export_name("init_buf"))) void init_buf(void) { buf = malloc(16); }
__attribute__((export_name("put"))) void put(uint32_t i) { if (buf && i < 16) buf[i] = 1; }
__attribute__((export_name("put_bad"))) void put_bad(uint32_t i) { if (buf && i <= 16) buf[i] = 1; }'
case_ library_soma TRUE "-mexec-model=reactor" --memtrack --entry-function soma <<< "$LIB"
case_ library_put TRUE "-mexec-model=reactor" --memtrack --entry-function init_buf,put <<< "$LIB"
case_ library_put_bad FALSE:FALSE-DEREF "-mexec-model=reactor" --memtrack --entry-function init_buf,put_bad <<< "$LIB"
case_ library_no_entry RC:1 "-mexec-model=reactor" --memtrack <<< "$LIB"
case_ library_unknown_export RC:1 "-mexec-model=reactor" --memtrack --entry-function nope <<< "$LIB"

# --- refused ----------------------------------------------------------------
# wasm2c lowers i32 arithmetic to unsigned C: nothing for --check-overflow
case_ overflow_refused RC:3 "" --check-overflow <<'EOF'
int main(void) { return 0; }
EOF

# --- documented limitations -------------------------------------------------
# The binary carries no bounds for stack or global objects: an overflow that
# stays inside the stack is not seen.
case_ stack_overflow LIMIT "" --memtrack <<'EOF'
int main(void) { volatile int a[4]; volatile int i = 4; a[i] = 1; return a[0]; }
EOF

echo ""
echo "============================================================"
echo "Results: $PASSED passed, $FAILED failed"
echo "============================================================"
[ $FAILED -eq 0 ]
