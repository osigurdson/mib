#!/usr/bin/env python3
"""Type Vim key sequences into the real mib binary and into Vim, then compare the saved files.

Each case in tests/vim-compare.toml starts mib on page 1 of a fresh notes folder, holding the
case's seed, inside a private headless Mutter session, types the keys, then saves with
<Esc><Esc>:wq<CR>. The same keys run in
Vim (`vim -u NONE -es` with options matching mib's conventions). Cases marked `status = "gap"`
are known differences; the run fails when a passing case regresses or a gap starts matching.

Test-only dependencies: Mutter, dbus-run-session, Python PyGObject (Gio) and Vim.
Nothing is sent to the user's desktop session.
"""
import argparse
import difflib
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import tomllib

from headless import desktop

ROOT = Path(__file__).resolve().parent.parent
# Vim settings that match mib's fixed behaviour: 4-space indents, kept indentation,
# smart-case search and single-space joins. textwidth=79 shows where Vim would hard-wrap,
# which mib never does.
VIM_SETUP = ['set nocompatible', 'set expandtab shiftwidth=4 tabstop=4 softtabstop=0 autoindent',
             'set ignorecase smartcase nojoinspaces textwidth=79 nrformats=bin,hex',
             'call cursor(1, 1)']
SPECIAL = {'Esc': 0xff1b, 'CR': 0xff0d, 'BS': 0xff08, 'Tab': 0xff09, 'Del': 0xffff,
           'Left': 0xff51, 'Up': 0xff52, 'Right': 0xff53, 'Down': 0xff54,
           'Home': 0xff50, 'End': 0xff57, 'lt': ord('<')}
TOKEN = re.compile(r'<(C-[a-z\[]|' + '|'.join(SPECIAL) + r')>|(.)', re.S)


def tokens(keys):
    """Split Vim key notation into ('ctrl', 'x'), ('special', 'Esc') or ('text', 'a')."""
    for match in TOKEN.finditer(keys):
        name, char = match.groups()
        if name and name.startswith('C-'):
            yield 'ctrl', name[2]
        elif name:
            yield 'special', name
        else:
            yield 'text', char


def vim_keys(keys):
    """Turn key notation into a double-quoted Vim string for :execute "normal! ..."."""
    out = []
    for kind, value in tokens(keys):
        if kind == 'ctrl':
            out.append('\\<C-%s>' % value)
        elif kind == 'special':
            out.append('<' if value == 'lt' else '\\<%s>' % value)
        else:
            out.append({'\\': '\\\\', '"': '\\"'}.get(value, value))
    return ''.join(out)


