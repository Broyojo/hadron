#!/usr/bin/env python3
"""Splits a wheel-log.exe log (run with the hid option, under usbredir-ptp.py's touchpad) into
gestures and summarises each: WM_MOUSEWHEEL messages while the fingers were down and after they
lifted (inertia), their deltas, intervals, and what a program counting delta / 120 per message
(Teardown) and one adding up (Unity) make of them.
A gesture starts at the first touchpad report with contacts and ends at the next one after a
report without contacts; reports are 05, 5 x 9 contact bytes, scan time, contact count, button.
Usage: wheel-summary.py [--shorten OUT] LOG [LABEL...]   (labels name the gestures in order)
--shorten also writes the log to OUT with each touchpad report cut down to its contact count."""
import re
import sys

args = sys.argv[1:]
shorten = None
if args[:1] == ['--shorten']:
    shorten, args = args[1], args[2:]
lines = open(args[0], encoding='utf-8', errors='replace').read().splitlines()
labels = args[1:]
out = open(shorten, 'w') if shorten else None
gestures = []          # dicts: down, up, msgs [(t, delta, axis)]
touching = False
for line in lines:
    m = re.match(r'\s*([\d.]+) ms raw hid \d+ report\(s\) of \d+ bytes: (.*)', line)
    c = re.match(r'\s*([\d.]+) ms raw hid, contacts (\d+)', line)    # a log shortened by --shorten
    if m or c:
        if m:
            t, data = float(m.group(1)), bytes.fromhex(m.group(2).replace(' ', ''))
            count = data[48] if len(data) > 48 else 0
        else:
            t, count = float(c.group(1)), int(c.group(2))
        if shorten:
            out.write('%9.1f ms raw hid, contacts %d\n' % (t, count))
        if count and not touching:
            gestures.append({'down': t, 'up': None, 'msgs': [], 'raw': []})
            touching = True
        elif not count and touching:
            gestures[-1]['up'] = t
            touching = False
        continue
    if shorten:
        out.write(line + '\n')
    m = re.match(r'\s*([\d.]+) ms (vertical|horizontal) delta (-?\d+)', line)
    if m and gestures:
        gestures[-1]['msgs'].append((float(m.group(1)), int(m.group(3)), m.group(2)))
    m = re.match(r'\s*([\d.]+) ms raw (vertical|horizontal) delta (-?\d+)', line)
    if m and gestures:
        gestures[-1]['raw'].append((float(m.group(1)), int(m.group(3)), m.group(2)))

print('| # | gesture | messages (down + after lift) | deltas | sum | notches added up | delta/120 per message | '
      'interval ms (median) | last message after lift ms | raw input wheel |')
print('|---|---|---|---|---|---|---|---|---|---|')
for i, g in enumerate(gestures):
    msgs = g['msgs']
    up = g['up'] if g['up'] is not None else float('inf')
    during = [m for m in msgs if m[0] <= up + 0.5]
    after = [m for m in msgs if m[0] > up + 0.5]
    deltas = [d for _, d, _ in msgs]
    total = sum(deltas)
    per = sum(int(d / 120) for d in deltas)
    gaps = sorted(b[0] - a[0] for a, b in zip(msgs, msgs[1:]))
    med = gaps[len(gaps) // 2] if gaps else 0
    if len(deltas) > 14:
        shown = ' '.join(map(str, deltas[:8])) + ' ... ' + ' '.join(map(str, deltas[-4:]))
    else:
        shown = ' '.join(map(str, deltas))
    tail = (msgs[-1][0] - up) if msgs and g['up'] is not None else 0
    raw = g['raw']
    print('| %d | %s | %d (%d + %d) | %s | %d | %.2f | %d | %.1f | %.0f | %d msgs, sum %d |' % (
        i + 1, labels[i] if i < len(labels) else '', len(msgs), len(during), len(after), shown or '-', total,
        total / 120, per, med, tail, len(raw), sum(d for _, d, _ in raw)))
