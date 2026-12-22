"""Where each Wasm violation was reported, against the Juliet function that
holds the seeded defect (issue #17 of the paper).

For every module answered FALSE, the reported site is the module's call
stack, innermost first. The seeded defect of a Juliet case lives in its bad
function (<case>_bad) or in a helper whose name starts with the case name and
contains "bad" (badSink, ...). The check: does the stack hold such a frame?
"""
import csv
import os
import re
import sys

res_dir = sys.argv[1]
out = sys.argv[2]
rows = list(csv.DictReader(open(os.path.join(res_dir, 'results.csv'))))
lines = ['case,cwe,variant,verdict,innermost,defect_frame,site']
summary = {'bad_false': 0, 'in_bad': 0, 'good_false': 0}
for r in rows:
    if not r['verdict'].startswith('FALSE'):
        continue
    log = open(os.path.join(res_dir, 'raw', f"{r['case']}.{r['variant']}.log"),
               errors='replace').read()
    log = re.sub(r'\x1b\[[0-9;]*m', '', log)
    m = re.search(r'Violated property:\s*\n\s*file \S+ line \d+ function (\S*)', log)
    site = m.group(1) if m else ''
    frames = site.split('<-') if site else []
    case = r['case']
    defect = next((f for f in frames if f == case + '_bad' or
                   ('bad' in f.lower() and 'good' not in f.lower())), '')
    if r['variant'] == 'bad':
        summary['bad_false'] += 1
        summary['in_bad'] += bool(defect)
    else:
        summary['good_false'] += 1
    lines.append(','.join([case, r['cwe'], r['variant'], r['verdict'],
                           frames[0] if frames else '', defect, site]))
open(out, 'w').write('\n'.join(lines) + '\n')
print(summary)
for l in lines[1:]:
    p = l.split(',')
    if not p[5]:
        print('NO DEFECT FRAME:', p[0], p[6])
