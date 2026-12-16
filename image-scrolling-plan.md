# Reduce image scrolling CPU use

Start with a bounded cache of display-sized images in the shared software renderer.
Prioritize efficiency over image quality and scrolling responsiveness. Keep
the idle behavior and memory budget. Test caching alone first so its effect
is measurable.
Consider a GPU implementation only if profiling still shows substantial rendering
cost after this experiment.

## Baseline

Run `make power ARGS="--samples 3 --seconds 15 --cycles 3"` before and after
each change on the same machine. Save both reports outside the working tree.
The benchmark drives a real Wayland client under private 1280×800 Mutter with
OCR disabled. One initial run gave the following main-thread measurements.

| Phase | Millicores | CPU ms per key sent | Surface commits |
| --- | ---: | ---: | ---: |
| Focused idle, 15 s | 0 | — | 0 |
| Background idle, 15 s | 0 | — | 0 |
| Typing, 150 keys | 18 | 1.84 | 150 |
| Text scrolling, 600 motions | 44 | 1.12 | 357 |
| Image scrolling, 600 motions | 393 | 9.99 | 357 |

One logical CPU equals 1,000 millicores. Aim for **under 100 millicores**
during image scrolling. Keep document motion comparable. For the cache-only
experiment, also keep frame counts comparable. Treat this as an experimental
target. Check medians and ranges.
Keep text and typing costs near baseline and both idle phases free of redraws.

Short battery readings were noisy enough to give negative differences.
For a secondary check, run `make power ARGS="--seconds 60 --cycles 12 --samples 3"`
on battery at fixed brightness. Compare whole-machine image scrolling power
with the preceding idle image window. Report uncertainty if the change falls
within normal variation. Avoid converting CPU percentages directly to watts.

## Where the work happens

In `src/render.c`, `draw_image` calls `media_pixels` in `src/media.c` for
every painted image. That reads the asset and decodes it. The renderer scales
using integer division, blends each visible pixel, draws overlays and frees
the decoded image. Repeated frames can therefore repeat all these steps.
Measure time in file loading, decoding, scaling and blending separately with
temporary instrumentation. Count decodes, cache hits, bytes held and evictions.
Remove instrumentation or disable it for final benchmark runs.

## Implementation order

1. Record baseline memory with `make memory` and
   `python3 tools/measure-memory.py --kind image`. Capture representative
   reference frames before editing. Include transparency, selection, OCR
   highlights, partial clipping and fractional scaling.
2. Cache the scaled pixels at the final physical width and height. Preserve
   existing nearest-neighbor sampling and clipping. Compute source row offsets
   once per row. Release decoded originals immediately after conversion.
   Copy opaque rows in framebuffer format with `memcpy`. Preserve alpha for
   translucent pixels and use the existing blend behavior against the current
   background. Draw selection, handles and highlights live.
3. Keep one bounded cache for the visible document. Start with a 4 MiB pixel
   budget and tune against measured memory and hit rates. A 640×320 image
   takes 800 KiB at four bytes per pixel. Check dimensions and multiplication
   before allocating. Fall back to the current drawing path on allocation
   failure or oversized images. Evict offscreen entries first.
4. Key entries by document, asset identity and revision, and final dimensions.
   Avoid retaining pointers into rebuilt media arrays. Detect replacement of
   files at the same path using the existing platform file abstractions where
   possible. Test edits, deletion, undo, page switches, help, resize, scale
   changes and shutdown. Ensure inactive pages cannot each retain a cache.
5. Release cached pixels after a short idle period. Start with a single
   deadline after the last image paint using `app_deadline` and existing work
   scheduling in `src/app.c`. Expiration must not request a repaint or start
   a repeating timer. Check actual resident memory after release on both
   platforms and measure the cost of resuming after a pause.

## Verification and decision

- Add rendering and lifecycle tests. Compare cached and uncached pixels,
  verify repeated frames avoid redecoding, and exercise eviction, oversized
  images, invalidation and cleanup under sanitizers.
- Follow AGENTS.md. Install immediately with `make install` and restart mib
  for manual review. Try real screenshots, rapid direction changes and
  switching between pages with identically named assets.
- After review, run `make test`, `make format`, `make format-check`,
  `make windows` and `make test-windows`. Run `make fuzz` if parser code
  changes. Check memory after idle against the existing 1 MiB non-display
  PSS limit. Record peak cache usage separately.
- Repeat the benchmarks. If the target is missed, profile the remaining work
  before choosing another approach. Test lower resolution, fewer redraws or
  placeholders during rapid scrolling one at a time. Measure CPU savings,
  frame counts and time to display the final image after scrolling stops.
  Consider a GPU prototype if scaling or compositing still dominates.
  Include texture uploads, driver
  memory and whole-machine power in that comparison.

## Cache experiment results

Three 600-motion runs on the same machine produced these main-thread results.
The first two cached runs overlapped with builds or tests, so the exact
speedup is uncertain. A separate instrumented run without builds also
measured a median of 116 millicores across three samples.

| Metric | Before | With cache |
| --- | ---: | ---: |
| Image scrolling, median millicores (range) | 309 (183–390) | 116 (54–131) |
| Image scrolling, median CPU ms per key | 7.85 | 2.94 |
| Image scrolling, median surface commits | 357 | 357 |
| Text scrolling, median millicores | 44 | 25 |
| Typing, median millicores | 13 | 8 |
| Focused and background idle commits | 0 | 0 |

The cache preserved image quality and expired 500 ms after the last image
paint. Image memory samples at two seconds stayed below 1 MiB of non-display
PSS. The previous 800 ms sample fell during the one-second cursor animation.
Short battery readings were too noisy to establish a power saving.

The instrumented image workload peaked at 4,097,640 cache bytes. Each run
recorded 111 decodes, 327–336 hits and 105 evictions, including startup.
Scaling and pixel conversion took 703–762 ms per run, decoding 358–386 ms,
and painting image pixels 120–133 ms. The median missed the 100-millicore
target. The next experiment should skip horizontal coordinate division when
the source and display widths match, as they do for the benchmark images.
