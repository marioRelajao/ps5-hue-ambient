## ps5-hue-ambient 0.2.0 (experimental)

Philips Hue entertainment sync running on a jailbroken PS5: the payload reads the console's own picture and streams a colour per light straight to your Hue bridge. No PC, Sync Box or capture card, and no PC for setup either.

> ⚠️ **Experimental.** Streaming to a real bridge is confirmed on firmware 13.40. **Screen capture is not yet confirmed on real hardware.** It reuses [Glint](https://github.com/MiladRTX/Glint)'s encoder backend, tested upstream on 13.60 (and by a user on 12.40). Please report how it goes on your firmware.

### Quick start
1. In the Hue app, create an entertainment area (Settings → Entertainment areas) with your lights placed around the TV.
2. After running your jailbreak, load `HueAmbient-0.2.0-ps5.elf` from the **home screen**, before starting a game (port 9021, or Payload Manager).
3. First time only: when the notification asks, **press the round link button on your Hue bridge**.
4. Start a game.

### What's new in 0.2.0
- Setup happens on the PS5: it finds the bridge on your network, pairs via the link button, picks the TV area and saves `/data/hue-ambient/config.ini`.
- Follows the bridge if the router gives it a new IP (only the bridge with the certificate saved at pairing is accepted).
- Light positions are read from the bridge at every start.
- Re-pairs on its own if the key is removed in the Hue app.

### Files
| File | What |
|---|---|
| `HueAmbient-0.2.0-ps5.elf` | The payload |
| `HueAmbient-test-ps5.elf` | Same, with slowly cycling test colours instead of screen capture: checks the bridge side only |
| `SHA256SUMS` | Checksums: a broken upload is a common reason a payload won't start |

### Known limits
- 60 Hz only: 120 Hz Output is switched off while it runs and restored when it stops.
- Can't run at the same time as Glint, and probably not Remote Play or recording (same encoder).
- Going to the home screen mid-game may stop capture until a reboot (reported for Glint).

Logs: `/data/hue-ambient/log.txt` and `/data/glint/capture.log`. Please attach both when reporting an issue.

Credits: screen capture by [Glint](https://github.com/MiladRTX/Glint) (MiladRTX, GPL-3.0), which credits PBS Studio by seregonwar. Uses Mbed TLS and FFmpeg. Licensed GPL-3.0. Not affiliated with Sony or Signify.
