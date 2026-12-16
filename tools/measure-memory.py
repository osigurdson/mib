"""Measure real Wayland idle memory; fixtures and clipboard are isolated."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import zlib

root = Path(__file__).resolve().parent.parent
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--binary", type=Path, default=root / ".build/linux/mib")
parser.add_argument("--kind", choices=("page", "image"), default="page")
parser.add_argument("--samples", type=int, default=3)
parser.add_argument("--delay", type=float, help="seconds before sampling (page: 0.8, image: 2)")
parser.add_argument("--max-pss", type=int, help="optional exclusive total PSS limit in KiB")
args = parser.parse_args()
if args.delay is None:
    # Image paints during the 1 s cursor fade renew the 500 ms cache timeout.
    args.delay = 2.0 if args.kind == "image" else 0.8
if args.samples < 1 or args.delay <= 0:
    parser.error("samples and delay must be positive")

def chunk(kind, data):
    return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

def screenshot():
    # Standard-library PNG fixture: 2880x1800, a common HiDPI screenshot size.
    width, height = 2880, 1800
    compressor = zlib.compressobj()
    row = b"\0" + b"\x33\x66\xaa" * width
    encoded = b"".join(compressor.compress(row) for _ in range(height)) + compressor.flush()
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", encoded) + chunk(b"IEND", b""))

failed = False
with tempfile.TemporaryDirectory(prefix="mib-memory-") as directory:
    fixture = Path(directory)
    page = fixture / "notes/1"
    (page / "assets").mkdir(parents=True)
    (page / "page.md").write_text("![](assets/screenshot.png)\n" if args.kind == "image" else "")
    if args.kind == "image":
        (page / "assets/screenshot.png").write_bytes(screenshot())
    command = [str(args.binary.resolve())]
    # The notes folder, settings and remembered page all stay in the fixture.
    environment = dict(os.environ, MIB_OCR="0", MIB_DIR=str(fixture / "notes"),
                       XDG_CONFIG_HOME=str(fixture / "config"), XDG_STATE_HOME=str(fixture / "state"))
    for sample in range(args.samples):
        process = subprocess.Popen(command, stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, env=environment)
        try:
            time.sleep(args.delay)
            if process.poll() is not None:
                raise SystemExit(process.stderr.read().decode())
            fields = {}
            for name in ("smaps_rollup", "status"):
                for line in Path(f"/proc/{process.pid}/{name}").read_text().splitlines():
                    if ":" not in line:
                        continue
                    key, value = line.split(":", 1)
                    if value.strip().endswith("kB"):
                        fields[key] = int(value.split()[0])
            # The same pixels can be resident in mib and the compositor.
            # Report their full mapping size alongside their share of PSS.
            buffers = mapped = display_pss = 0
            display = False
            for line in Path(f"/proc/{process.pid}/smaps").read_text().splitlines():
                key, value = line.split(maxsplit=1)
                if not key.endswith(":"):
                    display = "/memfd:mib (deleted)" in value
                    buffers += display
                elif display and key == "Size:":
                    mapped += int(value.split()[0])
                elif display and key == "Pss:":
                    display_pss += int(value.split()[0])
            if not buffers:
                raise SystemExit("No display buffer found; try a longer --delay")
            private = fields["Private_Clean"] + fields["Private_Dirty"]
            print(f"{args.kind} run {sample + 1}: PSS {fields['Pss']} KiB; RSS {fields['Rss']} KiB; "
                  f"private {private} KiB; process RSS high-water {fields['VmHWM']} KiB")
            print(f"  {buffers} display buffer(s): {mapped} KiB mapped, {display_pss} KiB of total PSS")
            if args.max_pss is not None:
                failed |= fields["Pss"] >= args.max_pss
            elif fields["Pss"] - display_pss >= 1024:
                raise SystemExit("Non-display PSS reached the 1024 KiB limit")
        finally:
            if process.poll() is None:
                process.terminate()
                try:
                    process.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    process.kill()
                    process.wait()
            process.stderr.close()
if failed:
    raise SystemExit(f"PSS exceeded the < {args.max_pss} KiB idle target")
print("Total PSS includes mib’s share of display buffers. Compositor and OCR processes are separate.")
