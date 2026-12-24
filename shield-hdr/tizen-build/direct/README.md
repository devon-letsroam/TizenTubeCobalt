# Cobalt direct VP9 HDR playback

Build the [decoder and host](../../README.md#build-locally) to get a single ARM64 APK. The installer uses a distinct application ID. The refresh tool checks the reviewed Cobalt 2.0.3 ARM64 release and media bridge methods before injecting [the single-player controller](single/ShieldHdr.java). Any changes to the release or bridge require review.

## Media path

The host checks for an active 3840×2160 HDR10 output at 59.9–60.1 Hz and the app’s own private decoder. A capability query loads the native library. Per-video GPU buffers open only for confirmed PQ playback.

On the top-level YouTube TV page, the WebM hook negotiates clear, limited-range, 10-bit VP9 Profile 2 with 4:2:0 BT.2020 PQ. The active player response, a selected card or the media title can prompt an HDR check. Live streams and Shorts may lack title labels, so the extension can check them directly. An SDR-only video stays in Cobalt. Encrypted sources, paid playback requiring licenses and ad playback are excluded.

On this Shield, Cobalt rejects a 2160×3840 VP9 size query even though the private decoder can play the original portrait video. For confirmed PQ above 2160 pixels tall, the hook tries the original and generic queries first. If both fail, it checks the same dimensions in landscape at the original bitrate and frame rate. The browser must also accept the generic WebM type without size hints. Only then can Cobalt use the dimensions in the original WebM header. The video stays upright at its encoded resolution.

For a supported video, the app’s private decoder provider looks for the highest original compatible HDR track up to 2160p60 and a matching default audio track. It validates the identifiers, index ranges, transfer function, projection, dimensions and duration. A 4K recording stays at 4K even under load. A recording that tops out at 1440p can play in 1440p HDR. Supported live sources use matched numbered segments at the live edge. Low-latency, subfragmented and time-shifted live playback keep their original player path. Portrait and square Shorts require supported dimensions and a genuine PQ stream.

The app gives the selected pair to the **same Cobalt player**. It may start on the platform track while lookup completes. On a saved recording the first handoff may align to the preceding indexed WebM keyframe by up to 5.25 seconds. Manual seeks, timestamp links, Shorts and live playback keep their targets. A failed startup can restore the original source once. After the first picture, late frames alone cannot trigger a switch to SDR. If YouTube stops a confirmed HDR video, choosing Try again can request a fresh pair for that video.

The codec accepts only clear, untunneled VP9 with explicit PQ and BT.2020. The private decoder checks the first keyframe and sends output through Cobalt’s video surface. Cobalt retains the audio clock, captions, controls and menus. The active HDR label requires a successful picture submission. Flush, error and close reset it. Confirm actual display output separately with Android’s active color mode and the TV’s HDR indicator.

## Playback and display checks

An incomplete player response can arrive before the new video ID or formats. The hook briefly rechecks the active page for up to 1.6 seconds. If the previous PQ codec still owns the surface, the hook rechecks the current selection when that codec closes. It never reuses a previous video's URLs. Ordinary playback events can start another check.

On Android 11, a full-screen video can cover Cobalt's transparent window while the controls are idle. Both the watch page and a full-window transparency check must agree. A remote key restores the controls layer before Cobalt receives the original event. A missing response, captions, a menu or a smaller video keeps the UI in front.

See the [Shield measurements](../../README.md#single-player-offline-measurements). To measure a run, save successive `dumpsys SurfaceFlinger --latency "layer name"` dumps of the video layer before its history wraps. Use monotonic nanoseconds from the beginning and end of playback to exclude unrelated frames. Add `--pq-clear` only when the first sample is the confirmed black PQ buffer. The tool reports missing history separately from extended frame intervals.

```sh
python3 tests/cadence.py --start-ns "$START_NS" --end-ns "$END_NS" samples/*.txt
```

## Offline checks

* From `direct/tests`, run `python3 -m unittest test_cadence` to verify timestamp deduplication, coverage gaps and startup accounting.

* From `tizen-build`, run `node --test qualityTabs.test.cjs direct/tests/*.test.cjs` to check
  type negotiation, rollback, encryption and the original browser methods.

* Run `python3 direct/tests/check_stage.py PATH_TO_SRC` on a verified 2.0.3
  decoded review tree after the normal manifest changes and before direct
  injection. It edits only temporary copies.
* Run `bash direct/tests/run.sh` with Android SDK 36, JDK 17 or newer,
  `DIRECT_TEST_CP` set to the player's absolute debug unit test runtime
  classpath including compiled player classes, Mockito, JUnit and Robolectric,
  and `DIRECT_ROBOLECTRIC_JARS` set to the API 34 instrumented jar directory.
  The protocol test uses the private decoder endpoint with an empty stream.
  It exercises the Binder messages in-process without decoding video.
