#!/usr/bin/env python3
# Headphone corrections for the voicing EQ's preset list (#1440).
#
#   python tools/gen-eq-corrections.py                 -> resources/eq/corrections.bin
#   python tools/gen-eq-corrections.py --autoeq DIR    from a checkout already there
#
# The source is AutoEq (github.com/jaakkopasanen/AutoEq, MIT licence), at the
# commit pinned below: the parametric correction it computes for each
# headphone, one per model, the one its results/README.md recommends. Without
# --autoeq the script fetches that commit's results alone.
#
# Ranking: the models measured by the most labs first (results/INDEX.md), then
# those in its preference ranking (results/RANKING.md), then by name. The
# models named in tools/eq-corrections-forced.txt go in whatever their rank.
# As many as fit in LIMIT bytes.
#
# Every figure kept as the source writes it: the frequency in whole hertz, the
# gain and the preamp in tenths of a decibel, Q in hundredths. Stored column
# by column, then compressed with zlib (src/mp_audio/EqCorrections.h reads it):
#
#   "MPEQ" u8 version, u32 size unpacked, then zlib of:
#   u16 brands, u16 entries
#   brands     sorted; each: u8 bytes shared with the one before, u8 bytes
#              after them, the bytes (UTF-8)
#   columns    each u32 length then its bytes, in this order:
#     kind     per entry: 0 headphones
#     brand    per entry: steps to its brand from the entry before's (0 or 1)
#     share    per entry: bytes of the model name shared with the one before
#              of the same brand
#     len      per entry: bytes after them
#     filters  per entry: its number of filters
#     preamp   per entry: minus the preamp, in tenths of a decibel
#     text     the names' new bytes, one after the other
#     type     per filter: 0 peak, 1 low shelf, 2 high shelf; in each entry
#              the low shelf, the peaks from the lowest, the high shelf
#     hz lo, hz hi          per filter: u16 hertz, its two bytes apart; a peak
#                           after another, the hertz above that one
#     gain lo, gain hi      per filter: i16 tenths of a decibel
#     q lo, q hi            per filter: u16 hundredths
#
# Speakers: none yet. spinorama publishes its measurements and EQs under
# CC BY-NC-SA 4.0; the App Store builds need its author's permission first.
import argparse
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from urllib.parse import unquote

AUTOEQ_URL = 'https://github.com/jaakkopasanen/AutoEq.git'
AUTOEQ_COMMIT = '7ae0f56d53074872b028649617a22bbb4232feb7'  # 2025-07-20

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'resources', 'eq', 'corrections.bin')
FORCED = os.path.join(ROOT, 'tools', 'eq-corrections-forced.txt')

LIMIT = 100 * 1024
VERSION = 1
KIND_HEADPHONES = 0
MAX_FILTERS = 32
TYPES = {'PK': 0, 'LSC': 1, 'HSC': 2}
# Where each type stands in an entry's list: the low shelf, the peaks from the
# lowest, the high shelf. The order changes nothing in the sound.
SPOT = {1: 0, 0: 1, 2: 2}

# Brands of more than one word. Any other brand is the name's first word, or
# its first two when the second is one of BRAND_WORDS.
BRAND_WORDS = {'Audio', 'Acoustics', 'Acoustic', 'HiFi', 'Hi-Fi', 'Ears', 'Electronics', 'Lab', 'Labs',
               'Technology'}
BRANDS = ['Dan Clark Audio', 'Bowers & Wilkins', 'Bang & Olufsen', 'Tansio Mirai', 'Unique Melody', 'Turtle Beach',
          'Custom Art', 'Queen of Audio', 'Alpha Omega', 'NF ACOUS', 'Master & Dynamic', 'Mark Levinson',
          'Anker Soundcore']


# ------------------------------------------------------------------ source

