# ps5-hue-ambient

Philips Hue entertainment sync running **on a jailbroken PS5**: the payload
reads the console's own picture, works out a colour for each light, and
streams it straight to the Hue bridge. No PC, relay, capture card or HDMI
Sync Box involved, and since 0.2.0 no PC for setup either: the payload finds
and pairs with the bridge by itself.

```
PS5 encoder ──IDR pictures──▶ H.264 decode ──▶ colour per light ──▶ smoothing
 (libSceAvcap2, 12/s)          (libavcodec)     (screen zones)        │
                                                                      ▼
                     Hue bridge ◀── HueStream v2 over DTLS-PSK, 50 packets/s
```

> **Status: working on firmware 13.40, early days.** Version 0.2.1 has run
> end to end on a PS5 on firmware 13.40 with a real Hue bridge (8 lights):
> on-console setup, screen capture and streaming. Capture reuses
> [Glint](https://github.com/MiladRTX/Glint)'s encoder backend unchanged,
> which its author has tested on 13.60 and a user on 12.40. Other firmware is
> untested. Reports welcome, with both log files attached.

## Quick start

1. **Hue app:** create an entertainment area (Settings → Entertainment areas →
   add a TV area) and place the lights where they really are around the TV.
2. **PS5:** run your jailbreak, then load `HueAmbient-0.2.1-ps5.elf` from the
   **home screen**, before starting a game (see [Loading the payload](#loading-the-payload)).
3. **First time only:** notifications tell you what's happening:
   *looking for your Hue bridge* → *found the Hue bridge at 192.168.1.50* →
   **press the round link button on top of your Hue bridge** (you have 3
   minutes) → *paired* → *using entertainment area "TV area" (3 lights)*.
4. Start a game. The lights follow the picture.

The payload saves what it learned to `/data/hue-ambient/config.ini`, so from
then on step 3 is skipped. Download the ELFs from the Releases page and check
them against `SHA256SUMS` there.

### What the first run does

- **Finds the bridge** by scanning the PS5's own network for a device that
  answers like a Hue bridge, nearest addresses first, stopping as soon as it
  finds it. No internet connection is needed. If it can't find it (some mesh
  networks are slow to answer), put one line in
  `/data/hue-ambient/config.ini` and load the payload again:
  ```
  bridge_ip = 192.168.68.60
  ```
  The bridge's IP is in the Hue app (Settings → Bridges → ⓘ).
- **Pairs** like any Hue app: the bridge only hands out keys after its link
  button is pressed.
- **Remembers the bridge's certificate** (trust on first use). If the router
  later gives the bridge a new IP, the payload finds it again on its own, and
  only accepts a device with that same certificate, so nothing else on the
  network can pose as your bridge.
- **Picks the entertainment area**: the one named in `area = ...` in
  config.ini if set, otherwise the first TV area. The lights' positions are
  read from the bridge on every start, so moving lights in the Hue app needs
  nothing else.

To pair again from scratch, delete `/data/hue-ambient/config.ini` (or just the
bridge lines in it). If the bridge's key is removed in the Hue app, the
payload notices and asks for the link button again.

## Loading the payload

An ELF runs until the console is switched off, so it is loaded after every
reboot. Any of these works:

- **Payload Manager**, with autoload: put the ELF at
  `/data/pldmgr/payloads/local/hueambient/HueAmbient-0.2.1-ps5.elf`.
- **From Windows** (no install needed):
  ```powershell
  powershell -ExecutionPolicy Bypass -File tools\send-elf.ps1 -Ps5 <ps5-ip> -Elf HueAmbient-0.2.1-ps5.elf
  ```
- **From Linux/macOS:** `nc -q0 <ps5-ip> 9021 < HueAmbient-0.2.1-ps5.elf`

`HueAmbient-test-ps5.elf` is the same program with a made-up picture (slowly
cycling colours) instead of screen capture. It is a quick way to check the
bridge side without touching the encoder.

**Stop it** from Payload Manager, or by uploading an empty file named `stop`
to `/data/hue-ambient/` over FTP. A clean stop releases the lights and
restores your 120 Hz setting. From Windows:

```powershell
New-Item -ItemType File stop -Force | Out-Null
curl.exe -T stop ftp://<ps5-ip>:2121/data/hue-ambient/stop
```

## What you need

- A jailbroken PS5 with an ELF loader on port 9021 (e.g. etaHEN or kstuff).
  An FTP server (port 2121) helps for logs and settings but is not required.
- A Hue bridge (square v2 or Pro) with an entertainment area, on the same
  network as the PS5.
- To build: Linux or WSL with the [PS5 payload SDK](https://github.com/ps5-payload-dev/sdk)
  (needs clang/lld 15+), `git`, `make`, `python3` and `nasm` (only when using
  `FFMPEG_ASM=1`).

## Pairing from a computer (optional)

Still supported, e.g. when the PS5 can't see the bridge's network. Both tools
write a `config.ini` to copy to `/data/hue-ambient/`:

```powershell
powershell -ExecutionPolicy Bypass -File tools\pair.ps1 -Bridge 192.168.1.50   # Windows, nothing to install
```
```sh
node tools/pair.mjs --bridge 192.168.1.50                                     # anything with Node 18+
curl --ftp-create-dirs -T config.ini ftp://<ps5-ip>:2121/data/hue-ambient/config.ini
```

`config.ini` holds the keys to your lights, so keep it private.

## Build

```sh
export PS5_PAYLOAD_SDK=/opt/ps5-payload-sdk
make deps      # once: mbedTLS and FFmpeg for the console (about 1 minute)
make           # build/HueAmbient-0.2.1-ps5.elf and build/HueAmbient-test-ps5.elf
make dist      # dist/: both ELFs without debug info, plus SHA256SUMS (release assets)
make deploy PS5_HOST=<ps5-ip>        # send to the ELF loader on :9021
```

## Logs

| File | Contents |
|---|---|
| `/data/hue-ambient/log.txt` | This payload: setup (scan results, pairing), bridge connection, zones, a status line every 30 s, decode timing every 10 s |
| `/data/glint/capture.log` | Glint's encoder backend: every libSceAvcap2 call and its return code |

## Tuning (`config.ini`)

Optional: add any of these lines to `/data/hue-ambient/config.ini` (the
payload keeps your lines when it updates the bridge ones).

| Key | Default | Meaning |
|---|---|---|
| `bridge_ip` | found by scanning | The bridge's address, to skip the scan |
| `area` | first TV area | Name (or id) of the entertainment area to use |
| `brightness` | 1.0 | Overall scale, 0..1 |
| `min_brightness` | 0.0 | Floor so dark scenes keep a glow |
| `saturation` | 1.2 | 1 = as on screen |
| `smoothing_ms` | 120 | Higher is calmer, lower is snappier |
| `zone_size` | 0.35 | Size of each light's screen box, fraction of the picture |
| `zone.<id>` | from position | Manual box: `left top right bottom`, 0..1 |
| `vertical_axis` | z | `z`: a light's height picks the screen row; `y`: front/back does |
| `letterbox` | 1 | Ignore black bars |
| `sample_hz` | 12 | Pictures decoded per second (1–30) |
| `stream_hz` | 50 | Packets per second to the bridge |
| `capture_bitrate` | 10000000 | Encoder bitrate. Lower means cheaper decodes. It is fixed for the session. |
| `decode_threads` | 1 | Decoder slice threads |
| `hfr_off` | 1 | Turn 120 Hz Output off while running (capture needs 60 Hz) |
| `idle_timeout_s` | 15 | No new pictures this long: release the lights |
| `area_check_s` | 30 | How often to confirm the area is still being streamed by this payload |
| `pair_timeout_s` | 180 | How long to wait for the link button |
| `discovery_subnet` | the PS5's network | Where to look for the bridge, e.g. `192.168.0.0/24` |

## Limits

- **60 Hz only.** The encoder stops for good if a game switches the console to
  120 Hz, so the payload turns 120 Hz Output off while it runs and restores it
  when it stops (a fix for this is in the works upstream). Load the payload
  from the home screen before starting a game.
- **Firmware.** The capture path is upstream-tested on 13.60, and a Glint user
  reports it working on 12.40; one report on 10.40 says it would not start.
  Other firmware is untested. The quickest check is to run Glint itself
  first: if Glint shows a picture, this payload's capture will work too (it
  is the same code). Don't run both at once, and reboot in between.
- **Home screen mid-game.** A Glint user on 12.40 reports that going to the
  home screen during gameplay stops capture until a reboot. Expect the same
  here: the lights are released after `idle_timeout_s`.
- **One encoder user at a time.** It cannot run alongside Glint itself, and
  probably not alongside Remote Play or the console's own broadcast or
  recording features, since they use the same encoder.
- **"Refused to capture" / encoder locked.** Glint documents encoder states
  that only a reboot clears. The payload then shows a notice and exits;
  restart the console and load it again from the home screen.
- **HDR.** The encoder produces an SDR picture, so colours are taken from
  that. They will be close to, but not exactly, the HDR image on your TV.

## What has been tested

On Linux, `make -f Makefile.host deps && make -f Makefile.host check` runs
these end-to-end checks against a mock bridge (HTTPS REST in
`tests/mock_rest_bridge.py`, and a DTLS-PSK server with HelloVerify cookies
built from the same mbedTLS in `tests/mock_dtls_bridge.c`):

1. The PC pairing tool waits for the link button and writes 3 channels. Its
   certificate pin equals openssl's SHA-256. The payload also reads a config
   file with a UTF-8 BOM and Windows line endings.
2. With synthetic capture: REST start, DTLS handshake, about 290 well-formed
   packets in 6 s, and REST stop on exit.
3. With a real 1080p H.264 file (left half red, right half blue, green block
   top centre, letterbox bars): decoding IDR pictures only gives the left lamp
   red, the right lamp blue and the top lamp green. The bars are detected
   (picture rows 13%–87%).
4. **The console code path** (`capture_glint.c`, built against Glint's real
   header) with a fake encoder that delivers frames the way Glint's backend
   does: about 64 keyframe requests in 6 s and correct colours.
5. When another app stops the area mid-stream, the payload notices and
   starts a second session.
6. A wrong certificate pin is refused before the area is started.
   During rediscovery, the device with the wrong certificate is skipped.
7. A wrong client key fails the DTLS handshake, and the area is stopped again.
8. **On-console setup from nothing:** with no bridge lines in config.ini, the
   payload scans the network, logs and skips a router-like device that
   answers HTTPS but isn't a bridge, reads replies sent in chunks
   (`Transfer-Encoding: chunked`), finds the bridge, waits for the link button,
   pairs, picks the area, saves the keys and the certificate pin (equal to
   openssl's SHA-256), keeps the user's own lines, and streams.
9. **Bridge IP given by hand:** no scan; the address is checked and its
   certificate pinned before pairing.
10. **Bridge on a new IP with an impostor on the network:** a device with the
   same bridge id but another certificate is skipped, the real bridge is
   found at its new address, the address is saved and streaming resumes.

The whole suite also ran clean with the payload built under AddressSanitizer
and UBSan (leak checking on), and the JSON reader survived every truncation
and 200,000 randomly corrupted inputs under the same sanitizers.

**On real hardware (PS5, firmware 13.40, Hue bridge with 8 lights in the
entertainment area, mesh Wi-Fi network on a /22):**

- Setup on the console found the bridge in 1.8 s (skipping the router, which
  also answers on port 443), paired after the link button press, and picked
  the area.
- Capture: 1920×1080 at 60 Hz, 12 IDR pictures a second decoded with none
  dropped over more than a minute; 8–16 ms per decode (FFmpeg built without
  its x86 assembly), about 18% of one CPU core.
- Streaming: 50 packets a second over DTLS to the bridge.

## Layout

```
src/                payload (C11); setup.c does discovery and pairing on the console
third_party/glint/  Glint's encoder backend, unmodified (see PROVENANCE.md)
tools/pair.mjs      pairing tool (Node), writes config.ini
tools/pair.ps1      the same for Windows PowerShell, no install needed
tools/send-elf.ps1  sends an ELF to the PS5 from Windows
tests/              mock bridges (REST + DTLS), fake encoder, end-to-end script
scripts/            mbedTLS and FFmpeg builds for ps5 / host
Makefile            console build;  Makefile.host: Linux build + tests
```

## License

GPL-3.0 (see `LICENSE`; third-party parts are listed in
`THIRD_PARTY_NOTICES.md`). The encoder backend in `third_party/glint/` is
GPL-3.0 code by MiladRTX; Glint credits PBS Studio by seregonwar for the
capture approach. mbedTLS (Apache-2.0) and FFmpeg (LGPL-2.1+, built without
GPL parts) are fetched and built by `scripts/`.

Not affiliated with Sony or Signify. "PlayStation" and "PS5" are trademarks
of Sony Interactive Entertainment; "Philips Hue" is a trademark of Signify.
