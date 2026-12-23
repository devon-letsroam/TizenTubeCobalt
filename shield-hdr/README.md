# Shield HDR for TizenTube Cobalt

The Android fork keeps Cobalt's playback controls, audio, captions and timeline. The separate HDR Tube package checks the current public YouTube video and draws video into a second Android surface. Both apps must be signed with the same local key. The decoder receives a video ID and playback timing, without YouTube account credentials. This requires an additional media stream and extra bandwidth.

## Choose HDR or SDR

In TizenTube HDR, open playback settings and choose **HDR / SDR**. A pair of native radio buttons selects the preferred range. The same choices appear above the resolutions when YouTube's Quality popup exposes a recognized list. The checkmark shows the saved choice. **Playing now** describes the active video layer, so it can say SDR while HDR is starting or unavailable. Selecting SDR closes the additional layer and leaves Cobalt in control. Selecting HDR retries the current video after a fallback.

The plugin reuses TizenTube's command resolver, panel, list, radio icons, remote focus and Back command. It does not intercept remote keys. An unknown popup is left alone. The menu tests use representative TV commands. Verify the current YouTube layout on the target device after an update. Run `node --test qualityTabs.test.cjs rangeState.test.cjs` from `tizen-build` to exercise the command handlers.

To exercise the Android hook with Robolectric, run this after building the player.

```sh
cd shield-hdr/player
./gradlew -I ../tizen-build/tests/bridge.init.gradle -Dshield.bridge="$PWD/../tizen-build" \
  :app:testDebugUnitTest --tests dev.cobalt.coat.BridgeLifecycleTest
```

The tests cover key handling, preference changes, stale page callbacks and recovery when the video surface disappears.

## Build locally

- Use the Mac Android SDK, Android Studio JBR, build-tools 36.0.0, platform 36, NDK 27.1.12297006 and a private Android debug keystore in the standard location. Keep that key for upgrades.
- Run `./build-player.sh` in this folder. The companion uses the pinned GPLv3 HDRTube revision and patch. The script uses a Python 3 virtual environment, Meson and Ninja to build the ARM64 decoder from FFmpeg n9.1, dav1d 1.5.5 and the included patches. It builds the presenter for both ARM targets. The 32-bit decoder and helper come from a checksum-pinned upstream APK. If that asset changes, review the new release before changing the pin.
- For the Android host, place Apktool 3.0.3 at `tizen-build/apktool.jar` and run `python3 tizen-build/refresh.py`. The tool verifies the official ARM release, applies the Java hook, and builds a separate signed APK in a review directory. The Java stub files serve only as compile-time declarations. The unmodified original app can stay installed.
- Install both outputs using `adb install --no-incremental -r` on the target device. Open TizenTube HDR. Leave the maximum resolution on Auto or 2160p. The standalone app has a separate adaptive playback policy.

## Updates

Re-run the host refresh tool for new Cobalt releases. It checks the APK signer, release checksum and required methods and stops if they change. It never installs automatically. Test playback after upgrading because YouTube can also change its web player. The companion can be upgraded independently. Running `./build-player.sh` again recognizes earlier companion patches in the local Cobalt branch history and checks for conflicting local edits before upgrading. See [the upstream checker](updates/README.md) for Arc metadata changes and HDRTube revisions.

## Playback and limits

The packaged Tegra decoder in [tegra](tegra) handles up to 3840×2160 10-bit VP9 profile 2 with limited-range BT.2020 PQ on 64-bit Shield. The tested NVIDIA VP9 hardware decoder rejected profile 2. FFmpeg reads the compressed tiles on the CPU and prepares prediction and residual data. Vulkan reconstructs reference pictures, filters edges and draws the final image directly to an RGB10A2 swapchain. Specialized GPU programs handle common single-reference motion blocks and stationary pairs. The CPU can pack all three planes of eligible skipped squares together. The filter skips unchanged pixels and can process isolated edge intersections independently. The app checks the buffer format and BT.2020 PQ dataspace and passes through available mastering and light-level metadata. Highlight detail depends on the supplied video and the TV’s tone mapping. There is no Dolby Vision conversion or SDR-to-HDR effect.

