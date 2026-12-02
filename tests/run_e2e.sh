#!/usr/bin/env bash
# End-to-end tests on Linux: pairing tool, REST start/stop, DTLS-PSK
# handshake, HueStream packets, colour extraction from real H.264, and the
# console code path (capture_glint.c) against a fake encoder.
#
# Needs: build-host/ binaries (make -f Makefile.host), python3, node 18+,
# openssl, ffmpeg with libx264.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
BIN="$ROOT/build-host"
W="$(mktemp -d)"
trap 'kill $(jobs -p) 2>/dev/null || true; rm -rf "$W"' EXIT

APP_KEY="ps5ambientTestKey-0123456789abcdefABCDEF"
CLIENT_KEY="0123456789ABCDEF0123456789ABCDEF"
AREA="1f2e3d4c-5b6a-4798-8a9b-0c1d2e3f4a5b"
REST_PORT=18443
DTLS_PORT=22100
PASS=0

ok()   { echo "  ok   $*"; PASS=$((PASS + 1)); }
fail() { echo "  FAIL $*"; echo "--- payload log:"; tail -20 "$W/run.log" 2>/dev/null || true; exit 1; }

echo "== setup"
openssl ecparam -name prime256v1 -genkey -noout -out "$W/key.pem" 2>/dev/null
openssl req -new -x509 -key "$W/key.pem" -out "$W/cert.pem" -days 2 -subj "/CN=001788fffe0a1b2c" 2>/dev/null
python3 "$ROOT/tests/mock_rest_bridge.py" --port $REST_PORT --cert "$W/cert.pem" --key "$W/key.pem" \
    --app-key "$APP_KEY" --client-key "$CLIENT_KEY" --area-id "$AREA" --log "$W/rest.log" > /dev/null &
sleep 1

# Test picture: left half red, right half blue, a green block at the top
# centre, black letterbox bars (140 px) at top and bottom. 4 s at 60 fps,
# an IDR every 30 frames, no B-frames (like the console encoder).
ffmpeg -loglevel error -f lavfi -i "color=c=red:s=1920x1080:r=60:d=4" \
  -vf "drawbox=x=960:y=0:w=960:h=1080:color=blue:t=fill,drawbox=x=560:y=140:w=800:h=300:color=lime:t=fill,drawbox=x=0:y=0:w=1920:h=140:color=black:t=fill,drawbox=x=0:y=940:w=1920:h=140:color=black:t=fill" \
  -c:v libx264 -preset veryfast -bf 0 -pix_fmt yuv420p -x264-params keyint=30:min-keyint=30:scenecut=0 \
  -f h264 "$W/test.h264"
echo "  test stream: $(stat -c %s "$W/test.h264") bytes"

echo "== pairing tool"
node "$ROOT/tools/pair.mjs" --bridge 127.0.0.1:$REST_PORT --out "$W/config.ini" --yes --poll-ms 200 > "$W/pair.out"
grep -q "^app_key = $APP_KEY$" "$W/config.ini" || fail "pair: app_key missing"
grep -q "^client_key = $CLIENT_KEY$" "$W/config.ini" || fail "pair: client_key missing"
grep -q "^area_id = $AREA$" "$W/config.ini" || fail "pair: area_id missing"
grep -q "^rest_port = $REST_PORT$" "$W/config.ini" || fail "pair: rest_port missing"
[ "$(grep -c '^channel\.' "$W/config.ini")" = 3 ] || fail "pair: expected 3 channels"
grep -q "Waiting for the button" "$W/pair.out" || fail "pair: did not wait for the link button"
PIN_NODE="$(grep '^bridge_cert_sha256' "$W/config.ini" | cut -d' ' -f3 | tr -d : | tr A-F a-f)"
PIN_SSL="$(openssl x509 -in "$W/cert.pem" -outform der | sha256sum | cut -d' ' -f1)"
[ "$PIN_NODE" = "$PIN_SSL" ] || fail "pair: certificate pin differs from openssl's"
ok "paired after the link-button wait, 3 channels, pin = openssl SHA-256"

# Runs the payload against the mock bridge; leaves packets in $W/<name>.pk
run_case() {
  local name="$1" bin="$2" extra_cfg="$3" seconds="$4"
  cp "$W/config.ini" "$W/$name.ini"
  printf 'dtls_port = %s\n%b' "$DTLS_PORT" "$extra_cfg" >> "$W/$name.ini"
  : > "$W/rest.log"
  "$BIN/mock_dtls_bridge" $DTLS_PORT "$APP_KEY" "$CLIENT_KEY" "$AREA" $((seconds + 2)) "$W/$name.pk" \
      > "$W/$name.mock" 2> "$W/$name.mockerr" &
  local mock=$!
  sleep 0.3
  (cd "$W" && "$bin" --config "$W/$name.ini" --seconds "$seconds") > "$W/run.log" 2>&1 || true
  wait $mock && MOCK_RC=0 || MOCK_RC=$?
}

