# Shield HDR for TizenTube Cobalt

The Android fork keeps Cobalt's playback controls, audio, captions and timeline. The separate HDR Tube package checks the current public YouTube video and draws video into a second Android surface. Both apps must be signed with the same local key. The decoder receives a video ID and playback timing, without YouTube account credentials. This requires an additional media stream and extra bandwidth.

## Choose HDR or SDR

In **TizenTube HDR**, the regular playback menu stays in place on SDR videos. When the companion finds an eligible HDR source, open playback settings and choose **HDR / SDR**. The plugin appends the same two choices below the existing resolutions in supported Quality menus. Each original resolution keeps its index, action and focus behavior. Back and remote keys still belong to Cobalt.

The checkmark shows the saved preference. **Playing now** identifies the active picture. While the player prepares HDR, you may still see SDR. Once a synchronized HDR picture is ready, a supported Quality row shows its source size and nominal frame rate, such as **2160p60 HDR**. Use frame timing to measure actual playback speed. Choosing SDR closes the extra video layer. Choosing HDR retries this video after a fallback. The preference carries across videos.

The default build listens for navigation and media events. A watch page or Shorts route may need a brief position check and a background metadata lookup to identify HDR. Browsing and ordinary SDR playback have no recurring JavaScript checks, custom menu, extra video surface or shader startup. The plugin removes its menu hook on exit. Unknown popup formats keep their original commands. The companion cannot access Cobalt’s login. If the separate stream needs authentication, Cobalt keeps playing its own stream.

Run `node --test qualityTabs.test.cjs rangeState.test.cjs` from `tizen-build` to exercise the menu commands.

To exercise the Android hook with Robolectric, run this after building the player.

```sh
cd shield-hdr/player
./gradlew -I ../tizen-build/tests/bridge.init.gradle -Dshield.bridge="$PWD/../tizen-build" \
  :app:testDebugUnitTest --tests dev.cobalt.coat.BridgeLifecycleTest
```

The lifecycle checks cover key handling, SDR inactivity, source changes, missing page callbacks, stale decoder signals and surface recovery. The Shield ran 432 combinations of settings commands with a saved TizenTube resolver in Cobalt. A further 1,160 paired menu cases across three runs checked command targets and focus, including when both extensions are present. These tests use local fixtures. Verify the current YouTube layout on the target device after updates.

## Build locally

- Use the Mac Android SDK, Android Studio JBR, build-tools 36.0.0, platform 36, NDK 27.1.12297006 and a private Android debug keystore in the standard location. Keep that key for upgrades.
- Run `./build-player.sh` in this folder. The companion uses the pinned GPLv3 HDRTube revision and patch. The script uses a Python 3 virtual environment, Meson and Ninja to build the ARM64 decoder from FFmpeg n9.1, dav1d 1.5.5 and the included patches. It builds the presenter for both ARM targets. The 32-bit decoder and helper come from a checksum-pinned upstream APK. If that asset changes, review the new release before changing the pin.
- For the Android host, place Apktool 3.0.3 at `tizen-build/apktool.jar` and run `python3 tizen-build/refresh.py`. The tool verifies the official ARM release, applies the Java hook, and builds a separate signed APK in a review directory. The Java stub files serve only as compile-time declarations. The unmodified original app can stay installed.
- Install both outputs using `adb install --no-incremental -r` on the target device. Open TizenTube HDR. Leave the maximum resolution on Auto or 2160p. The standalone app has a separate adaptive playback policy.

## Updates

Re-run the host refresh tool for new Cobalt releases. It checks the APK signer, release checksum and required methods and stops if they change. It never installs automatically. Test playback after upgrading because YouTube can also change its web player. The companion can be upgraded independently. Running `./build-player.sh` again recognizes earlier companion patches in the local Cobalt branch history and checks for conflicting local edits before upgrading. See [the upstream checker](updates/README.md) for Arc metadata changes and HDRTube revisions.

## Playback and limits