The plugin keeps Cobalt playing during startup. For supported 4K60 recordings it can load frame zero while Cobalt is still waiting for its first picture. An initial loading state keeps the clock stopped and preserves the first keyframe retry. A pause during playback cancels that retry. The plugin prepares shaders while the app opens and retains one idle set of GPU programs between videos. An atomic disk cache speeds up later launches. A driver change, corrupt cache or cache eviction triggers a rebuild. The player releases per-video buffers on close. For timed playback the render queue can retain all six 60 Hz pictures in a 90 ms presentation window. It uses the decoder's existing buffers. Untimed output still keeps just the latest picture. The extra layer is opaque so Android can skip drawing the video behind it. Cobalt still owns all input, menus and audio. The Quality row identifies the active HDR source. Its frame rate is the source rate. A 4K60 recording under evaluation is marked as a test.

- Recordings require an actual 3840×2160 HDR track and 4K display by default. For matching 59.94 or 60 fps VP9 HLS, the player can decode from a nearby keyframe while hidden, then join the current segment. If it falls behind, it can try the next boundary. The player checks picture timing against Cobalt before switching the visible layer. A brief pause holds the picture without a keyframe jump. After a seek, a short decode from the preceding keyframe can avoid waiting for the next segment. Small timing changes adjust the picture clock gradually. The initial handoff has an 18-second active playback budget across recording retries. Indexed DASH is available if the playlist is missing or startup fails.
- Live playback selects the highest available resolution up to 2160p. It looks for HDR at that resolution. Numbered WebM segments follow the broadcast clock, including a possible partial first segment. If the time and segment number on a long-running broadcast have drifted apart by more than a segment, the player anchors a recent window of up to 15 minutes to the server clock. Seeking before that window returns playback to Cobalt. A 1440p broadcast stays at 1440p. A new signed URL can replace a stale one only when the track and sequence timing still match. When the live buffer is low, the loader can read ahead by one published segment, keeping about 8 MiB at most in memory for this request. Pausing releases this pending download. The HLS fallback follows its own live edge.
- When HDR cannot stay synchronized, Cobalt's adaptive stream remains available. A live interruption or replaced video surface can trigger a retry. Each HDR status belongs to one playback session so a late response cannot reveal another video's surface. A quality label or HDMI mode alone cannot establish the source size, display cadence or final TV tone mapping.
- The optional experimental detail setting in HDR Tube combines hardware-decoded 4K SDR and 720p PQ. It is disabled by default and excluded from the results below.

## Verify the packaged decoder

After building the companion, run `./tegra/build.sh player /path/to/out` for the CPU reference, translator and SPIR-V files. Copy the two executables, all SPIR-V files and a short 10-bit VP9 IVF clip to a temporary working directory on the Shield. Run `./ref sample.ivf --crc` and `./translator sample.ivf --crc` there. Compare every `frame` line across all three visible planes. Run without `--crc` for throughput. The default offscreen benchmark uses a compute color conversion. Set `TR_FRAGMENT=1` when testing the player's final RGB10 fragment stage. The Android player uses the fragment shader in `pq.frag`. The optional `TR_TRACE=1` per-frame timings can be analyzed with `tegra/budget.py`. The JNI smoke test in `TegraVp9.java` also exercises flush, output lifetime and reopen.

For actual playback use `adb logcat -s ShieldHDR:I HDRTube:W` to check source, drift, buffer, dropped frames and surface submissions. Use `dumpsys SurfaceFlinger` for the visible source crop, dataspace and active color mode. Find the exact video layer name using `dumpsys SurfaceFlinger --list`. Measure the second timestamp column of `dumpsys SurfaceFlinger --latency "layer name"`, excluding zero, pending and repeated samples. Check the TV's HDR indicator separately.