# Mean of the last 20 packets for one channel: prints "r g b" in 0..255
channel_rgb() {
  python3 - "$1" "$2" <<'EOF'
import sys
lines = open(sys.argv[1]).read().split("\n")
lines = [l for l in lines if l.strip()][-20:]
ch = sys.argv[2]
acc = [0, 0, 0]
for l in lines:
    for item in l.split()[1:]:
        c, rgb = item.split(":")
        if c == ch:
            for i, v in enumerate(rgb.split(",")):
                acc[i] += int(v) / 257 / len(lines)
print(" ".join(str(round(v)) for v in acc))
EOF
}

expect_colour() {  # name channel dominant(r|g|b)
  local rgb; rgb="$(channel_rgb "$W/$1.pk" "$2")"
  read -r r g b <<< "$rgb"
  case "$3" in
    r) [ "$r" -gt 180 ] && [ "$g" -lt 60 ] && [ "$b" -lt 60 ] ;;
    g) [ "$g" -gt 180 ] && [ "$r" -lt 60 ] && [ "$b" -lt 60 ] ;;
    b) [ "$b" -gt 180 ] && [ "$r" -lt 60 ] && [ "$g" -lt 60 ] ;;
  esac || fail "$1: channel $2 is rgb($rgb), expected mostly $3"
  echo "       channel $2 -> rgb($rgb)"
}

echo "== config written by Windows tools (BOM, CRLF, decimal points)"
printf '\xef\xbb\xbf' > "$W/bom.ini"; sed 's/$/\r/' "$W/config.ini" >> "$W/bom.ini"
cp "$W/bom.ini" "$W/config.ini"

echo "== synthetic capture"
run_case synthetic "$BIN/hue-ambient" 'capture = test\n' 6
[ $MOCK_RC = 0 ] || fail "synthetic: mock bridge saw no valid packets ($(cat "$W/synthetic.mock"))"
grep -q "start$" "$W/rest.log" || fail "synthetic: no REST start"
grep -q "stop$" "$W/rest.log" || fail "synthetic: no REST stop at shutdown"
N=$(wc -l < "$W/synthetic.pk")
[ "$N" -ge 200 ] || fail "synthetic: only $N packets in ~6 s"
ok "REST start/stop, DTLS-PSK handshake (cookie exchange), $N well-formed packets ($(cat "$W/synthetic.mock"))"

echo "== file capture (real H.264, IDR-only decode, letterbox)"
run_case file "$BIN/hue-ambient" "capture = file\ncapture_file = $W/test.h264\n" 6
[ $MOCK_RC = 0 ] || fail "file: no valid packets"
expect_colour file 0 r
expect_colour file 1 b
expect_colour file 2 g
grep -q "picture rows 13%-87%" "$W/run.log" || grep -q "picture rows 1[23]%-8[78]%" "$W/run.log" \
  || fail "file: letterbox not detected ($(grep -o 'picture rows [^,]*' "$W/run.log" | tail -1))"
ok "left lamp red, right lamp blue, top lamp green; bars detected ($(grep -o 'picture rows [^,]*' "$W/run.log" | tail -1))"

echo "== console code path (capture_glint.c + fake encoder)"
export HA_FAKE_H264="$W/test.h264"
run_case console "$BIN/hue-ambient-fakeconsole" 'capture = glint\n' 6
[ $MOCK_RC = 0 ] || fail "console: no valid packets"
expect_colour console 0 r
expect_colour console 1 b
expect_colour console 2 g
REQ=$(grep -o '[0-9]* keyframe requests' "$W/run.log" | cut -d' ' -f1)
[ "${REQ:-0}" -ge 40 ] || fail "console: only ${REQ:-0} keyframe requests in 6 s at 12 Hz"
grep -q "encoder running 1920x1080" "$W/run.log" || fail "console: sl_server_start not seen"
ok "IDR requested ${REQ}x, decoded from SPS/PPS + IDR only, colours right"

