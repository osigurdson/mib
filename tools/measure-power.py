#!/usr/bin/env python3
"""Measure mib in private headless Mutter. Energy readings include other processes."""
import argparse
from collections import defaultdict
from contextlib import contextmanager
from pathlib import Path
import re
import shutil
from statistics import mean, median
import subprocess
import sys
import tempfile
import time

from headless import desktop
from png_fixture import png_fixture


def energy():
    readings = {}
    for path in Path('/sys/class/powercap').glob('intel-rapl:[0-9]*'):
        try:
            name = (path / 'name').read_text().strip()
            if name.startswith('package-'):
                readings[name] = (int((path / 'energy_uj').read_text()),
                                  int((path / 'max_energy_range_uj').read_text()))
        except (OSError, ValueError):
            continue
    for path in Path('/sys/class/power_supply').glob('BAT*'):
        try:
            if (path / 'status').read_text().strip() == 'Discharging':
                readings[path.name] = (int((path / 'energy_now').read_text()), None)
        except (OSError, ValueError):
            continue
    return readings


def battery_mw():
    readings = {}
    for path in Path('/sys/class/power_supply').glob('BAT*'):
        try:
            if (path / 'status').read_text().strip() == 'Discharging':
                readings[path.name] = int((path / 'power_now').read_text()) / 1000
        except (OSError, ValueError):
            continue
    return readings


def counters(app, log, launched):
    if app.poll() is not None:
        raise RuntimeError('mib exited early: ' + log.read_text(errors='replace')[-500:])
    cpu, _, runs = map(int, Path(f'/proc/{app.pid}/schedstat').read_text().split())
    commits = len(re.findall(rb'wl_surface[^\n]*\.commit\(', log.read_bytes()))
    return cpu / 1e6, runs, commits


@contextmanager
def measure(results, name, client=None, startup=False, actions=0, reference=None):
    before = (0, 0, 0) if startup or not client else counters(*client)
    initial = {} if startup else energy()
    start = client[2] if startup else time.monotonic()
    samples = []

    def sample():
        # Give the battery gauge five seconds to respond to the workload.
        if time.monotonic() - start >= 5 + len(samples):
            samples.append(battery_mw())

    yield sample
    elapsed = time.monotonic() - start
    final = energy() if initial else {}
    row = {'seconds': elapsed}
    if client:
        cpu, runs, commits = (b - a for a, b in zip(before, counters(*client)))
        row.update(cpu_ms=cpu, core_pct=cpu / (10 * elapsed),
                   millicores=cpu / elapsed, runs_s=runs / elapsed,
                   commits=commits)
        if actions:
            row['cpu_ms_per_key'] = cpu / actions
    if len(samples) >= 5:
        for source in samples[0]:
            if all(source in sample for sample in samples):
                row[source + '_gauge_mW'] = mean(sample[source] for sample in samples)
    for source in sorted(initial.keys() & final.keys()):
        value, limit = initial[source]
        delta = final[source][0] - value
        if limit:
            joules = (delta % limit) / 1e6
        elif delta < 0 and elapsed >= 60:
            joules = -delta * .0036  # battery reports remaining micro-watt-hours
        else:
            continue
        row[source + '_J'] = joules
        row[source + '_mW'] = 1000 * joules / elapsed
    if reference:
        base = results[reference][-1]
        for key in list(row):
            if key.endswith('_mW') and key in base:
                row[key[:-3] + '_vs_' + reference + '_mW'] = row[key] - base[key]
    results[name].append(row)
    print(name, ' '.join(f'{k}={v:.3f}' for k, v in row.items()), flush=True)