On the Shield TV Pro, all 424 visible YUV frame checksums across two 4K recordings, one 1440p live capture and two synthetic stress clips matched the CPU reference. In a separate timed decoder test, a 32-bit client passed compressed VP9 packets to the signed 64-bit companion via shared memory. The harder 4K clip repeated for 1,800 frames at 60 Hz with a simulated audio clock and 25 ms of advance notice. All 1,800 RGB10A2 buffers met their target using the GPU completion fences. See [the clock test](tegra/clock-test/README.md) to repeat it. The test excludes YouTube, audio, SurfaceFlinger composition and HDMI. With the display initialization change, a second cold start met all 2,400 deadlines and took 597 ms to reach the first acquired buffer. Synthetic stress clips have produced occasional late frames, even at an average of 60 fps. For example, at 25 ms of advance notice the grain clip missed 5 of 1,944 targets by up to 2.36 ms in one run.

A separate test on the Shield fetched a real 2160p60 PQ live broadcast through the normal companion network path. With concurrent hardware 4K SDR decode, a simulated Cobalt clock and a simulated menu signal, the player reached the HDR handoff in 3.05 seconds. All 8,833 measured frames after that point completed on time in a 150-second run. With live read-ahead enabled in a later 150-second run, all 8,746 frames after a 4.22-second handoff met their target. At a requested delay of 6.9 seconds from the reported live edge, all 8,520 measured frames after a 3.00-second handoff met their target in a 145-second test. See [the stream test](tegra/stream-test/README.md) to repeat the measurement. This measures offscreen buffer delivery. Cobalt browser rendering, actual audio and the HDMI output still require a foreground test.

Visible playback was measured separately. One 509-frame sample of visible 1440p HDR video measured 59.94 fps. A separate silent 4K HDR loop using the fragment output stage measured 59.24 fps over 509 frames with six missed refreshes. Neither short test guarantees sustained 4K60 in Cobalt. Busy scenes and menus can still slow playback and cause an automatic return to Cobalt.

The companion also exposes a signature-restricted clear VP9 decoder endpoint to the fork. A client can supply compressed samples with verified PQ metadata, an output surface and per-frame deadlines. The display worker can draw a frame in advance. It reports the first output after display preparation to keep the initial GPU startup cost off the playback clock. Only a matching release queues the picture for presentation. A seek or discard retires the draw before reusing the buffer. The normal host build uses the video-only follower. Registering a candidate codec alone does not guarantee that YouTube selects that stream.

## Earlier GPU experiments

The standalone player can also decode into cached, host-visible Vulkan memory, sample luma in place with GL and transfer two chroma planes. Logcat reports `Vulkan shared VP9` on that path. The integrated translator above reports `VP9 Tegra Vulkan`.

The standalone GPU tests run offscreen with the Android NDK and an authorized Shield. Run these from this directory, supplying the target serial and ADB server port.

- `gpu-probe/chroma.sh ./player SERIAL PORT` compares integer sampling, hardware chroma filtering and mapped luma at 3840×2160. It measures frame upload and drawing separately from drawing alone and checks RGB differences.
- `gpu-probe/run.sh SERIAL PORT` tests a compute shader for single-reference VP9 luma prediction on synthetic 16×16 motion commands. The probe checks CPU reference values at the edges and across the image. It omits entropy decoding, inverse transforms, residuals, chroma, in-loop filtering and display. This kernel is experimental and separate from playback.
- `gpu-probe/mapped.sh SERIAL PORT` and `gpu-probe/ahb.sh SERIAL PORT` check CPU read and write costs plus GPU correctness on persistent GL memory and Android hardware buffers respectively. The player keeps CPU references in cached decoder memory because mapped memory performs poorly on tiled reads.