echo "== area taken over by another app"
( sleep 3; curl -sk -X POST https://127.0.0.1:$REST_PORT/test/takeover > /dev/null ) &
run_case takeover "$BIN/hue-ambient" 'capture = test\narea_check_s = 1\n' 9
grep -q "stopped elsewhere" "$W/run.log" || fail "takeover: not noticed"
grep -q "sessions=2" "$W/takeover.mock" || fail "takeover: did not reconnect ($(cat "$W/takeover.mock"))"
[ "$(grep -c 'start$' "$W/rest.log")" -ge 2 ] || fail "takeover: area not started again"
ok "noticed the area was stopped elsewhere and started it again ($(cat "$W/takeover.mock"))"

echo "== wrong certificate pin"
sed -i 's/^bridge_cert_sha256 = .*/bridge_cert_sha256 = '"$(printf '00%.0s' {1..32})"'/' "$W/config.ini"
run_case pin "$BIN/hue-ambient" 'capture = test\ndiscovery_subnet = 127.0.0.0/24\n' 3
[ $MOCK_RC != 0 ] || fail "pin: packets were sent to a bridge with the wrong certificate"
grep -q "is not the bridge paired earlier" "$W/run.log" || fail "pin: no clear error"
grep -q "different certificate: not ours, skipped" "$W/run.log" || fail "pin: rediscovery did not skip the impostor"
! grep -q "start$" "$W/rest.log" || fail "pin: the area was started anyway"
ok "refused a bridge whose certificate differs from the pin, also during rediscovery"
sed -i 's/^bridge_cert_sha256 = .*/bridge_cert_sha256 = /' "$W/config.ini"

echo "== wrong client key"
sed -i 's/^client_key = .*/client_key = FFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF/' "$W/config.ini"
run_case psk "$BIN/hue-ambient" 'capture = test\n' 4
[ $MOCK_RC != 0 ] || fail "psk: packets went through with a wrong key"
grep -q "dtls handshake" "$W/run.log" || fail "psk: no handshake error logged"
grep -q "stop$" "$W/rest.log" || fail "psk: the area was left started after the failed handshake"
ok "wrong PSK fails the handshake and the area is stopped again"

# ---- on-console setup: discovery, pairing, area choice, IP change ----
# Two more "bridges" on a separate port, so only they answer the scan of
# 127.0.0.0/24: the real one at 127.0.0.3 and an impostor at 127.0.0.2
# (same API, its own certificate).
PORT2=18453
for n in real fake; do
  openssl ecparam -name prime256v1 -genkey -noout -out "$W/$n.key" 2>/dev/null
  openssl req -new -x509 -key "$W/$n.key" -out "$W/$n.crt" -days 2 -subj "/CN=$n" 2>/dev/null
done
# The real one answers with chunked bodies; 127.0.0.2 is a router-like
# device that answers HTTPS but is not a bridge.
python3 "$ROOT/tests/mock_rest_bridge.py" --host 127.0.0.3 --port $PORT2 --cert "$W/real.crt" --key "$W/real.key" \
    --app-key "$APP_KEY" --client-key "$CLIENT_KEY" --area-id "$AREA" --bridge-id 001788FFFE33AA33 \
    --chunked --log "$W/real.log" > /dev/null &
python3 "$ROOT/tests/mock_rest_bridge.py" --host 127.0.0.2 --port $PORT2 --cert "$W/fake.crt" --key "$W/fake.key" \
    --app-key x --client-key x --area-id x --not-bridge --log "$W/router.log" > /dev/null &
sleep 1

run_custom() {  # name ini seconds
  : > "$W/real.log"
  "$BIN/mock_dtls_bridge" 127.0.0.3:$DTLS_PORT "$APP_KEY" "$CLIENT_KEY" "$AREA" $(($3 + 2)) "$W/$1.pk" \
      > "$W/$1.mock" 2> "$W/$1.mockerr" &
  local mock=$!
  sleep 0.3
  (cd "$W" && "$BIN/hue-ambient" --config "$2" --seconds "$3") > "$W/run.log" 2>&1 || true
  wait $mock && MOCK_RC=0 || MOCK_RC=$?
}
ini_val() { grep "^$2 = " "$1" | head -1 | cut -d' ' -f3-; }

echo "== first-time setup on the PS5 (no config, no PC)"
cat > "$W/fresh.ini" <<EOF
# my own settings
brightness = 0.8
rest_port = $PORT2
dtls_port = $DTLS_PORT
discovery_subnet = 127.0.0.0/24
capture = test
EOF
run_custom fresh "$W/fresh.ini" 9
grep -q "found the Hue bridge at 127.0.0.3" "$W/run.log" || fail "fresh: bridge not found by scanning"
grep -q "127.0.0.2 answers on port $PORT2 but is not a Hue bridge (HTTP 404" "$W/run.log" \
  || fail "fresh: the router-like device was not reported"
grep -q "press the round link button" "$W/run.log" || fail "fresh: no link-button notification"
grep -q "paired with the Hue bridge" "$W/run.log" || fail "fresh: not paired"
grep -q 'using entertainment area "TV area" (3 lights)' "$W/run.log" || fail "fresh: area not chosen"
[ $MOCK_RC = 0 ] || fail "fresh: no packets after setup ($(cat "$W/fresh.mock"))"
[ "$(ini_val "$W/fresh.ini" bridge_ip)" = 127.0.0.3 ] || fail "fresh: bridge_ip not saved"
[ "$(ini_val "$W/fresh.ini" bridge_id)" = 001788FFFE33AA33 ] || fail "fresh: bridge_id not saved"
[ "$(ini_val "$W/fresh.ini" app_key)" = "$APP_KEY" ] || fail "fresh: app_key not saved"
[ "$(ini_val "$W/fresh.ini" client_key)" = "$CLIENT_KEY" ] || fail "fresh: client_key not saved"
[ "$(ini_val "$W/fresh.ini" area_id)" = "$AREA" ] || fail "fresh: area_id not saved"
PIN_SAVED="$(ini_val "$W/fresh.ini" bridge_cert_sha256 | tr -d : | tr A-F a-f)"
[ "$PIN_SAVED" = "$(openssl x509 -in "$W/real.crt" -outform der | sha256sum | cut -d' ' -f1)" ] \
  || fail "fresh: saved pin is not the bridge certificate's SHA-256"
grep -q "^# my own settings$" "$W/fresh.ini" && grep -q "^brightness = 0.8$" "$W/fresh.ini" \
  || fail "fresh: the user's own lines were not kept"
ok "scanned past a non-bridge device, read chunked replies, waited for the link button, paired, picked the area, saved keys + pin, kept user lines ($(cat "$W/fresh.mock"))"

echo "== bridge IP given by hand, no scan"
cat > "$W/manual.ini" <<EOF
bridge_ip = 127.0.0.3
rest_port = $PORT2
dtls_port = $DTLS_PORT
capture = test
EOF
run_custom manual "$W/manual.ini" 7
! grep -q "discovery: PS5 at" "$W/run.log" || fail "manual: scanned although bridge_ip was given"
grep -q "found the Hue bridge at 127.0.0.3" "$W/run.log" || fail "manual: address not checked"
grep -q "paired with the Hue bridge" "$W/run.log" || fail "manual: not paired"
[ "$(ini_val "$W/manual.ini" bridge_cert_sha256 | tr -d : | tr A-F a-f)" = "$PIN_SAVED" ] \
  || fail "manual: certificate not pinned"
[ $MOCK_RC = 0 ] || fail "manual: no packets ($(cat "$W/manual.mock"))"
ok "used bridge_ip from config.ini, checked and pinned it, paired, streamed"

echo "== bridge got a new IP, impostor on the network"
python3 "$ROOT/tests/mock_rest_bridge.py" --host 127.0.0.1 --port $PORT2 --cert "$W/fake.crt" --key "$W/fake.key" \
    --app-key "$APP_KEY" --client-key "$CLIENT_KEY" --area-id "$AREA" --bridge-id 001788FFFE33AA33 \
    --log "$W/fake.log" > /dev/null &
sleep 1
sed 's/^bridge_ip = .*/bridge_ip = 127.0.0.9/' "$W/fresh.ini" > "$W/moved.ini"
run_custom moved "$W/moved.ini" 7
grep -q "Hue bridge 001788FFFE33AA33 at 127.0.0.1 (different certificate: not ours, skipped)" "$W/run.log" \
  || fail "moved: the impostor at 127.0.0.1 was not rejected"
grep -q "your Hue bridge moved to 127.0.0.3" "$W/run.log" || fail "moved: new address not found"
[ "$(ini_val "$W/moved.ini" bridge_ip)" = 127.0.0.3 ] || fail "moved: new address not saved"
! grep -q "^PUT" "$W/fake.log" || fail "moved: talked to the impostor"
[ $MOCK_RC = 0 ] || fail "moved: no packets ($(cat "$W/moved.mock"))"
ok "skipped the impostor (same id, wrong certificate), found the bridge at its new IP, saved it"

echo "== all $PASS checks passed"
