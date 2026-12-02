# Third-party code

The released payloads (`make dist`, attached to GitHub releases) contain the
following code. The full source of everything in them is this repository plus
the pinned upstream releases fetched by `scripts/`.

| Component | Version | License | Where |
|---|---|---|---|
| Glint encoder backend, by MiladRTX | commit `e555d23` (Glint 1.3) | GPL-3.0 | `third_party/glint/` (unmodified), https://github.com/MiladRTX/Glint |
| Mbed TLS | 3.6.7 | Apache-2.0 | fetched by `scripts/build-mbedtls.sh`, https://github.com/Mbed-TLS/mbedtls |
| FFmpeg (libavcodec, libavutil: H.264 decoder only) | n7.1.5 | LGPL-2.1-or-later (built without `--enable-gpl` or nonfree parts) | fetched by `scripts/build-ffmpeg.sh`, https://ffmpeg.org |
| ps5-payload-sdk runtime (crt, libc stubs) | Oct 2026 release | see the SDK's license | https://github.com/ps5-payload-dev/sdk |

Glint credits PBS Studio by seregonwar for the capture approach. The
"120 Hz Output" handling in `src/hfr.c` is adapted from Glint's `main.c`.

As a whole, ps5-hue-ambient is distributed under the GPL-3.0 (`LICENSE`),
which the Apache-2.0 and LGPL-2.1+ components above are compatible with.
