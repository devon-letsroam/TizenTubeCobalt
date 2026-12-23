# Shield HDR for TizenTube Cobalt

The Android fork keeps Cobalt's playback controls, audio, captions and timeline. The separate HDR Tube package checks the current public YouTube video and draws video into a second Android surface. Both apps must be signed with the same local key. The decoder receives a video ID and playback timing, without YouTube account credentials. This requires an additional media stream and extra bandwidth.

## Build locally

- Use the Mac Android SDK, Android Studio JBR, build-tools 36.0.0, platform 36, NDK 27.1.12297006 and a private Android debug keystore in the standard location. Keep that key for upgrades.
- Run `./build-player.sh` in this folder. The companion uses the pinned GPLv3 HDRTube revision and patch. Native libraries come from the checksum-pinned upstream APK. If that asset changes, review the new release before changing the pin.
- For the Android host, place Apktool 3.0.3 at `tizen-build/apktool.jar` and run `python3 tizen-build/refresh.py`. The tool verifies the official ARM release, applies the Java hook, and builds a separate signed APK in a review directory. The Java stub files serve only as compile-time declarations. The unmodified original app can stay installed.
- Install both outputs using `adb install --no-incremental -r` on the target device. Open TizenTube HDR. Leave the maximum resolution on Auto or 2160p. The standalone app has a separate adaptive playback policy.

## Updates

Re-run the host refresh tool for new Cobalt releases. It checks the APK signer, release checksum and required methods and stops if they change. It never installs automatically. Test playback after upgrading because YouTube can also change its web player. The companion can be upgraded independently. See [the upstream checker](updates/README.md) for Arc metadata changes and HDRTube revisions.

## Limits

A 4K HDMI mode does not establish 4K source playback. The plugin checks timing before revealing the HDR layer. The Shield's VP9 hardware supports profile 0, so YouTube 10-bit streams need software decoding. Live playback depends on the WebM segments and HLS variants provided. Some public streams expose only SDR. HDR10 display mapping remains TV dependent.

## Playback policy

For recordings the embedded player requires a 3840×2160 source and display by default. It preloads HDR while Cobalt continues playing. If the timing check fails, Cobalt keeps its own adaptive video and may select SDR or a lower resolution. This cannot guarantee sustained 4K60. For live broadcasts it selects the highest native resolution up to 2160p and looks for HDR at that resolution. The WebM path accounts for a partial initial segment, starts on a keyframe and follows Cobalt's broadcast clock. The HLS fallback follows its own live edge and may differ from the Cobalt timeline. The standalone player keeps HLS audio. Live sync and frame rate can vary across streams.

The optional experimental detail setting in HDR Tube pairs hardware-decoded 4K SDR frames with matching 720p PQ frames for high frame rate recordings. This approximates highlight detail and adds a third simultaneous stream. It is off by default. Neither this experiment nor full software decoding sustained 60 fps in Shield testing.

For a playback check, inspect `adb logcat -s ShieldHDR:I HDRTube:W HdrTubeDirect:I` for frame rate, drift and buffer dimensions. Check the current color mode in `adb shell dumpsys SurfaceFlinger` and the TV's HDR indicator separately. A PQ buffer can exist during preloading while the display is still SDR.

## Tegra rendering and tests

The released NVIDIA VP9 decoder on the tested Shield rejected a small 10-bit profile 2 sample. The software decoder still produces the 10-bit picture. On Tegra, the GL renderer exposes the original chroma textures to hardware linear filtering via normalized views, without making extra copies. The render thread copies into a write-only mapped buffer and passes the luma plane to the shader directly. A GPU fence protects reuse. If that path is unavailable or the slot is busy, the player falls back to uploading individual planes. The original integer shader remains the fallback for devices without texture views. Filtering can differ by a few 10-bit code values.

The standalone GPU tests run offscreen with the Android NDK and an authorized Shield. Run these from this directory, supplying the target serial and ADB server port.

- `gpu-probe/chroma.sh ./player SERIAL PORT` compares integer sampling, hardware chroma filtering and mapped luma at 3840×2160. It measures frame upload and drawing separately from drawing alone and checks RGB differences.
- `gpu-probe/run.sh SERIAL PORT` tests a compute shader for single-reference VP9 luma prediction on synthetic 16×16 motion commands. The probe checks CPU reference values at the edges and across the image. It omits entropy decoding, inverse transforms, residuals, chroma, in-loop filtering and display. This kernel is experimental and separate from playback.
- `gpu-probe/mapped.sh SERIAL PORT` and `gpu-probe/ahb.sh SERIAL PORT` check CPU read and write costs plus GPU correctness on persistent GL memory and Android hardware buffers respectively. The player keeps CPU references in cached decoder memory because mapped memory performs poorly on tiled reads.

These tests use synthetic inputs. Use the display and dropped-frame checks above for actual playback.

## Shield TV Pro results

The tested Android 11 Shield identified its GPU as Tegra X1 rev B. In a 20-trial offscreen run, median upload plus draw was 20.75 ms with integer sampling, 20.61 ms with normalized chroma views and 16.25 ms with mapped luma. The two filtered paths produced identical pixels. Their largest difference from integer sampling was two 10-bit RGB code values. These numbers exclude compressed decoding and HDMI presentation. The motion probe measured 6.93 ms median over ten synthetic luma frames in a separate run.

The player found a 2560×1440 60 fps PQ live broadcast and aligned its clock within 22 ms, but the HDR layer rendered 7.6–11.4 fps over two sampling windows. The player kept the original SDR video visible. The GPU measurements do not establish smooth 4K60 HDR playback.