def run_vim(seed, keys, folder):
    path = folder / 'vim.txt'
    path.write_text(seed)
    command = ['vim', '-N', '-u', 'NONE', '-U', 'NONE', '-i', 'NONE', '-n', '-es']
    for line in VIM_SETUP + ['exe "normal! %s"' % vim_keys(keys), 'wq!']:
        command += ['-c', line]
    subprocess.run(command + [str(path)], timeout=10, stdin=subprocess.DEVNULL,
                   stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    return path.read_text()


def load_cases(path, only):
    data = tomllib.loads(path.read_text())
    seeds = data['seeds']
    cases = []
    for case in data['case']:
        unknown = set(case) - {'name', 'keys', 'vim_keys', 'seed', 'status', 'note'}
        if unknown or case.get('status', 'pass') not in ('pass', 'gap'):
            raise SystemExit(f'{path}: bad case {case!r}')
        if case.get('seed', 'default') not in seeds:
            raise SystemExit(f'{path}: case {case["name"]!r} uses unknown seed')
        if only and not any(re.search(pattern, case['name']) for pattern in only):
            continue
        cases.append(case)
    names = [case['name'] for case in data['case']]
    duplicates = {name for name in names if names.count(name) > 1}
    if duplicates:
        raise SystemExit(f'{path}: duplicate case names {sorted(duplicates)}')
    return seeds, cases


def diff(vim, mib):
    lines = difflib.unified_diff(vim.splitlines(keepends=True), mib.splitlines(keepends=True),
                                 'vim', 'mib', n=1)
    return ''.join('      ' + repr(line)[1:-1].replace('\\n', '') + '\n' for line in lines)


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--binary', type=Path, default=ROOT / '.build/linux/mib')
    parser.add_argument('--cases', type=Path, default=ROOT / 'tests/vim-compare.toml')
    parser.add_argument('--output', type=Path, default=ROOT / '.build/linux/vim-compare')
    parser.add_argument('--only', action='append', metavar='REGEX', help='Run cases whose name matches (repeatable)')
    parser.add_argument('--show', action='store_true', help='Print the diff for known gaps too')
    parser.add_argument('--vim', action='store_true', help="Only print Vim's result for each case (no mib)")
    parser.add_argument('--isolated', action='store_true', help=argparse.SUPPRESS)
    args = parser.parse_args()
    seeds, cases = load_cases(args.cases, args.only)
    if not cases:
        parser.error('no cases selected')
    if not shutil.which('vim'):
        parser.error('Test-only dependency missing: vim')
    args.output.mkdir(parents=True, exist_ok=True)
    if args.vim:
        for case in cases:
            folder = Path(tempfile.mkdtemp(prefix='vim-', dir=args.output))
            print(f'## {case["name"]}  {case["keys"]}')
            print(run_vim(seeds[case.get('seed', 'default')], case.get('vim_keys', case['keys']), folder), end='')
            shutil.rmtree(folder)
        return 0
    for tool in ('mutter', 'dbus-run-session'):
        if not shutil.which(tool):
            parser.error(f'Test-only dependency missing: {tool}')
    if not args.isolated:
        forwarded = sys.argv[1:] + ['--isolated']
        return subprocess.call(['dbus-run-session', '--', sys.executable, str(Path(__file__).resolve())] + forwarded)
    if not args.binary.exists():
        parser.error(f'{args.binary} does not exist; run make first')

    run_dir = Path(tempfile.mkdtemp(prefix='run-', dir=args.output))
    failures = []
    with desktop(run_dir) as (env, tap, keysym, pump, wait_for):
        def send(keys):
            for kind, value in tokens(keys):
                if kind == 'ctrl':
                    keysym(0xffe3, True)
                    tap(ord(value))
                    keysym(0xffe3, False)
                    pump(.02)
                elif kind == 'special':
                    tap(SPECIAL[value])
                else:
                    cp = ord(value)
                    tap(cp if cp < 256 else cp | 0x01000000)
            pump(.04)

        counts = {'PASS': 0, 'GAP': 0, 'FAIL': 0, 'FIXED': 0, 'ERROR': 0}
        for case in cases:
            seed = seeds[case.get('seed', 'default')]
            folder = Path(tempfile.mkdtemp(prefix='case-', dir=run_dir))
            # Each case is page 1 of its own notes folder. A remembered position at the top
            # starts the cursor where Vim's starts, instead of at the end of a new page.
            note = folder / '1' / 'page.md'
            note.parent.mkdir()
            note.write_text(seed)
            state = run_dir / 'state' / 'mib'
            state.mkdir(parents=True, exist_ok=True)
            (state / 'positions').write_text(f'0 0 0 {note.resolve()}\n')
            (state / 'page').write_text('1\n')
            log_path = folder / 'client.log'
            error = None
            with log_path.open('w') as log:
                app = subprocess.Popen([str(args.binary.resolve())],
                                       env=dict(env, WAYLAND_DEBUG='client', MIB_DIR=str(folder)),
                                       stdout=log, stderr=log)
                try:
                    def focused():
                        if app.poll() is not None:
                            raise RuntimeError(f'mib exited early; see {log_path}')
                        return re.search(r'wl_keyboard[^\n]*\.enter\(', log_path.read_text(errors='replace'))
                    wait_for(focused, 'mib keyboard focus')
                    pump(.05)
                    send(case['keys'])
                    send('<Esc><Esc>:wq<CR>')
                    wait_for(lambda: app.poll() is not None, 'mib to save and quit', 4)
                    if app.returncode:
                        error = f'mib exited {app.returncode}; see {log_path}'
                except Exception as exception:
                    error = str(exception)
                finally:
                    if app.poll() is None:
                        app.kill()
                        app.wait()
            mib = note.read_text()
            vim = run_vim(seed, case.get('vim_keys', case['keys']), folder)
            gap = case.get('status') == 'gap'
            if error:
                result = 'ERROR'
            elif mib == vim:
                result = 'FIXED' if gap else 'PASS'
            else:
                result = 'GAP' if gap else 'FAIL'
            counts[result] += 1
            label = f'{result:5} {case["name"]}  {case["keys"]}'
            if result in ('FAIL', 'ERROR', 'FIXED'):
                failures.append(case['name'])
            print(label, flush=True)
            if error:
                print('      ' + error)
            if result == 'FAIL' or (result == 'GAP' and args.show):
                print(diff(vim, mib), end='')
            if result == 'FIXED':
                print('      Now matches Vim: remove `status = "gap"` from this case.')
            if not error and result in ('PASS', 'FIXED'):
                shutil.rmtree(folder)
        print(', '.join(f'{n} {k.lower()}' for k, n in counts.items() if n))
    if failures:
        print(f'Failed: {", ".join(failures)}  (outputs kept in {run_dir})')
        return 1
    shutil.rmtree(run_dir, ignore_errors=True)
    return 0


if __name__ == '__main__':
    sys.exit(main())
