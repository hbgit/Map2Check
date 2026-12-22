"""Deterministic Juliet WASM corpus: the 15 cases of the earlier validation plus
a fixed quota per CWE, drawn in sha1 order of the case name among the
single-file (_01) C testcases that read no socket, file or environment."""
import csv, hashlib, os, re, sys
root, old_csv, out = sys.argv[1:4]
excl = re.compile(r'socket|listen|connect|w32|environment|file|fopen|fscanf')
quota = {121: 3, 122: 4, 124: 1, 126: 1, 127: 2, 415: 5, 416: 5, 476: 5, 590: 5, 761: 5}
old = [r['case'] for r in csv.DictReader(open(old_csv))]
cands = {}
for dp, _, fs in os.walk(os.path.join(root, 'testcases')):
    for f in fs:
        m = re.match(r'CWE(\d+)_.*_01\.c$', f)
        if m and int(m.group(1)) in quota and not excl.search(f):
            cands.setdefault(int(m.group(1)), []).append(f[:-2])
rows = [(c, int(c[3:c.index('_')]), 'v15-validation') for c in old]
reserve = {}
for cwe, n in quota.items():
    pool = sorted((x for x in cands[cwe] if x not in old),
                  key=lambda x: hashlib.sha1(x.encode()).hexdigest())
    rows += [(c, cwe, 'sha1-quota') for c in pool[:n]]
    reserve[cwe] = pool[n:]
w = csv.writer(open(out, 'w'), lineterminator='\n')
w.writerow(['case', 'cwe', 'origin'])
w.writerows(rows)
csv.writer(open(out + '.reserve', 'w'), lineterminator='\n').writerows(
    (c, cwe) for cwe, l in reserve.items() for c in l)
print(len(rows), 'cases')