The packaged [Tegra decoder](tegra) handles 10-bit VP9 profile 2 with limited-range BT.2020 PQ on a 64-bit Shield, up to 3840×2160 landscape or 2160×3840 portrait. The tested NVIDIA VP9 hardware decoder rejected profile 2. FFmpeg reads the compressed tiles on the CPU and prepares prediction and residual data. Vulkan reconstructs reference pictures, filters edges and draws the final image directly to an RGB10A2 swapchain. Specialized GPU programs handle common single-reference motion blocks and stationary pairs. The CPU can pack all three planes of eligible skipped squares together. The filter skips unchanged pixels and can process isolated edge intersections independently. The app checks the buffer format and BT.2020 PQ dataspace and passes through available mastering and light-level metadata. Highlight detail depends on the supplied video and the TV’s tone mapping. There is no Dolby Vision conversion or SDR-to-HDR effect.

Cobalt keeps its original picture, audio and timeline during startup. A supported HDR track lets the companion prepare GPU programs while the playlist loads. The private cache is checked against the device and driver. An update can reuse compatible programs. A cache miss triggers a rebuild. The player releases per-video buffers on close.

For eligible indexed sources or a verified HLS opening segment, the decoder can prepare frame zero while Cobalt is still loading. At 4K it reserves eleven pictures in parallel with command setup. At most two reconstructions can queue ahead of the HDR draw. The renderer can submit up to 87 ms early while preserving Cobalt’s display timestamp. Its 90 ms window holds up to six 60 Hz pictures. A cold start may skip final RGB draws for up to 3.3 seconds on the hidden layer while still decoding every reference. After that refill, the player requires a fresh timing sample and at least four queued pictures. The first verified picture prompts an immediate clock check. Changing the video or leaving playback invalidates that signal.

- Recordings require an actual 3840×2160 HDR track and 4K display by default. For matching 59.94 or 60 fps VP9 HLS, the player can decode from a nearby keyframe while hidden, then join the current segment. If it falls behind, it can try the next boundary. The player checks picture timing against Cobalt before switching the visible layer. A brief pause holds the picture without a keyframe jump. After a seek, a short decode from the preceding keyframe can avoid waiting for the next segment. Small timing changes adjust the picture clock gradually. The initial handoff has an 18-second active playback budget across recording retries. Indexed DASH is available if the playlist is missing or startup fails.
- Shorts on an explicit Shorts route use the highest indexed HDR resolution within the configured cap and 4K pixel budget. Portrait and square sources keep their orientation and aspect ratio. If several players are present the hook waits for one unambiguous active video. The TV app must expose an identifiable Shorts route and an accessible HDR track.
- Live playback selects the highest available resolution up to 2160p. It looks for HDR at that resolution. Numbered WebM segments follow the broadcast clock, including a possible partial first segment. At the beginning of a complete five-second 4K60 segment, the player can start decoding from its keyframe and catch up while hidden. This requires normal speed, a confirmed PQ track and a segment behind the live edge. If the start is too late or the segment is unavailable, the next suitable keyframe remains the fallback. If the time and segment number on a long-running broadcast have drifted apart by more than a segment, the player anchors a recent window of up to 15 minutes to the server clock. Seeking before that window returns playback to Cobalt. The Tegra path also handles native 1440p and 1080p PQ broadcasts. For live playback those sizes apply when the broadcast has no higher supported resolution. A new signed URL can replace a stale one only when the track and sequence timing still match. When the live buffer is low, the loader can read ahead by one published segment, keeping about 8 MiB at most in memory for this request. Pausing releases this pending download. The HLS fallback follows its own live edge.
- When HDR cannot stay synchronized, Cobalt's adaptive stream remains available. A live interruption or replaced video surface can trigger a retry. Each HDR status belongs to one playback session so a late response cannot reveal another video's surface. A quality label or HDMI mode alone cannot establish the source size, display cadence or final TV tone mapping.
- The optional experimental detail setting in HDR Tube combines hardware-decoded 4K SDR and 720p PQ. It is disabled by default and excluded from the results below.

