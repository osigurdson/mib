<h1 align="center">
<picture>
<source media="(prefers-color-scheme: dark)" srcset="docs/brand/wordmark-dark.svg">
<img src="docs/brand/wordmark-light.svg" alt="mib:  Markdown under a mebibyte" width="360">
</picture>
</h1>

A Vim-inspired Markdown scratchpad with inline images for Linux (Wayland). The stripped x86_64 binary is about 256 KiB, with no Electron or WebView dependencies.

## Nine pages, no file management
With mib, there are no files to manage, just nine scratch pages that you switch between as needed. 

Why nine? mib's focus is on working notes, not building an archive. This is more than enough to manage a few threads (e.g. meeting notes, screen captures and notes on a bug you are working on, preliminary ideas on how to improve things, etc.). Anything more permanent usually lands in a git repo or wiki anyway.

<img src="docs/demo.svg" width="640" alt="mib in use: typing a Markdown task with bold text, pasting a latency graph screenshot, then opening the page list and switching to the Standup page">

## Optional OCR and integrated image search
If Tesseract is available on your machine, mib will OCR the text in the images that you paste in. Any search terms found in the images are highlighted as shown below. Set `MIB_OCR=0` to turn it off.

<img src="docs/demo-ocr.svg" width="640" alt="mib searching for invoice: the search steps through two matches in a release checklist, then into a pasted screenshot of a monitoring dashboard, where it highlights POST /invoice in the graph legend">

## Themes
Despite its small size, mib has dark / light modes and even a few built in themes (mib - default, tokyonight, catppuccin, kanagawa and everforest).  