def fetch(dest):
    def run(*a):
        subprocess.run(['git', '-C', dest, *a], check=True)
    os.makedirs(dest, exist_ok=True)
    run('init', '-q')
    run('config', 'core.longpaths', 'true')
    run('config', 'core.sparseCheckout', 'true')
    run('remote', 'add', 'origin', AUTOEQ_URL)
    with open(os.path.join(dest, '.git', 'info', 'sparse-checkout'), 'w', newline='\n') as f:
        f.write('/LICENSE\n/results/*.md\n/results/**/*ParametricEQ.txt\n')
    run('fetch', '-q', '--depth', '1', '--filter=blob:none', 'origin', AUTOEQ_COMMIT)
    run('checkout', '-q', 'FETCH_HEAD')


def read(p):
    p = os.path.abspath(p)
    with open('\\\\?\\' + p if os.name == 'nt' else p, encoding='utf-8') as f:
        return f.read()


LINK = re.compile(r'^- \[(.+?)\]\(\./(.+?)\)(?: by .*)?$', re.M)
FILTER = re.compile(r'^Filter \d+: ON (\w+) Fc (\d+) Hz Gain (-?\d+(?:\.\d)?) dB Q (\d+(?:\.\d{1,2})?)$')
PREAMP = re.compile(r'^Preamp: (-?\d+(?:\.\d)?) dB$')


def tenths(s):
    return round(float(s) * 10)


def parse_eq(text, where):
    """The figures as written, in whole units of the source's precision."""
    preamp, filters = None, []
    for line in text.splitlines():
        line = line.strip()
        if not line:
            continue
        m = PREAMP.match(line)
        if m:
            preamp = tenths(m.group(1))
            continue
        m = FILTER.match(line)
        if not m or m.group(1) not in TYPES:
            sys.exit(f'{where}: a line this bundle cannot hold: {line}')
        filters.append((TYPES[m.group(1)], int(m.group(2)), tenths(m.group(3)), round(float(m.group(4)) * 100)))
    if preamp is None or not filters or len(filters) > MAX_FILTERS:
        sys.exit(f'{where}: no preamp, no filter or more than {MAX_FILTERS}')
    if not 0 <= -preamp <= 255:
        sys.exit(f'{where}: preamp out of range')
    for _, hz, g, q in filters:
        if not (0 < hz < 65536 and -32768 <= g < 32768 and 0 < q < 65536):
            sys.exit(f'{where}: a filter out of range')
    return preamp, filters


def split_brand(name):
    for b in sorted(BRANDS, key=len, reverse=True):
        if name.startswith(b + ' '):
            return b, name[len(b) + 1:]
    w = name.split(' ')
    if len(w) >= 3 and w[1] in BRAND_WORDS:
        return ' '.join(w[:2]), ' '.join(w[2:])
    if len(w) >= 2:
        return w[0], ' '.join(w[1:])
    return name, name


def models(src):
    readme = read(os.path.join(src, 'results', 'README.md'))
    index = read(os.path.join(src, 'results', 'INDEX.md'))
    ranking = read(os.path.join(src, 'results', 'RANKING.md'))
    labs = {}
    for m in LINK.finditer(index):
        labs[m.group(1)] = labs.get(m.group(1), 0) + 1
    ranked = {m.group(1) for m in re.finditer(r'^\| \[(.+?)\]\(', ranking, re.M)}
    out = []
    for m in LINK.finditer(readme):
        name, rel = m.group(1), unquote(m.group(2))
        f = os.path.join(src, 'results', *rel.split('/'), os.path.basename(rel) + ' ParametricEQ.txt')
        preamp, filters = parse_eq(read(f), f)
        brand, model = split_brand(name)
        out.append({'name': name, 'brand': brand, 'model': model, 'labs': labs.get(name, 1),
                    'ranked': name in ranked, 'preamp': preamp, 'filters': filters})
    return out


# ------------------------------------------------------------------ the bundle

def shared(a, b):
    n = 0
    while n < min(len(a), len(b), 255) and a[n] == b[n]:
        n += 1
    return n


def order(m):
    return m['brand'].casefold(), m['brand'], m['model'].casefold(), m['model']