## Current offline results

On a Shield TV Pro with the TV asleep, ten local playbacks ran alongside 4K SDR hardware decoding and simulated menu activity. Across the ten runs, all 22,639 measured HDR frames met the offscreen deadlines after the layers switched. The sources ran at 59.94 or 60 fps. This test uses local media with test PQ metadata and a simulated browser clock. It excludes YouTube requests, HDMI switching, TV processing and real remote navigation. It counts only frames after the player declares HDR ready. Startup can still include skipped draws on the hidden layer.

| Input | Resolution | Time to HDR | Frames on time |
| --- | --- | --- | --- |
| Two recordings | 2160p | 369 and 831 ms | 6,054 |
| Two stress clips | 2160p | 1,102 and 2,798 ms | 5,946 |
| Numbered live replays | 1080p, 1440p, 2160p | 1,424, 2,934 and 2,864 ms | 4,667 |
| Vertical clips | 1080p, 1440p, 2160p | 836, 276 and 278 ms | 5,972 |

Times start when the simulated browser starts playing. For live replays and the 1080p vertical clip, the clock ran from session start. Live startup depends on the position of the next usable keyframe. These measurements describe individual runs.

## Verify the packaged decoder

After building the companion, run `./tegra/build.sh player /path/to/out` for the CPU reference, translator and SPIR-V files. Copy the two executables, all SPIR-V files and a short 10-bit VP9 IVF clip to a temporary working directory on the Shield. Run `./ref sample.ivf --crc` and `./translator sample.ivf --crc` there. Compare every `frame` line across all three visible planes. Run without `--crc` for throughput. The default offscreen benchmark uses a compute color conversion. Set `TR_FRAGMENT=1` when testing the player's final RGB10 fragment stage. The Android player uses the fragment shader in `pq.frag`. The shader preserves quarter-pixel chroma interpolation, uses the BT.2020 non-constant-luminance matrix and rounds RGB10 channels to the nearest code, with ties to even. The calculation stays in the original PQ domain. Run `python3 tegra/ncl_test.py` to check the matrix and rounding against rational arithmetic. The optional `TR_TRACE=1` per-frame timings can be analyzed with `tegra/budget.py`. The JNI smoke test in `TegraVp9.java` also exercises flush, output lifetime and reopen.

For actual playback use `adb logcat -s ShieldHDR:I HDRTube:W` to check source, drift, buffer, dropped frames and surface submissions. Use `dumpsys SurfaceFlinger` for the visible source crop, dataspace and active color mode. Find the exact video layer name using `dumpsys SurfaceFlinger --list`. Measure the second timestamp column of `dumpsys SurfaceFlinger --latency "layer name"`, excluding zero, pending and repeated samples. Check the TV's HDR indicator separately.

On the Shield TV Pro, all 424 visible YUV frame checksums across two 4K recordings, one 1440p live capture and two synthetic stress clips matched the CPU reference. The PQ shader matched a separate RGB reference across all 2,963,865,600 pixels in those frames and 18 synthetic 4K test patterns, including near-ties, neutrals and saturated colors. These checks sample the image before TV processing.

### Earlier timing checks

In a separate timed decoder test, a 32-bit client passed compressed VP9 packets to the signed 64-bit companion via shared memory. The harder 4K clip repeated for 1,800 frames at 60 Hz with a simulated audio clock and 25 ms of advance notice. All 1,800 RGB10A2 buffers met their target using the GPU completion fences. See [the clock test](tegra/clock-test/README.md) to repeat it. The test excludes YouTube, audio, SurfaceFlinger composition and HDMI. With the display initialization change, a second cold start met all 2,400 deadlines and took 597 ms to reach the first acquired buffer. Synthetic stress clips have produced occasional late frames, even at an average of 60 fps. For example, at 25 ms of advance notice the grain clip missed 5 of 1,944 targets by up to 2.36 ms in one run.