def benchmark(args, root, results):
    with desktop(root) as (env, tap, _, _, wait_for):
        @contextmanager
        def launch(name, images=0):
            notes = root / name
            page = notes / '1'
            assets = page / 'assets'
            assets.mkdir(parents=True)
            note = page / 'page.md'
            lines = [f'line {i} example text\n' for i in range(10000)]
            for i in range(images):
                (assets / f'{i}.png').write_bytes(png_fixture(640, 320, i))
                lines[5*i+1] = f'![](assets/{i}.png)\n'
            note.write_text(''.join(lines))
            state = notes / 'state/mib'
            state.mkdir(parents=True)
            (state / 'positions').write_text(f'0 0 0 {note}\n')
            log = notes / 'client.log'
            settings = dict(env, MIB_DIR=str(notes), XDG_STATE_HOME=str(state.parent),
                            WAYLAND_DEBUG='client')
            with log.open('w') as output:
                launched = time.monotonic()
                app = subprocess.Popen([args.binary.resolve()], env=settings, stderr=output)
                try:
                    yield app, log, launched
                finally:
                    app.terminate()
                    try:
                        app.wait(3)
                    except subprocess.TimeoutExpired:
                        app.kill()
                        app.wait()

        def focus(client):
            wait_for(lambda: counters(*client)[2] >= 2 and
                     re.search(rb'wl_keyboard[^\n]*\.enter\(', client[1].read_bytes()),
                     'first buffer and keyboard focus')
            time.sleep(2)  # Let the one-second cursor beacon finish.

        def idle(name, client=None, reference=None):
            with measure(results, name, client, reference=reference) as sample:
                end = time.monotonic() + args.seconds
                while (remaining := end - time.monotonic()) > 0:
                    time.sleep(min(1, remaining))
                    sample()

        def drive(client, label, key, count, interval, reference='idle'):
            total = count * args.cycles
            label = f'{label}-{total}'
            with measure(results, label, client, actions=total, reference=reference) as sample:
                start = time.monotonic()
                for i in range(total):
                    # Reverse every 200 motions to stay in the image-heavy region.
                    tap(ord('k' if key == 'j' and (i // count) % 2 else key))
                    time.sleep(max(0, start + (i+1)*interval - time.monotonic()))
                    sample()
                time.sleep(.25)
            if not results[label][-1]['commits']:
                raise RuntimeError(f'No redraws during {label}')

        time.sleep(1)
        idle('baseline')
        with launch('text') as text:
            with measure(results, 'startup', text, startup=True):
                wait_for(lambda: counters(*text)[2] >= 2, 'first buffer')
            focus(text)
            idle('idle', text, 'baseline')
            tap(ord('i'))
            time.sleep(.2)
            drive(text, 'type', 'a', 50, .1)
            tap(0xff1b)
            time.sleep(.2)
            drive(text, 'scroll', 'j', 200, .025)
            with launch('images', images=40) as images:
                focus(images)
                idle('background', text)
                drive(images, 'images', 'j', 200, .025, 'background')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--binary', type=Path, default=Path('.build/linux/mib'))
    parser.add_argument('--seconds', type=float, default=10, help='seconds per idle phase')
    parser.add_argument('--cycles', type=int, default=1, help='five-second blocks per active phase')
    parser.add_argument('--samples', type=int, default=3)
    parser.add_argument('--isolated', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.seconds <= 0 or args.samples < 1 or args.cycles < 1:
        parser.error('seconds, cycles and samples must be positive')
    for tool in ['mutter', 'dbus-run-session']:
        if not shutil.which(tool):
            parser.error(f'missing dependency: {tool}')
    if not args.isolated:
        return subprocess.call(['dbus-run-session', '--', sys.executable, *sys.argv, '--isolated'])
    print('One logical core = 100% = 1000 millicores. Power includes all processes.')
    print('Energy counters:', ', '.join(energy()) or 'none', 'Battery gauges:', ', '.join(battery_mw()) or 'none')
    results = defaultdict(list)
    for i in range(args.samples):
        print(f'Run {i+1}/{args.samples}')
        with tempfile.TemporaryDirectory(prefix='mib-power-') as folder:
            benchmark(args, Path(folder), results)
    if args.samples > 1:
        print('Median [min,max] across all runs')
        for name, rows in results.items():
            print(name, end='')
            for key in rows[0]:
                if all(key in row for row in rows):
                    values = [row[key] for row in rows]
                    print(f' {key}={median(values):.3f}[{min(values):.3f},{max(values):.3f}]', end='')
            print()


if __name__ == '__main__':
    sys.exit(main())
