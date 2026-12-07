#!/usr/bin/env python3
"""Watch the game's unnamed variables while monkey_probe plays, and summarise
when each one changes.

The decompilation still has globals that nobody could name from the code
alone (g_unk0x..., m_unk0x...). This runs monkey_probe (random menus and
races, see tools/monkey.py) with the value watch on and reports, for every
watched variable: how often it changed, the values it took, and in which
frontend modes, race states, game modes, menus and keys it changed.

    tools/value_watch.py --probe build/linux/tests/monkey_probe --data ~/cmr2game \\
        --seeds 1-8 --frames 20000 --output build/watch

By default every g_unk/m_unk variable of the probe is watched; --match takes
a regular expression over the (demangled) names instead. Use a build without
the sanitizers: their redzones make the symbol sizes too large.
"""
import argparse
import collections
import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

MODES = {0: 'frontend', 1: 'loading', 2: 'menus2', 3: 'race'}


def seeds(text):
    out = []
    for part in text.split(','):
        a, _, b = part.partition('-')
        out += range(int(a), int(b or a) + 1)
    return out


def symbols(probe, pattern):
    nm = subprocess.run(['nm', '-S', '-C', probe], capture_output=True, text=True, check=True).stdout
    found, anchor = [], None
    for line in nm.splitlines():
        parts = line.split(None, 3)
        if len(parts) != 4 or parts[2] not in 'bBdD':
            continue
        address, size, _, name = parts
        if name == 'g_frame':
            anchor = (name, address, size)
        elif re.search(pattern, name):
            found.append((name.replace(' ', ''), address, size))
    if not anchor:
        sys.exit('value_watch: the probe has no g_frame symbol (is it monkey_probe?)')
    return found, anchor


def run(args, listfile, seed):
    out = Path(args.output) / f'seed{seed}.tsv'
    with tempfile.TemporaryDirectory() as home:
        env = dict(os.environ, XDG_DATA_HOME=home, SDL_VIDEODRIVER='dummy', SDL_AUDIODRIVER='dummy',
                   OPENCMR2_HEADLESS='1', MONKEY_WATCH=str(listfile), MONKEY_WATCH_LOG=str(out))
        r = subprocess.run([args.probe, args.data, str(seed), str(args.frames)], env=env,
                           capture_output=True, text=True, timeout=args.timeout)
    (Path(args.output) / f'seed{seed}.log').write_text(r.stderr)
    return seed, r.returncode, out


def show(hexvalue):
    """A changed run as the log writes it (most significant byte first): as
    text when it reads as text, otherwise as hex."""
    data = bytes.fromhex(hexvalue)[::-1]
    text = data.rstrip(b'\0')
    if len(text) >= 4 and all(32 <= c < 127 or c == 0 for c in text):
        return repr(text.replace(b'\0', b'|').decode())
    return '0x' + hexvalue.lstrip('0') if hexvalue.strip('0') else '0'


def summarise(paths, names):
    stats = {n: collections.defaultdict(collections.Counter) for n in names}
    for path in paths:
        if not path.exists():
            continue
        with open(path) as f:
            header = f.readline().rstrip('\n').split('\t')
            for line in f:
                row = dict(zip(header, line.rstrip('\n').split('\t')))
                s = stats.setdefault(row['name'], collections.defaultdict(collections.Counter))
                s['changes'][''] += 1
                s['offset'][row['offset']] += 1
                s['value'][f"+{row['offset']}={show(row['new'])}"] += 1
                s['where'][row['where']] += 1
                s['mode'][MODES.get(int(row['mode']), row['mode'])] += 1
                if row['mode'] == '3':
                    s['race state'][row['state']] += 1
                s['game mode'][row['game_mode']] += 1
                s['menu'][row['menu']] += 1
                if row['pause'] == '1':
                    s['pause'][''] += 1
                if row['key'] != '0':
                    s['key'][row['key']] += 1
    lines = []
    for name in sorted(stats, key=lambda n: -stats[n]['changes']['']):
        s = stats[name]
        n = s['changes']['']
        lines.append(f'## {name}: {n} changes' if n else f'## {name}: never changed')
        for key in ['where', 'mode', 'race state', 'game mode', 'menu', 'key', 'offset', 'value']:
            if s[key]:
                top = ', '.join(f'{k} x{c}' if k else f'x{c}' for k, c in s[key].most_common(12))
                more = f' (+{len(s[key]) - 12} more)' if len(s[key]) > 12 else ''
                lines.append(f'   {key}: {top}{more}')
        if s['pause']:
            lines.append(f"   with the pause menu open: {s['pause']['']}")
    return '\n'.join(lines) + '\n'


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--probe', required=True)
    ap.add_argument('--data', required=True)
    ap.add_argument('--output', required=True)
    ap.add_argument('--seeds', default='1-8')
    ap.add_argument('--frames', type=int, default=20000)
    ap.add_argument('--jobs', type=int, default=os.cpu_count() // 2 or 1)
    ap.add_argument('--timeout', type=int, default=1800)
    ap.add_argument('--match', default=r'\b[gm]_p?[uU]nk0x[0-9a-fA-F]+')
    args = ap.parse_args()

    Path(args.output).mkdir(parents=True, exist_ok=True)
    found, anchor = symbols(args.probe, args.match)
    listfile = Path(args.output) / 'watch.txt'
    listfile.write_text(''.join(f'{n} {a} {s}\n' for n, a, s in found + [anchor]))
    print(f'watching {len(found)} variables over seeds {args.seeds}')
    with ThreadPoolExecutor(args.jobs) as pool:
        results = list(pool.map(lambda s: run(args, listfile, s), seeds(args.seeds)))
    for seed, code, _ in results:
        if code != 0:
            print(f'seed {seed} exited with {code} (see seed{seed}.log)')
    report = summarise([out for _, _, out in results], [n for n, _, _ in found])
    (Path(args.output) / 'report.txt').write_text(report)
    print(f'report: {Path(args.output) / "report.txt"}')


if __name__ == '__main__':
    main()
