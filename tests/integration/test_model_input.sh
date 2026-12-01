#!/bin/bash
# test_model_input.sh — --model-input: the program's libc input is
# nondeterministic.
#
# Without it, fgets on stdin reads nothing, getenv finds nothing, connect is
# refused and accept waits forever: a flaw that needs input is never reached,
# and the verdict is TRUE (Juliet CWE-761: 80 of 100 flawed programs). Each
# case below has a flaw only some input reaches, or none at all.
#
# Needs MAP2CHECK_PATH (KLEE and AFL++ available, as in map2check-dev).
set -u

SCRIPT_DIR="$(cd "$(dirname "$0")" && pwd)"
# shellcheck source=../lib/verdict_classifier.sh
. "$SCRIPT_DIR/../lib/verdict_classifier.sh"
MAP2CHECK="${MAP2CHECK_PATH:-/workspace/install_castle_ci}/map2check"
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
PASSED=0
FAILED=0

# case_ <name> <expected verdict> <map2check flags...> < source
case_() {
  local name=$1 expect=$2 out got rc=0
  shift 2
  mkdir -p "$TMP/$name"
  cat > "$TMP/$name/$name.c"
  out=$(cd "$TMP/$name" && timeout -k 10 200 "$MAP2CHECK" --timeout 60 "$@" \
    "$name.c" 2>&1) || rc=$?
  got=$(classify_map2check_verdict "$out" "$rc" 0 0)
  if [ "$got" = "$expect" ]; then
    echo "  PASS $name: $got"; PASSED=$((PASSED+1))
  else
    echo "  FAIL $name: expected $expect, got $got"; FAILED=$((FAILED+1))
  fi
}

echo "============================================================"
echo "--model-input: libc input is nondeterministic"
echo "============================================================"

# The Juliet CWE-761 shape: the pointer walks the input, then is freed.
WALK='for (; *data != 0; data++) if (*data == 83) break;
  free(data); return 0; }'

case_ stdin_off TRUE --memtrack <<EOF
#include <stdio.h>
#include <stdlib.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  if (fgets(data, 100, stdin) == NULL) data[0] = 0;
  $WALK
EOF
case_ stdin_fgets FALSE-FREE --memtrack --model-input <<EOF
#include <stdio.h>
#include <stdlib.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  if (fgets(data, 100, stdin) == NULL) data[0] = 0;
  $WALK
EOF
case_ stdin_fgets_safe TRUE --memtrack --model-input <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  if (fgets(data, 100, stdin) == NULL) data[0] = 0;
  size_t i; for (i = 0; data[i] != 0; i++) if (data[i] == 'S') break;
  free(data); return 0; }
EOF
case_ stdin_fgetws FALSE-FREE --memtrack --model-input <<EOF
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
int main(void) { wchar_t *data = malloc(100 * sizeof(wchar_t)); if (!data) return 1;
  data[0] = 0; if (fgetws(data, 100, stdin) == NULL) data[0] = 0;
  $WALK
EOF
case_ getenv FALSE-FREE --memtrack --model-input <<EOF
#include <stdlib.h>
#include <string.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  char *e = getenv("ADD"); if (e != NULL) strncat(data, e, 99);
  $WALK
EOF
case_ fopen_missing_file FALSE-FREE --memtrack --model-input <<EOF
#include <stdio.h>
#include <stdlib.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  FILE *f = fopen("/nonexistent/m2c-input", "r");
  if (f != NULL) { if (fgets(data, 100, f) == NULL) data[0] = 0; fclose(f); }
  $WALK
EOF
case_ connect_recv FALSE-FREE --memtrack --model-input <<EOF
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  int s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s != -1) { struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = inet_addr("127.0.0.1");
    a.sin_port = htons(27015);
    if (connect(s, (struct sockaddr *)&a, sizeof a) != -1) {
      ssize_t r = recv(s, data, 99, 0); if (r > 0) data[r] = 0; }
    close(s); }
  $WALK
EOF
case_ listen_accept_recv FALSE-FREE --memtrack --model-input <<EOF
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <netinet/in.h>
#include <sys/socket.h>
int main(void) { char *data = malloc(100); if (!data) return 1; data[0] = 0;
  int l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP), c = -1;
  if (l != -1) { struct sockaddr_in a; memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_addr.s_addr = INADDR_ANY; a.sin_port = htons(27015);
    if (bind(l, (struct sockaddr *)&a, sizeof a) != -1 && listen(l, 5) != -1 &&
        (c = accept(l, NULL, NULL)) != -1) {
      ssize_t r = recv(c, data, 99, 0); if (r > 0) data[r] = 0; }
    if (c != -1) close(c); close(l); }
  $WALK
EOF
case_ fscanf_int FALSE --check-overflow --model-input <<'EOF'
#include <stdio.h>
int main(void) { int data = 0; fscanf(stdin, "%d", &data);
  int r = data + 1; printf("%d\n", r); return 0; }
EOF
case_ fread_bytes FALSE-DEREF --memtrack --model-input <<'EOF'
#include <stdio.h>
#include <stdlib.h>
int main(void) { unsigned char b[2] = {0, 0}; int *p = malloc(4 * sizeof(int));
  if (!p) return 1; fread(b, 1, 2, stdin);
  if (b[0] == 'k' && b[1] == 9) p[4] = 1;
  free(p); return 0; }
EOF

echo ""
echo "============================================================"
echo "Results: $PASSED passed, $FAILED failed"
echo "============================================================"
[ $FAILED -eq 0 ]