def pack(entries):
    entries = sorted(entries, key=order)
    brands = []
    for m in entries:
        if not brands or brands[-1] != m['brand']:
            brands.append(m['brand'])
    if len(set(brands)) != len(brands):
        sys.exit('a brand sorted apart from itself')
    raw = bytearray(struct.pack('<HH', len(brands), len(entries)))
    prev = b''
    for b in brands:
        e = b.encode('utf-8')
        n = shared(prev, e)
        raw += bytes([n, len(e) - n]) + e[n:]
        prev = e
    names = ('kind', 'brand', 'share', 'len', 'filters', 'preamp', 'text', 'type', 'hz lo', 'hz hi', 'gain lo',
             'gain hi', 'q lo', 'q hi')
    cols = {k: bytearray() for k in names}
    prev, brand = b'', 0
    for m in entries:
        step = 1 if m['brand'] != brands[brand] else 0
        if step:
            brand += 1
            prev = b''
        cols['kind'].append(KIND_HEADPHONES)
        cols['brand'].append(step)
        e = m['model'].encode('utf-8')
        n = shared(prev, e)
        if len(e) - n > 255:
            sys.exit('name too long: ' + m['name'])
        cols['share'].append(n)
        cols['len'].append(len(e) - n)
        cols['text'] += e[n:]
        prev = e
        cols['filters'].append(len(m['filters']))
        cols['preamp'].append(-m['preamp'])
        peak = 0
        for t, hz, g, q in sorted(m['filters'], key=lambda f: (SPOT[f[0]], f[1])):
            cols['type'].append(t)
            if t == 0:
                hz, peak = hz - peak, hz
            for k, v, f in (('hz', hz, '<H'), ('gain', g, '<h'), ('q', q, '<H')):
                lo, hi = struct.pack(f, v)
                cols[k + ' lo'].append(lo)
                cols[k + ' hi'].append(hi)
    for k in names:
        raw += struct.pack('<I', len(cols[k])) + cols[k]
    return b'MPEQ' + struct.pack('<BI', VERSION, len(raw)) + zlib.compress(bytes(raw), 9)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--autoeq', help='an AutoEq checkout at the pinned commit')
    ap.add_argument('--out', default=OUT)
    ap.add_argument('--limit', type=int, default=LIMIT)
    args = ap.parse_args()

    tmp = None
    src = args.autoeq
    if src is None:
        tmp = tempfile.mkdtemp()
        src = os.path.join(tmp, 'autoeq')
        fetch(src)
    try:
        ms = models(src)
    finally:
        if tmp:
            shutil.rmtree(tmp, ignore_errors=True)

    with open(FORCED, encoding='utf-8') as f:
        forced = [l.strip() for l in f if l.strip() and not l.startswith('#')]
    missing = sorted(set(forced) - {m['name'] for m in ms})
    if missing:
        sys.exit('forced models not in the source: ' + ', '.join(missing))

    forced_set = set(forced)
    ms.sort(key=lambda m: (m['name'] not in forced_set, -m['labs'], not m['ranked'], m['name']))
    lo, hi = len(forced), len(ms)
    if len(pack(ms[:lo])) > args.limit:
        sys.exit('the forced models alone pass the limit')
    while lo < hi:
        mid = (lo + hi + 1) // 2
        if len(pack(ms[:mid])) <= args.limit:
            lo = mid
        else:
            hi = mid - 1
    data = pack(ms[:lo])
    os.makedirs(os.path.dirname(args.out), exist_ok=True)
    with open(args.out, 'wb') as f:
        f.write(data)
    chosen = ms[:lo]
    print(f'{len(chosen)} of {len(ms)} models, {len(data)} bytes ({len(data) / len(chosen):.1f} a model), '
          f'{sum(len(m["filters"]) for m in chosen)} filters, {len({m["brand"] for m in chosen})} brands; '
          f'the last in: {chosen[-1]["labs"]} lab(s)')


if __name__ == '__main__':
    main()