## Languages
To save memory, mib draws text from a small built-in font rather than system font libraries.
It covers most European languages (Latin, Greek and Cyrillic scripts). If you need another
language, [open an issue](https://github.com/osigurdson/mib/issues) and I'm happy to add it.
I only know English, so please also let me know if anything looks off in your language.

## Efficiency

One fully used logical CPU equals 1,000 millicores. These are median CPU usage
figures for mib’s main thread across three [benchmark runs](#development) on
one Linux machine with OCR disabled. Results vary by hardware and workload.

| Activity | Millicores |
| --- | ---: |
| Idle, focused or in the background | 0 |
| Typing | 8 |
| Scrolling through text | 25 |
| Scrolling through image-heavy notes | 116 |

## Install

On Linux (x86_64, Wayland, glibc 2.39 or newer):

```sh
curl -fsSL https://osigurdson.github.io/mib/install.sh | sh
```

This installs the latest release to `~/.local` after checking its checksum; run it again to
upgrade. The [download page](https://osigurdson.github.io/mib/) has the release files and
how to check where they came from, or you can
[build from source](#build-and-run-linux-wayland). `mib --version` shows the release and
commit you're running.

## Build and run (Linux, Wayland)

mib runs in a Wayland session (GNOME, KDE Plasma, Hyprland, Sway and so on). There is no
X11 support.

You need a C compiler, Make, pkg-config, Python 3, and the Wayland, libxkbcommon and
wayland-protocols development packages:

| Distro | Packages |
|---|---|
| Arch | `base-devel python wayland libxkbcommon wayland-protocols` |
| Fedora | `gcc make pkgconf-pkg-config python3 wayland-devel libxkbcommon-devel wayland-protocols-devel` |
| Debian, Ubuntu | `build-essential pkg-config python3 libwayland-dev libxkbcommon-dev wayland-protocols` |

To read text in screenshots so search can find it, also install Tesseract and its English
data. It's optional, and everything else works without it.

| Distro | Packages |
|---|---|
| Arch | `tesseract tesseract-data-eng` |
| Fedora | `tesseract tesseract-langpack-eng` |
| Debian, Ubuntu | `tesseract-ocr` |

Build and run:

```sh
make
./.build/linux/mib
```

Install to `~/.local/bin/mib`, with a **mib** launcher entry and icon:

```sh
make install
```

Make sure `~/.local/bin` is on your `PATH`. Run `make install` again to update; your pages
and settings are kept.
`PREFIX` (default `~/.local`) changes where it goes, and `DESTDIR` adds a staging root for
packaging. `make clean` removes the build.

The Linux executable uses size optimization, link-time optimization and packed
relative relocations. It builds `src/render.c` with `-O1 -ftree-vectorize` so GCC can
vectorize the background fill. Use `make -B MIB_RENDER_FLAGS=` to build it with
the same flags as the rest of the editor.
It omits most runtime unwind tables, which can limit
backtraces. For a toolchain without these features or for easier debugging,
run `make -B MIB_SIZE_FLAGS=` to rebuild with the standard flags.

There is also an experimental Windows build; see
[Appendix: Windows (experimental)](#appendix-windows-experimental).

For C editing in Neovim or another editor using clangd, generate the compilation database:

```sh
make compile-commands
```

This prepares the generated headers and writes `compile_commands.json` with the include
paths and platform flags clangd needs. Restart the editor after running it. The database
is local and gitignored; regenerate it after `make clean` or changes to build flags.

## Using mib

Run `mib`. It opens on the page you were last using, in normal mode.

- `Alt+1` to `Alt+9` switch pages, and `Alt+0` or `:ls` lists them.
- Editing is Vim-style: normal, insert and visual modes, motions, operators, text
  objects, counts, registers, search and `:s`.
- Paste a screenshot or drop an image file to add it to the page.
- `:w` or `Ctrl+S` saves, and `:q` closes; mib won't close with unsaved changes.
- `:help` opens a short help page; `Esc` goes back. `:set view=source`, `normal` or `reading` changes how
  Markdown is shown, and `:colorscheme` picks from five color schemes, each with light and
  dark backgrounds.

The [key reference](docs/keys.md) lists every key and command.

## File Organization

Your notes live in `~/Documents/mib` (`~/mib` if there is no Documents folder), or in
`$MIB_DIR` if you set it:

```
~/Documents/mib/
├── 1/
│   ├── page.md                                  page 1, as plain Markdown
│   └── assets/
│       ├── 20261030-142211-a1b2c3d4.png        a screenshot
│       ├── 20261030-142211-a1b2c3d4.png.txt    its text, read by OCR
│       └── 20261030-142211-a1b2c3d4.png.tsv    word positions, for highlighting
├── 2/
…
└── 9/
```

A page's folder appears the first time you open that page. On Linux, mib makes the folders
private (`0700`) and new files private (`0600`).

You can grep the folder, edit a `page.md` in another editor, or keep it all in git. If you
edit a page elsewhere, mib reloads it when you switch back, as long as you have no unsaved
typing in it. `:Ex` opens the page's folder in your file manager.

Settings (color scheme, view, font size, window size, line numbers) are kept in
`~/.config/mib/config`, and the last page and cursor positions in `~/.local/state/mib`.

## How it differs from Vim

mib isn't meant to replace Vim or Neovim, but the keys and flow should feel the same:
motions, counts, operators, text objects, visual mode, `.` repeat, marks, named registers,
`/` search and `:s` all work. The main differences:

- `y`, `d` and `p` use the system clipboard, like `clipboard=unnamedplus`. Named registers
  work as in Vim.
- `Ctrl+V` pastes instead of starting block visual mode, which mib doesn't have.
- Macros, `Ctrl-A`/`Ctrl-X`, insert-mode counts, `:g`, `:sort`, `:m`, `:t` and `:normal`
  aren't implemented.
- `:s` supports a small, Vim-like subset of regular expressions, so unusual patterns may
  behave differently.
- There's no vimrc or plugins.

## Development

```sh
make test          # unit and integration tests
make format        # apply .clang-format (make format-check to check)
make windows       # check the Windows build still compiles
make test-windows  # run the Windows tests under Wine
make demo          # re-record the README demos from the real editor (script in tools/demo.py)
make memory        # report idle PSS and display buffer sizes (needs a Wayland session)
make page-preview  # build .build/linux/tools/page-preview, which renders a page to a PPM
```

`make memory` reports total proportional memory (PSS), including mib's share of
the display buffers. It also shows the full size of those mappings. The default
1 MiB check applies to memory outside the display buffers because window size
and scaling vary. Use `python3 tools/measure-memory.py --max-pss N` to check
total PSS against a limit of N KiB instead.

Optional checks drive the real app in a private headless Mutter session and leave your
desktop and clipboard alone. They need Mutter, `dbus-run-session` and PyGObject, plus Vim
for the parity check:

```sh
make test-linux-e2e  # real keyboard and clipboard input, large notes, undo/redo
make vim-compare     # type each case in tests/vim-compare.toml into mib and Vim, compare
make power           # three runs of the Linux power benchmark, OCR disabled
```

`make power` measures a compositor-only baseline, startup through the first buffer
commit, focused idle, typing 50 characters, 200 downward motions on text and
image-heavy pages, and background idle while a second mib window has focus.
It uses temporary notes and a 1280×800 virtual display. The two-second settling
period excludes the startup cursor animation from idle measurements.

Compare the median and range across runs on the same machine. One fully busy
logical CPU is 100% or 1,000 millicores. For example, 20 millicores means the
mib main thread used 20 ms of CPU time per second. Active phases also report
CPU milliseconds per key sent. Scheduler runs include preemptions. Wayland
tracing counts surface commits and adds some overhead.

For power measurements, unplug, keep display brightness fixed and minimize
other activity. Run `make power ARGS="--seconds 60 --cycles 12 --samples 3"`.
`--seconds` sets each idle interval. Each cycle adds five seconds of typing
and five seconds to each scrolling phase. Scrolling reverses every 200 keys.

- `BAT0_gauge_mW` averages whole-machine discharge readings once per second
  after a five-second settling period. At least five samples are required.
- `BAT0_mW` uses the decrease in battery energy over at least 60 seconds.
  Readable Intel RAPL counters give package power in `package-0_mW`.
- `_vs_baseline_mW` compares focused idle with the compositor alone.
  Typing and text scrolling use focused idle as their reference. Image scrolling
  uses the preceding background phase with the image window focused and idle.

These differences include input generation, compositor work and unrelated
system activity. Small or negative differences can reflect noise. Compare
them with the spread across runs before drawing conclusions.

GitHub Actions runs `make`, `make test` and `make format-check` on every push and pull
request (`.github/workflows/ci.yml`). Windows isn't in CI yet; run `make test-windows`
locally after touching shared or Windows code.

To release, tag a commit on `main` and push the tag:

```sh
git tag -a v0.1.0 -m "mib 0.1.0"
git push origin v0.1.0
```

`.github/workflows/release.yml` then builds and tests that commit, creates the GitHub release
with checksums and attestations, and refreshes the download page (`site/`, built by
`tools/site.py`).

More detail:

- [Platforms and source layout](docs/platforms.md)
- [Windows build and Wine verification](docs/windows.md)
- [Font format and rasterizer](docs/font-format.md)
- [Color schemes](docs/colors.md)

## Credits and licenses

The bundled font is a subset of JetBrains Mono Nerd Font, under the SIL Open Font License
(`fonts/OFL.txt`, `fonts/NERD-FONTS-LICENSE.txt`). PNG and JPEG decoding uses
[stb](third_party/stb). The color schemes are adapted from Tokyo Night, Catppuccin,
Kanagawa and Everforest; their licenses are in [third_party/](third_party). Release
tarballs carry these licenses in `licenses/`.

## License

MIT. See [LICENSE](LICENSE).

## Appendix: Windows (experimental)

The Windows version uses the same editor with a native Win32 window. It builds and passes
its tests under Wine, but hasn't been tried on a real Windows machine yet. Windows 10
version 1703 or newer is the target.

To cross-build `mib.exe` from Linux, you need CMake, Ninja, Zig and Python 3 (Wine to run
it there):

```sh
make windows       # writes .build/windows/mib.exe
make run-windows   # build, then open it under Wine
```

Copy `.build/windows/mib.exe` to a Windows machine and run it; it needs no other files.
[docs/windows.md](docs/windows.md) has the details and what has been verified.