For a real bitstream, run `gpu-probe/playback.sh ./player SERIAL PORT clip.ivf` after building the companion. Use a short 10-bit VP9 4:2:0 clip at 3840×2160 or 2560×1440, 11–600 packets, one visible frame per packet, at most 64 MiB. The script removes the test binary and clip from the Shield on exit. The renderer assumes limited-range BT.2020 PQ. The test covers decoding, shared memory and a 10-bit framebuffer. It excludes streaming, audio, Cobalt, the TV surface and HDMI. The steady rate omits ten startup frames.

- Add `--compare` to compare every seventeenth RGB10 frame pixel for pixel against ordinary texture uploads. The extra readbacks affect timing.
- Add `--motion` to test a separate compute shader on real motion vectors. A temporary instrumented FFmpeg build supplies decoded references and expected predictors. The GPU checks full 16×16 tiles on single-reference, unscaled inter blocks with regular, smooth or sharp filters. The timer excludes inputs, entropy decoding, residuals, loop filtering, other blocks and presentation. This shader is a diagnostic only.
- Add `--hybrid` to run an experimental two-pass decoder that actually replaces CPU motion prediction for eligible unscaled, single-reference blocks of at least 32×32. The first pass parses instructions and waits for reference frames. Vulkan writes all three prediction planes into the shared frame. After a GPU fence and host cache invalidation, the CPU completes the remaining blocks, residuals and filtering. Later frames use those results as references. The GPU timer measures only submissions with work and includes synchronization with the host. Overall fps includes the entire decode and draw. This experimental path is excluded from the APK.
- Add `--verify` to run the ordinary decoder and the hybrid decoder separately. It compares CRC32C for every visible plane and timestamp, and fails on mismatches or if the clip never exercises GPU prediction. The extra checks affect throughput. These two modes require a Tegra device with cached Vulkan sharing and the verification mode also requires ARM CRC instructions.

Use the display and dropped-frame checks above for actual playback.

## Earlier Shield TV Pro benchmark results

The tested Android 11 Shield identified its GPU as Tegra X1 rev B. In a 20-trial offscreen run, median upload plus draw was 20.75 ms with integer sampling, 20.61 ms with normalized chroma views and 16.25 ms with mapped luma. The two filtered paths produced identical pixels. Their largest difference from integer sampling was two 10-bit RGB code values. These numbers exclude compressed decoding and HDMI presentation. The motion probe measured 6.93 ms median over ten synthetic luma frames in a separate run.

On a 120-frame moving 4K60 sample, eight sampled RGB10 frames matched the ordinary upload path exactly. With Cobalt paused the shared-memory run measured 28.5–29.9 fps overall and 30.9–31.5 fps after warmup. With Cobalt playing, runs measured 22.5–23.7 fps overall. Five frames in the separate motion test matched all 49,760,512 tested 10-bit predictions. They covered about 70–88% of the samples per picture and took 4.2–10.1 ms for prediction alone.

The hybrid decoder processed 1,204,730,880 predicted samples across 129 coded frames of the 4K clip. All 120 displayed frame checksums matched the ordinary decoder on all three planes. The 1440p live sample also matched across 110 displayed frames. With Cobalt playing, 4K hybrid throughput was 12.2 fps overall with verification disabled. Waiting for dependencies and sharing the GPU with display work outweighed the CPU savings.

During a separate real playback check on Osaka Night Drive, the 4K60 HLS source produced the first 3840×2160 10-bit PQ picture after about three seconds. The player decoded 17.1 and 12.3 fps and drew 8.6 and 5.2 fps in consecutive windows. Picture lag reached 3.1 seconds. The player kept the original video visible.

The live player selected a 2560×1440 60 fps PQ broadcast and used shared VP9 memory. It decoded about 38 fps and presented 19 and 7 fps in two consecutive windows. The timing check left Cobalt visible in SDR. Neither playback check sustained 60 fps HDR.
