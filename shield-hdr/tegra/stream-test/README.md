# Shield HDR stream timing test

This optional instrumentation APK runs in the 32-bit TizenTube HDR process. It sends a public YouTube ID and simulated playback clock to the installed 64-bit HDRTube companion. The companion resolves and plays the actual network stream into an offscreen Android image reader. No login, signed URL, media sample or key is included in the default test. The separate [offline clock test](../clock-test/README.md) exercises compressed packets without the network.

## Build

Use the current signed host and companion with the same local keystore. Build with JDK 17 or newer, Android SDK 36, Build Tools 36.0.0 and NDK 27.1.12297006. The script uses the same local defaults and `CLOCK_*` signing variables as the offline test. It runs synthetic timing checks for both 60 and 60000/1001 Hz, builds a test-only ARMv7 APK and verifies its alignment and signature. Set `HOST_APK` to check the host package, ABI and signer too. No tools or media are downloaded.

```sh
cd shield-hdr/tegra/stream-test
export HOST_APK=/path/to/TizenTube-HDR.apk
./build.sh
```

The last line prints the APK path. To select a temporary parent outside the checkout, add `--out /tmp`.

## Run

Install the host and companion first. Leave the companion's maximum resolution at Auto or 2160p, enable VP9 and disable experimental detail. Use a public 3840×2160 59.94/60 fps PQ recording or live stream. Starting instrumentation interrupts the host app. Wait until playback can be interrupted.

```sh
APK=/path/printed/by/build/stream-test.apk
TEST=app.hdrtube.tegra.streamtest/.Network
VIDEO_ID=REPLACE_WITH_PUBLIC_VIDEO_ID
LIVE_ID=REPLACE_WITH_PUBLIC_LIVE_ID
adb install --no-incremental -r -t "$APK"
adb shell am instrument -w -r -e id "$VIDEO_ID" -e begin 45000 -e seconds 40 -e strict 1 "$TEST"
adb shell am instrument -w -r -e id "$LIVE_ID" -e live 17900 -e seconds 600 -e strict 1 "$TEST"
adb shell am instrument -w -r -e id "$VIDEO_ID" -e playAfter 1200 -e seconds 40 -e strict 1 "$TEST"
adb uninstall app.hdrtube.tegra.streamtest
```

Use the 11-character ID only. The final command removes just this test. The APK coexists with the offline test.

- `seconds` sets total run time from source discovery, including startup. Default 40, range 12–600. Pick a recording with enough remaining time. The network reader keeps up to 38,400 complete timestamp records in about 1.2 MiB of native memory. Overflow fails the run and never wraps. The offline test keeps its original limit.
- `playAfter` simulates a browser buffering at the start of a recording. Set 1–4999 ms to hold position zero from reader setup, then advance at normal speed. Zero is the default and keeps the original discovery clock. This requires a companion reporting preroll support, with `begin`, `live`, `pause` and `seek` left at zero. If the first sync misses the hold, increase it. The report shows handoff time after simulated play. Startup still counts against the total run time and strict mode still measures the entire qualified window.
- `begin` sets the initial recording position in milliseconds. Numbered live streams use the companion's reported edge minus 17,900 ms by default. Set a positive `live` delay in milliseconds to require that clock explicitly. The edge is a snapshot and can be cached. A stream without a numbered window cannot satisfy an explicit `live` request.
- `latch` defaults to 3000 µs. The reader retains one preceding image and waits until this far before each requested presentation time before releasing the preceding image. Use 0–15000 or -1 for immediate drain. This models queue pressure.
- `panel` sets the time in milliseconds to raise the busy-menu flag for 4.5 seconds. No UI is rendered. `pause` freezes the clock for two seconds and `seek` jumps forward 14 seconds at the supplied elapsed milliseconds. These actions default to disabled. Skip `seek` on numbered live streams. Pause and seek gaps stay in the report and require strict mode off.

## Optional concurrent SDR load

Supply a short local 3840×2160 limited BT.709 VP9 profile 0 IVF. Use 12–240 visible packets, one per 60 Hz tick starting at zero, up to 4 MiB each and 32 MiB total. Generate a synthetic clip with a local FFmpeg build supporting libvpx-vp9 if needed.

```sh
ffmpeg -f lavfi -i testsrc2=size=3840x2160:rate=60 -frames:v 120 -an \
  -c:v libvpx-vp9 -deadline realtime -cpu-used 8 -threads 4 -row-mt 1 \
  -tile-columns 2 -lag-in-frames 0 -auto-alt-ref 0 -g 120 -pix_fmt yuv420p \
  -colorspace bt709 -color_range tv -color_trc bt709 -color_primaries bt709 \
  -b:v 15M -f ivf /tmp/stress.ivf
./build.sh --sdr /tmp/stress.ivf
```

Install this new APK and add `-e dual 1` before `"$TEST"` in either command. The additional input loops in the Shield's hardware VP9 decoder. The test checks for stalls and reports its rate separately. The dual APK contains the supplied clip. Keep it local.

## Read the report

A normal PASS requires a 3840×2160 track reporting 59–60 fps, an active 2160p HDR10 label, verified RGB10A2 output buffers and at least five seconds of qualified sampling with 60 or more frames. The final buffer must arrive within 500 ms of the end. Dual mode also requires 59–61 fps of SDR load.

`strict=1` additionally requires 59–61 fps for both the full sample and timestamp cadence, every image acquired before its target, no late frames, strictly increasing timestamps, no timestamp gaps over 25 ms and no start or end gap over 50 ms. Check the printed PASS or FAIL and instrumentation code. Success uses Android's result code -1.

- **Window** counts every arrival from first observed qualification to close. Startup is reported separately. The received, ready and scheduled rates use the first and last sample of each series.
- **Readiness** uses the later of acquisition and the last valid component fence signal. If kernel timestamps are unavailable it uses poll return as a conservative bound. A buffer without a fence is ready upon acquisition.
- **Margin** is requested timestamp minus readiness in microseconds. Negative values are late. The two interval summaries distinguish requested cadence from completion jitter.
- **Late** splits misses into pictures with a kernel fence that signalled late, pictures acquired late despite an on-time fence, and pictures without a usable fence timestamp. The report shows the worst frame number and the separate acquisition and fence margins. All three kinds of misses still fail strict mode.

This test cannot verify browser navigation, audio sync, TV refreshes, HDMI HDR signaling, pixel correctness or highlight tone mapping. Verify those separately with real playback.
