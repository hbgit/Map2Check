#!/bin/bash
# test_fuzzer_env_passthrough.sh -- the cgroup memory watch runs the fuzzer
# with its AFL_* settings intact.
#
# The fuzzer phase runs under the same cgroup memory watchdog as KLEE
# (runEngineWatched). The watchdog wraps the command as
# `echo $$ > afl.pid; exec env <command>`. The `env` matters: the fuzzer's
# command starts with `AFL_NO_UI=1 AFL_NO_AFFINITY=1 ...` prefixes, and
# dash's built-in `exec` rejects `VAR=value` prefixes ("exec: AFL_NO_UI=1:
# not found", exit 127), so without `env` the fuzzer never runs and every
# fuzzer phase aborts. A fake afl-fuzz (MAP2CHECK_AFL_FUZZ) proves both that
# the fuzzer is invoked and that the AFL_* settings reached it.

set -u

MAP2CHECK_DIR="${MAP2CHECK_PATH:-/workspace/install_e2e}"
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

PASSED=0
FAILED=0
ok()   { echo "  PASS $1"; PASSED=$((PASSED+1)); }
fail() { echo "  FAIL $1: $2"; FAILED=$((FAILED+1)); }

echo "=== Fuzzer phase: AFL_* settings reach afl-fuzz ==="

cat > "$WORK/afl-fuzz" <<EOF
#!/bin/bash
# Record the AFL_* settings the watch wrapper handed over, then exit cleanly.
env | grep '^AFL_' | sort > "$WORK/env.txt"
exit 0
EOF
chmod +x "$WORK/afl-fuzz"

cat > "$WORK/task.c" <<'EOF'
extern int __VERIFIER_nondet_int(void);
int main(void) {
  int x = __VERIFIER_nondet_int();
  if (x > 10) return 1;
  return 0;
}
EOF

# The watchdog's `exec env` wrapper only runs when a memory limit is known
# (a real cgroup, or MAP2CHECK_MEMORY_LIMIT_MB forcing one). Without it the
# phase falls back to plain system() and the wrapper is never exercised.
(cd "$WORK" && MAP2CHECK_MEMORY_LIMIT_MB=3000 \
   MAP2CHECK_AFL_FUZZ="$WORK/afl-fuzz" \
   "$MAP2CHECK_DIR/map2check" --cover-branches --generate-test-suite \
   --nondet-generator afl --timeout 30 task.c > map2check.out 2>&1)

if [ ! -s "$WORK/env.txt" ]; then
  fail "the fake afl-fuzz ran" "it wrote no environment (see map2check.out)"
  sed -n '1,40p' "$WORK/map2check.out" | sed 's/^/    /'
else
  ok "the fake afl-fuzz was invoked through the watch wrapper"
  if grep -q '^AFL_NO_UI=1$' "$WORK/env.txt"; then
    ok "AFL_NO_UI=1 reached the fuzzer"
  else
    fail "AFL_NO_UI=1 reached the fuzzer" "env.txt holds: $(tr '\n' ' ' < "$WORK/env.txt")"
  fi
fi

echo "  Results: $PASSED passed, $FAILED failed"
[ "$FAILED" -eq 0 ]
