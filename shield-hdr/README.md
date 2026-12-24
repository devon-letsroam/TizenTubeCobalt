# Shield HDR for TizenTube Cobalt

Install **TizenTube-HDR.apk** on the 64-bit Shield TV Pro. It contains Cobalt and its private ARM64 decoder. The stock TizenTube app can stay installed. The fork has a separate application ID and keeps its own settings and sign-in across updates signed with the same key.

Cobalt runs one player. It requests audio and video, owns the playback clock and handles the remote, captions and menus. For a verified clear HDR track the fork passes compressed packets through shared memory to its own decoder process. The decoder draws into Cobalt’s existing video surface. Playback needs no second app, external server or PC.

## Choose HDR or SDR

Use the Shield’s 3840×2160 display mode at 59.94 or 60 Hz with HDR10 support. Set TizenTube’s maximum resolution to Auto or 2160p.

- **HDR** allows a real 10-bit VP9 Profile 2 BT.2020 PQ video and matching audio. Recordings, supported live streams and Shorts use the highest compatible original HDR resolution up to 2160p60. A 1440p upload plays at 1440p. The decoder keeps the source cadence.
- **SDR** leaves playback with Cobalt. The preference takes effect at the next selection. The stock app is independent.
- **Quality** can show HDR after the decoder queues a picture. A title or a resolution alone cannot turn the label on. Check the TV’s HDR indicator to confirm the final display mode.

The hook checks the active video for HDR signals. Titles are hints. If a video only has SDR tracks, is encrypted, or lacks a compatible track pair, stock playback continues. See [direct playback](tizen-build/direct/README.md) for supported streams, fallback and tests.

## Build locally

The Mac build uses Android Studio JBR, SDK platform 36, build-tools 36.0.0, NDK 27.1.12297006 and the existing Android debug keystore. Keep that key private and use it for future upgrades. Place Apktool 3.0.3 at `tizen-build/apktool.jar`. Run these commands from `shield-hdr`.

```sh
./build-player.sh
python3 tizen-build/refresh.py
```

The first step prepares the pinned HDRTube source with `player.patch`, builds the native decoder and compiles Kotlin. The second checks the upstream ARM64 release, merges the decoder, verifies the signed APK and prints the output path. Install only that file with `adb install --no-incremental -r PATH_TO_TizenTube-HDR.apk`.

For an already patched checkout use `./build-local.sh --player PATH` followed by `python3 tizen-build/refresh.py --player PATH`. With the Gradle, Meson, Ninja and native source caches populated, add `--offline` to the build step and `--offline PREVIOUS_REVIEW_DIRECTORY` to the refresh step.

## Updates

Run `python3 updates/check.py` to compare the [upstream sources](updates/README.md). A refresh checks the release digest, APK signer and media bridge layout. A new Cobalt version requires a reviewed pin. The build keeps the decoder code separate from upstream changes and leaves the installed app alone. Test playback after each upgrade since YouTube also changes its web player.

## Playback and limits

The packaged [Tegra decoder](tegra) handles 10-bit VP9 profile 2 with limited-range BT.2020 PQ on a 64-bit Shield, up to 3840×2160 landscape or 2160×3840 portrait. The tested NVIDIA VP9 hardware decoder rejected profile 2. FFmpeg reads the compressed tiles on the CPU and prepares prediction and residual data. Vulkan reconstructs reference pictures, filters edges and draws the final image directly to an RGB10A2 swapchain. Specialized GPU programs handle common single-reference motion blocks and stationary pairs. The CPU can pack all three planes of eligible skipped squares together. The filter skips unchanged pixels and can process isolated edge intersections independently. The app checks the buffer format and BT.2020 PQ dataspace and passes through available mastering and light-level metadata. Highlight detail depends on the supplied video and the TV’s tone mapping. There is no Dolby Vision conversion or SDR-to-HDR effect.