After limiting queued reconstructions, the same synthetic grain test with the signed player and 25 ms of advance notice met all 2,808 targets at 59.94 fps. The tightest margin was 3.84 ms. A 4K recording met 2,400 of 2,400 targets at 60 fps. The raw decoder and a complete player have different costs.

In a separate offline playback check, the Shield replayed local packets with test PQ metadata and a simulated playback clock. A concurrent hardware decoder processed a second 4K SDR stream. Two 4K recordings met all 2,289 and 2,037 deadlines after their respective 556 ms and 370 ms handoffs. A repeating synthetic grain sequence with an unusually frequent keyframe fell to 50.8 fps with both streams active and lost HDR qualification. The same sequence running alone met 2,569 of 2,569 deadlines. These tests leave the display off.

After splitting the filter passes and adjusting startup, the same offscreen playback setup met 16,460 of 16,460 measured deadlines **after** handoff across the following seven runs. The device was asleep. The test included concurrent 4K SDR decoding and a simulated menu event. The two recordings and two stress clips use a local HLS fixture. The live cases replay numbered WebM segments locally. The times for recordings start when the simulated browser clock begins moving. Live times start when the session opens.

| Local input | Handoff | Measured rate | Frames on time |
| --- | ---: | ---: | ---: |
| 4K city recording | 1.747 s | 60.00 fps | 3,474 |
| Second 4K recording | 1.193 s | 59.94 fps | 2,479 |
| 4K synthetic grain | 4.622 s | 59.94 fps | 3,569 |
| Second 4K stress clip | 0.642 s | 60.00 fps | 2,294 |
| 2160p live replay | 3.024 s | 60.00 fps | 2,338 |
| 1440p live replay | 3.053 s | 60.00 fps | 1,196 |
| 1080p live replay | 1.513 s | 60.00 fps | 1,110 |

The grain clip needed 223 skipped hidden draws on this run. Varying the initial hold on the same clip gave handoffs between 0.37 and 7.59 seconds. In a separate unpaced decoder test with fragment output, the two 4K recordings averaged 80.33 and 105.92 fps after warmup. The synthetic clips reached 67.17 and 70.72 fps. Those figures exclude Cobalt, presentation pacing, network and audio.

A separate test on the Shield fetched a real 2160p60 PQ live broadcast through the normal companion network path. With concurrent hardware 4K SDR decode, a simulated Cobalt clock and a simulated menu signal, the player reached the HDR handoff in 3.05 seconds. All 8,833 measured frames after that point completed on time in a 150-second run. With live read-ahead enabled in a later 150-second run, all 8,746 frames after a 4.22-second handoff met their target. At a requested delay of 6.9 seconds from the reported live edge, all 8,520 measured frames after a 3.00-second handoff met their target in a 145-second test. See [the stream test](tegra/stream-test/README.md) to repeat the measurement. This measures offscreen buffer delivery. Cobalt browser rendering, actual audio and the HDMI output still require a foreground test.

Visible playback was measured separately. One 509-frame sample of visible 1440p HDR video measured 59.94 fps. A separate silent 4K HDR loop using the fragment output stage measured 59.24 fps over 509 frames with six missed refreshes. Neither short test guarantees sustained 4K60 in Cobalt. Busy scenes and menus can still slow playback and cause an automatic return to Cobalt.

The companion also exposes a signature-restricted clear VP9 decoder endpoint to the fork. A client can supply compressed samples with verified PQ metadata, an output surface and per-frame deadlines. The display worker can draw a frame in advance. It reports the first output after display preparation to keep the initial GPU startup cost off the playback clock. Only a matching release queues the picture for presentation. A seek or discard retires the draw before reusing the buffer. The normal host build uses the video-only follower. The [optional Cobalt adapter](tizen-build/direct/README.md) uses this endpoint for an existing compatible selection in a separate review build. It cannot guarantee that YouTube offers or selects that format.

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
