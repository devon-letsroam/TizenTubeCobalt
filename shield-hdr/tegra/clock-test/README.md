# Direct VP9 clock test

This test sends a local clip to HDRTube's direct decoder from an Android instrumentation session inside the **32-bit TizenTube HDR host**. Cobalt supplies its process and provider permissions. The test supplies the packet sequence and a simulated playback clock. The decoder writes to an offscreen NDK image reader. There is no browser playback, audio clock, network request or HDMI measurement in this test.

## Build on macOS

Use a JDK such as Android Studio's bundled runtime, SDK platform 36, Build Tools 36.0.0, NDK 27.1.12297006 and the existing debug keystore used for the host and companion. The script accepts `JAVA_HOME`, `ANDROID_HOME`, `ANDROID_NDK_HOME`, `COMPILE_SDK`, `BUILD_TOOLS`, `CLOCK_KEYSTORE` and `CLOCK_ALIAS`. The signer prompts for the keystore password unless provided through `CLOCK_STORE_PASS` and, if different, `CLOCK_KEY_PASS`.

Supply your own known BT.2020 PQ, limited-range, 10-bit VP9 profile 2 IVF. Start on a keyframe and use one visible output per packet, constant dimensions and a continuous 60 or 60000/1001 fps timestamp grid. IVF alone cannot verify the transfer function. Use at least two seconds for millisecond-precision timestamps so the two rates can be distinguished. Each input is limited to 12–600 packets, 4 MiB per packet and 64 MiB total. The build and device preflight the same header and timestamp checks.

```sh
cd shield-hdr/tegra/clock-test
export HOST_APK=/path/to/TizenTube-HDR.apk
./build.sh /path/to/sample.ivf
```

`HOST_APK` enables the local target package, ABI and signer comparison. The last output line gives the signed APK path. Files go in a fresh temporary directory. To choose an existing parent outside the checkout use `./build.sh --out /tmp /path/to/sample.ivf`. Multiple input paths are allowed. Use distinct filenames containing only letters, digits, dot, dash or underscore. The APK contains the supplied media. Keep it local.

## Run on the Shield

Install the matching signed host and HDRTube companion with direct codec support first. Starting instrumentation interrupts the host app, so wait until playback may be interrupted. For one input, `-e clip sample` is optional. With multiple inputs, specify the filename or stem.

```sh
APK=/path/printed/by/build/clock-test.apk
TEST=app.hdrtube.tegra.pqtest/.Check
adb install -r -t "$APK"
adb shell am instrument -w -e clip sample -e repeat 3 -e lag 7 -e pace 58 "$TEST"
adb shell am instrument -w -e clip sample -e scrub 1 -e pauseMs 250 "$TEST"
adb shell am instrument -w -e clip sample -e strict 1 "$TEST"
adb uninstall app.hdrtube.tegra.pqtest
```

The last command removes only the test package. The build script performs no device actions.

- `repeat` defaults to 3 and accepts 1–100, up to 12,000 packets total. Repetition keeps the exact rational clock running across clip boundaries.
- `lag` defaults to 7 and accepts 0–7. A paced run holds that many outputs before starting the clock.
- `pace` defaults to 58 ms of release lead time. Values 10–100 request monotonic presentation timestamps. For compatibility, 1 means 48 ms, 2 paces releases at 48 ms lead with immediate presentation, and 0 runs unpaced. Only timestamped runs support strict checks.
- `scrub=1` flushes five unreleased preroll pictures, seeks to the first keyframe in a new generation and discards frames 0, 19, 38 and so on. Use lag 5–7.
- `pauseMs` defaults to 0. A positive value up to 10,000 drains earlier images halfway through, holds the next output without releasing it, checks that no other images arrive during the pause, then shifts the playback clock by the actual elapsed time.
- `strict=1` fails the run if any buffer is ready after its deadline or has a different presentation timestamp. This includes the first ten samples. The producer may clamp a missed timestamp to the current time.

## Interpret the output

**PASS sequence/layout only** checks output and submission PTS order, counts, dimensions and RGB10A2 buffer format. The default result permits late frames. A following `FAIL` and instrumentation result code 0 indicate failure, including a requested strict assertion. Result code -1 means all requested checks completed.

The decoder's submission callback reports when the producer queued the buffer. For each image the reader observes its presentation timestamp and polls the actual acquire fence. The readiness estimate is the later of acquisition and the last valid kernel fence signal. When kernel timestamps are unavailable, it uses the consumer wake time as a conservative upper bound. With no fence the image is ready on acquisition. A negative margin means late. The serialized reader can itself add delay. Its measured rates exclude the first ten samples of each series and include intentional pauses and discards.

This test cannot establish pixel correctness, PQ mastering, physical display refreshes, dropped frames on the TV, or smooth end-to-end YouTube playback. Use the separate decoder comparison for pixel correctness and verify playback on the display.