The signed host uses [the single-player controller](tizen-build/direct/single/ShieldHdr.java). The earlier overlay controller and companion transport experiments in the tree are excluded from the refreshed host. Their timing and resolution rules do not apply to direct playback.

## Single-player offline measurements

On a Shield TV Pro at 3840×2160 and 59.94 Hz, an isolated Cobalt test played repeating VP9 Profile 2 WebM clips with a silent AAC track on the normal video surface. Android reported BT.2100 PQ. The CPU could prepare up to twelve pictures while the GPU submission queue held at most two reconstructions. Background Android TV channel updates remained enabled.

| Local source | Time from first picture | Displayed fps | Missed refreshes | Longest interval |
|---|---:|---:|---:|---:|
| 4K mixed 60 and 59.94 fps, 20-second loop | 740.11 s | 59.932 | 6 | 50.11 ms |
| 4K at 59.94 fps, including a channel refresh | 341.99 s | 59.937 | 1 | 33.55 ms |
| Same 59.94 fps clip, another refresh and experimental menu timing | 437.89 s | 59.915 | 11 | 50.13 ms |
| 4K at 60 fps, first motion pattern | 36.50 s | 59.858 | 3 | 67 ms |
| 4K at 60 fps, second motion pattern | 37.62 s | 59.860 | 3 | 33 ms |

The mixed run displayed 44,357 pictures. Four missed refreshes occurred in the first second and two later. The final 595.2 seconds had no missed refreshes. Android deferred the channel update until after the mixed run. The two separate 59.94 fps runs included a channel update, with one and nine misses respectively during the background work. The decoder reported zero skips in all three long runs. A visible Cobalt menu adds display composition work and can still reduce the sustained rate.

An isolated page also played local 720×1280, 1080×1920 and 2160×3840 portrait clips through the format checks used for Shorts. All three reached PQ and held 59.94 fps after the first second. The 2160×3840 clip exercised the fallback when the browser rejected the original size query. The real Shorts feed and transitions between videos still need an online test.

These figures use overlapping SurfaceFlinger samples from a warmed decoder. They exclude the optional black PQ buffer and stop at the end of playback. A source at exactly 60 fps supplies about one more frame than a 59.94 Hz screen can show every 16.7 seconds. Display cadence and source frame drops are separate measurements. Live YouTube selection, network delays, audible sync, HDMI negotiation and panel tone mapping require separate checks.

## Verify the packaged decoder

After building the decoder, run `./tegra/build.sh player /path/to/out` for the CPU reference, translator and SPIR-V files. Copy the two executables, all SPIR-V files and a short 10-bit VP9 IVF clip to a temporary working directory on the Shield. Run `./ref sample.ivf --crc` and `./translator sample.ivf --crc` there. Compare every `frame` line across all three visible planes. Run without `--crc` for throughput. The default offscreen benchmark uses a compute color conversion. Set `TR_FRAGMENT=1` when testing the player's final RGB10 fragment stage. The Android player uses the fragment shader in `pq.frag`. The shader preserves quarter-pixel chroma interpolation, uses the BT.2020 non-constant-luminance matrix and rounds RGB10 channels to the nearest code, with ties to even. The calculation stays in the original PQ domain. Run `python3 tegra/ncl_test.py` to check the matrix and rounding against rational arithmetic. The optional `TR_TRACE=1` per-frame timings can be analyzed with `tegra/budget.py`. The JNI smoke test in `TegraVp9.java` also exercises flush, output lifetime and reopen.

During playback use `adb logcat -s ShieldHDR:I` to check PQ startup and the counts of queued, skipped and missed pictures. Use `dumpsys SurfaceFlinger` for the visible source crop, dataspace and active color mode. Find the exact video layer name using `dumpsys SurfaceFlinger --list`. Measure the second timestamp column of `dumpsys SurfaceFlinger --latency "layer name"`, excluding zero, pending and repeated samples. Check the TV's HDR indicator separately.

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
