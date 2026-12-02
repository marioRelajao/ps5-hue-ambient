# Vendored from Glint

Files in this folder are copied unmodified from Glint by MiladRTX:

- Repository: https://github.com/MiladRTX/Glint
- Commit: `e555d23` (Glint 1.3, 31 Oct 2026)
- License: GNU GPL v3.0 (see `LICENSE`)

| File | Upstream path |
|---|---|
| `capture_ps5.c` | `payload/src/capture_ps5.c` |
| `inject.c` | `payload/src/inject.c` |
| `inject.h` | `payload/src/inject.h` |
| `glint.h` | `payload/include/glint.h` |

They drive the console's H.264 encoder (libSceAvcap2) from inside the
`SceRemotePlay` process through a ptrace trampoline. ps5-hue-ambient does not
use Glint's HTTP server: `src/capture_glint.c` implements the small set of
`sl_*` functions the capture backend calls (stream start, publish H.264,
keyframe requests, notifications) and turns the encoded frames into pixels.

Glint's capture log still goes to `/data/glint/capture.log`.

Glint documents that this capture path has only been tested on firmware 13.60,
works only while the console outputs 60 Hz, and that the capture approach was
learned from PBS Studio by seregonwar.
