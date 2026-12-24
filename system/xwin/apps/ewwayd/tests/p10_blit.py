"""Compare paired wlblit logs, with optional external power and memory readings."""
import argparse
import json
import re
import statistics
from pathlib import Path


def samples(path, mode):
    times = []
    for line in path.read_text().splitlines():
        if 'WL_BLIT ' not in line:
            continue
        row = dict(re.findall(r'(\w+)=([\w-]+)', line))
        if (row.get('mode') != mode or row.get('equal') != '1' or
                row.get('fine') != '1' or row.get('scratch') != '4194304' or
                row.get('sample') != str(len(times)) or
                (mode == 'g2d' and row.get('version') != '690')):
            raise ValueError('invalid or incomplete trial: ' + line)
        times.append(int(row['ns']))
    if len(times) != 32 or min(times) <= 0:
        raise ValueError('need 32 positive fine-clock samples')
    return {'median_ns': statistics.median(times), 'p95_ns': sorted(times)[30],
            'scratch_bytes': 4194304}


def counters(path):
    rows = re.findall(r'\bblit ok=(\d+) reject=(\d+) error=(\d+) cpu=(\d+)', path.read_text())
    if len(rows) != 1:
        raise ValueError('need one blit counter snapshot')
    return tuple(map(int, rows[0]))


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ['cpu', 'g2d', 'before', 'after']:
        parser.add_argument(name, type=Path)
    parser.add_argument('--mw', nargs=2, type=int, metavar=('CPU', 'G2D'))
    parser.add_argument('--rss-kib', nargs=2, type=int, metavar=('CPU', 'G2D'))
    args = parser.parse_args()
    cpu = samples(args.cpu, 'cpu')
    trial = samples(args.g2d, 'g2d')
    delta = [a-b for a, b in zip(counters(args.after), counters(args.before))]
    if delta != [32, 0, 0, 0]:
        parser.error('cannot attribute samples to GPU, blit counter delta ' + str(delta))
    for unit, pair in [('power_mw', args.mw), ('rss_kib', args.rss_kib)]:
        if pair is not None and min(pair) < 0:
            parser.error('negative measurement')
        cpu[unit], trial[unit] = pair or (None, None)
    diff = {k: trial[k]-v if v is not None else None for k, v in cpu.items()}
    print(json.dumps({'cpu': cpu, 'g2d': trial, 'difference': diff}, indent=2))
