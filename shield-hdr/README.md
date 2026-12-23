# Shield HDR for TizenTube Cobalt

The Android fork keeps Cobalt's playback controls, audio, captions and timeline. The separate HDR Tube package checks the current public YouTube video and draws video into a second Android surface. Both apps must be signed with the same local key. The decoder receives a video ID and playback timing, without YouTube account credentials. This requires an additional media stream and extra bandwidth.

## Build locally

- Use the Mac Android SDK, Android Studio JBR, build-tools 36.0.0, platform 36, NDK 27.1.12297006 and a private Android debug keystore in the standard location. Keep that key for upgrades.
- Run `./build-player.sh` in this folder. The companion uses the pinned GPLv3 HDRTube revision and patch. The script uses a Python 3 virtual environment, Meson and Ninja to build the ARM64 decoder from FFmpeg n9.1, dav1d 1.5.5 and the included patches. It builds the presenter for both ARM targets. The 32-bit decoder and helper come from a checksum-pinned upstream APK. If that asset changes, review the new release before changing the pin.
- For the Android host, place Apktool 3.0.3 at `tizen-build/apktool.jar` and run `python3 tizen-build/refresh.py`. The tool verifies the official ARM release, applies the Java hook, and builds a separate signed APK in a review directory. The Java stub files serve only as compile-time declarations. The unmodified original app can stay installed.
- Install both outputs using `adb install --no-incremental -r` on the target device. Open TizenTube HDR. Leave the maximum resolution on Auto or 2160p. The standalone app has a separate adaptive playback policy.

## Updates

Re-run the host refresh tool for new Cobalt releases. It checks the APK signer, release checksum and required methods and stops if they change. It never installs automatically. Test playback after upgrading because YouTube can also change its web player. The companion can be upgraded independently. See [the upstream checker](updates/README.md) for Arc metadata changes and HDRTube revisions.

## Limits

A 4K HDMI mode does not establish 4K source playback. The plugin checks timing before revealing the HDR layer. The Shield's VP9 hardware supports profile 0, so YouTube 10-bit streams need software decoding. Live playback depends on the WebM segments and HLS variants provided. Some public streams expose only SDR. HDR10 display mapping remains TV dependent.

## Playback policy

For recordings the embedded player requires a 3840×2160 source and display by default. It preloads HDR while Cobalt continues playing. For 4K60 VP9 HDR recordings, the player can pin an equivalent 59.94 or 60 fps HLS rendition at the same resolution, bit depth, primaries and transfer. It starts at a whole segment and waits for the Cobalt clock. If the playlist is unavailable, or HLS fails before producing a picture, the player can use the original indexed DASH source. This change addresses startup delays only. If the timing check fails, Cobalt keeps its own adaptive video and may select SDR or a lower resolution. This cannot guarantee sustained 4K60. For live broadcasts it selects the highest native resolution up to 2160p and looks for HDR at that resolution. The WebM path accounts for a partial initial segment, starts on a keyframe and follows Cobalt's broadcast clock. The HLS fallback follows its own live edge and may differ from the Cobalt timeline. The standalone player keeps HLS audio. Live sync and frame rate can vary across streams.

The optional experimental detail setting in HDR Tube pairs hardware-decoded 4K SDR frames with matching 720p PQ frames for high frame rate recordings. This approximates highlight detail and adds a third simultaneous stream. It is off by default. Neither this experiment nor full software decoding sustained 60 fps in Shield testing.

For a playback check, inspect `adb logcat -s ShieldHDR:I HDRTube:W HdrTubeDirect:I` for frame rate, drift and buffer dimensions. Check the current color mode in `adb shell dumpsys SurfaceFlinger` and the TV's HDR indicator separately. A PQ buffer can exist during preloading while the display is still SDR.

## Tegra rendering and tests

The released NVIDIA VP9 decoder on the tested Shield rejected a small 10-bit profile 2 sample. The software decoder still produces the 10-bit picture. On Tegra, the GL renderer exposes the original chroma textures to hardware linear filtering via normalized views, without making extra copies. The ARM64 build tunes VP9 motion copies, compound prediction and loop filtering. For 10-bit frame-parallel VP9, it skips coefficient statistics that the decoder never uses for probability adaptation. On the supported 10-bit 4:2:0 sizes FFmpeg can decode into cached, host-visible Vulkan memory. A semaphore makes CPU writes visible to GL, which samples luma in place and transfers the two chroma planes. The decoder retains the frame until rendering finishes. Logcat reports `Vulkan shared VP9` on success. Other paths use a fenced upload buffer or separate plane uploads. The presenter returns pending display fences to Android on timeout and clears stale render targets on size changes. The original integer shader remains the fallback for devices without texture views. Filtering can differ by a few 10-bit code values.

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

## Shield TV Pro results

The tested Android 11 Shield identified its GPU as Tegra X1 rev B. In a 20-trial offscreen run, median upload plus draw was 20.75 ms with integer sampling, 20.61 ms with normalized chroma views and 16.25 ms with mapped luma. The two filtered paths produced identical pixels. Their largest difference from integer sampling was two 10-bit RGB code values. These numbers exclude compressed decoding and HDMI presentation. The motion probe measured 6.93 ms median over ten synthetic luma frames in a separate run.

On a 120-frame moving 4K60 sample, eight sampled RGB10 frames matched the ordinary upload path exactly. With Cobalt paused the shared-memory run measured 28.5–29.9 fps overall and 30.9–31.5 fps after warmup. With Cobalt playing, runs measured 22.5–23.7 fps overall. Five frames in the separate motion test matched all 49,760,512 tested 10-bit predictions. They covered about 70–88% of the samples per picture and took 4.2–10.1 ms for prediction alone.

The hybrid decoder processed 1,204,730,880 predicted samples across 129 coded frames of the 4K clip. All 120 displayed frame checksums matched the ordinary decoder on all three planes. The 1440p live sample also matched across 110 displayed frames. With Cobalt playing, 4K hybrid throughput was 12.2 fps overall with verification disabled. Waiting for dependencies and sharing the GPU with display work outweighed the CPU savings.

During a separate real playback check on Osaka Night Drive, the 4K60 HLS source produced the first 3840×2160 10-bit PQ picture after about three seconds. The player decoded 17.1 and 12.3 fps and drew 8.6 and 5.2 fps in consecutive windows. Picture lag reached 3.1 seconds. The player kept the original video visible.

The live player selected a 2560×1440 60 fps PQ broadcast and used shared VP9 memory. It decoded about 38 fps and presented 19 and 7 fps in two consecutive windows. The timing check left Cobalt visible in SDR. Neither playback check sustained 60 fps HDR.
