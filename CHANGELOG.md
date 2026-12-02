# Changelog

## 0.2.1

Confirmed working end to end on a PS5 on firmware 13.40 with a real Hue
bridge: on-console setup, screen capture and streaming.

- Fix: on-console setup could not find or pair with the bridge if its replies
  arrive in chunks (`Transfer-Encoding: chunked`); the HTTP client now
  decodes them.
- Discovery tries the PS5's own /24 first, checks each device as soon as it
  answers, stops at the first bridge, waits longer for slow (mesh) networks,
  and logs why each device that answered isn't a bridge.
- `bridge_ip = <ip>` in config.ini skips the scan; the address is still
  checked and its certificate pinned before pairing.

## 0.2.0

No PC needed for setup anymore.

- **On-console setup.** With no bridge in `config.ini` (or no `config.ini`
  at all), the payload scans the PS5's network for the Hue bridge, asks for
  the link button by notification, pairs, picks the entertainment area and
  saves everything to `/data/hue-ambient/config.ini`. Lines you added
  yourself are kept.
- **Follows the bridge when its IP changes.** If the bridge stops answering,
  the payload looks for it again and only accepts a device with the
  certificate saved at pairing.
- **Light positions are read from the bridge on every start**, so changes
  made in the Hue app apply without re-pairing.
- **Re-pairs by itself** if the bridge's key was removed in the Hue app, and
  picks a new area if the saved one was deleted.
- New `config.ini` keys: `area`, `pair_timeout_s`, `discovery_subnet`.
- The PC pairing tools (`tools/pair.ps1`, `tools/pair.mjs`) still work and
  are now optional.
- `make dist` builds the release assets (ELFs without debug info + SHA256SUMS).

## 0.1.0

First version: screen capture through Glint's encoder backend, IDR-only
H.264 decoding, per-light screen zones with letterbox detection, HueStream v2
over DTLS-PSK with mbedTLS, certificate pinning, pairing from a PC
(`tools/pair.mjs`, `tools/pair.ps1`), `tools/send-elf.ps1` for Windows.
