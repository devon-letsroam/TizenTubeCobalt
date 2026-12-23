# Shield HDR for TizenTube Cobalt

The signed Android fork uses one Cobalt player. Cobalt requests the media, drives its audio clock and owns captions, controls and quality selection. For an eligible clear HDR track, Cobalt sends compressed video packets to the 64-bit Tegra decoder through shared memory. The decoder renders onto the video surface Cobalt supplies. No second player, media request or host login is needed by the decoder. The two APKs must have the same signer.

## Choose HDR or SDR

Use **TizenTube HDR** with a 4K HDR10 display at 59.94 or 60 Hz. A small WebM capability extension runs in the YouTube TV document. A local capability check loads the decoder library. The GPU and per-video buffers open only for a confirmed VP9 PQ selection. Ordinary SDR uses Cobalt's codec.

After a confirmed picture, supported playback settings display **HDR** beside Quality. In a recognized Quality list, only an explicitly checked row can gain this label. Existing HDR labels are preserved. An offered resolution or a video title alone cannot confirm HDR. The **HDR / SDR** preference controls the next decoder selection. It does not interrupt the current audio clock.

YouTube still decides which tracks to offer. Select 2160p60 when available. The adaptive player can start lower or change resolution. The fork cannot force YouTube to offer a particular track. See [direct playback](tizen-build/direct/README.md) for limitations and protocol tests. Run `node --test qualityTabs.test.cjs direct/tests/webm.test.cjs` inside `tizen-build` for the menu and capability checks.

## Build locally

- Use the Mac Android SDK, Android Studio JBR, build-tools 36.0.0, platform 36, NDK 27.1.12297006 and a private Android debug keystore in the standard location. Keep that key for upgrades.
- Run `./build-player.sh` in this folder. The companion uses the pinned GPLv3 HDRTube revision and patch. The script uses a Python 3 virtual environment, Meson and Ninja to build the ARM64 decoder from FFmpeg n9.1, dav1d 1.5.5 and the included patches. It builds the presenter for both ARM targets. The 32-bit decoder and helper come from a checksum-pinned upstream APK. If that asset changes, review the new release before changing the pin.
- For the Android host, place Apktool 3.0.3 at `tizen-build/apktool.jar` and run `python3 tizen-build/refresh.py`. The tool verifies the official ARM release, applies the Java hook, and builds a separate signed APK in a review directory. The Java stub files serve only as compile-time declarations. The unmodified original app can stay installed.
- Install both outputs using `adb install --no-incremental -r` on the target device. Open TizenTube HDR. Leave the maximum resolution on Auto or 2160p. The standalone app has a separate adaptive playback policy.

## Updates

Re-run the host refresh tool for new Cobalt releases. It checks the APK signer, release checksum and required methods and stops if they change. It never installs automatically. Test playback after upgrading because YouTube can also change its web player. The companion can be upgraded independently. Running `./build-player.sh` again recognizes earlier companion patches in the local Cobalt branch history and checks for conflicting local edits before upgrading. See [the upstream checker](updates/README.md) for Arc metadata changes and HDRTube revisions.

## Playback and limits

The packaged [Tegra decoder](tegra) handles 10-bit VP9 profile 2 with limited-range BT.2020 PQ on a 64-bit Shield, up to 3840×2160 landscape or 2160×3840 portrait. The tested NVIDIA VP9 hardware decoder rejected profile 2. FFmpeg reads the compressed tiles on the CPU and prepares prediction and residual data. Vulkan reconstructs reference pictures, filters edges and draws the final image directly to an RGB10A2 swapchain. Specialized GPU programs handle common single-reference motion blocks and stationary pairs. The CPU can pack all three planes of eligible skipped squares together. The filter skips unchanged pixels and can process isolated edge intersections independently. The app checks the buffer format and BT.2020 PQ dataspace and passes through available mastering and light-level metadata. Highlight detail depends on the supplied video and the TV’s tone mapping. There is no Dolby Vision conversion or SDR-to-HDR effect.

The signed host uses [the single-player controller](tizen-build/direct/single/ShieldHdr.java). The earlier overlay controller and companion transport experiments in the tree are excluded from the refreshed host. Their timing and resolution rules do not apply to direct playback.

## Single-player offline measurements

A Shield TV Pro running Cobalt with local 4K VP9 profile 2 WebM and an Opus track submitted every picture in three runs. The private test display used a simulated PCM output clock because HDMI was asleep. The decoder had already prepared its shaders. Play to first ready picture took 522, 472 and 357 ms. The three clips ran at 60, 59.94 and 60 fps. Each missed two startup deadlines. The strict whole-run check failed, even though every GPU deadline after the first 96 pictures was met in this set. These runs exclude YouTube loading, HDMI negotiation, actual speaker output and the TV's tone mapping.

## Verify the packaged decoder

After building the companion, run `./tegra/build.sh player /path/to/out` for the CPU reference, translator and SPIR-V files. Copy the two executables, all SPIR-V files and a short 10-bit VP9 IVF clip to a temporary working directory on the Shield. Run `./ref sample.ivf --crc` and `./translator sample.ivf --crc` there. Compare every `frame` line across all three visible planes. Run without `--crc` for throughput. The default offscreen benchmark uses a compute color conversion. Set `TR_FRAGMENT=1` when testing the player's final RGB10 fragment stage. The Android player uses the fragment shader in `pq.frag`. The shader preserves quarter-pixel chroma interpolation, uses the BT.2020 non-constant-luminance matrix and rounds RGB10 channels to the nearest code, with ties to even. The calculation stays in the original PQ domain. Run `python3 tegra/ncl_test.py` to check the matrix and rounding against rational arithmetic. The optional `TR_TRACE=1` per-frame timings can be analyzed with `tegra/budget.py`. The JNI smoke test in `TegraVp9.java` also exercises flush, output lifetime and reopen.

For actual playback use `adb logcat -s ShieldHDR:I HDRTube:W` to check source, drift, buffer, dropped frames and surface submissions. Use `dumpsys SurfaceFlinger` for the visible source crop, dataspace and active color mode. Find the exact video layer name using `dumpsys SurfaceFlinger --list`. Measure the second timestamp column of `dumpsys SurfaceFlinger --latency "layer name"`, excluding zero, pending and repeated samples. Check the TV's HDR indicator separately.

On the Shield TV Pro, all 424 visible YUV frame checksums across two 4K recordings, one 1440p live capture and two synthetic stress clips matched the CPU reference. The PQ shader matched a separate RGB reference across all 2,963,865,600 pixels in those frames and 18 synthetic 4K test patterns, including near-ties, neutrals and saturated colors. These checks sample the image before TV processing.

### Earlier timing checks and experimental paths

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
