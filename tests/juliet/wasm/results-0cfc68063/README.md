# Juliet WASM run, Map2Check `0cfc68063`

- **Corpus:** `../corpus-50.csv`, with 50 cases, each in its flawed (`bad`, `-DOMITGOOD`) and its fixed (`good`, `-DOMITBAD`) variant.
- **Harness:** `../run_wasm_juliet.sh`, run as `map2check --wasm --memtrack --smt-solver z3 --timeout 290`, killed at 330 s.
- **Environment:** `map2check-v9-eval`, 3 GB, 1 CPU.
- **Toolchain:** wasi-sdk 33, WABT 1.0.41.

Files:

- `results.csv`: one row per module, with the verdict classified by `tests/lib/verdict_classifier.sh`.
- `sites.csv`: for every module answered FALSE, the reported site.
  - The site is the module's call stack, innermost first.
  - It also gives the first frame that is the case's flawed function. This is the frame that holds the seeded defect; `../sites.py` derives it.

Summary:

- **Flawed variants:** 41/50 FALSE. Every reported stack contains the case's `_bad` function:
  - in 32 cases, `_bad` is the innermost frame;
  - in the other 9, the innermost frame is a libc routine called from it (`memchr`, `wcscpy`, ...) or Juliet's `printStructLine`.
- **The 9 flawed variants answered TRUE** are stack buffer overflows. The binary carries no bounds for stack objects.
- **Fixed variants:** 43/50 TRUE, none FALSE. The other 7 are UNKNOWN; those are the cases that read stdin.
