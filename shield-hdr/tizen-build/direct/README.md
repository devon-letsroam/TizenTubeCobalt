# Cobalt direct VP9 HDR playback

Run `python3 refresh.py` from `tizen-build` to build the single-stream host. The refresh checks the official 2.0.3 ARM media bridge and stops on an unfamiliar version or mismatched method. Update the pinned integration only after reviewing a new upstream build. The controller in `single/ShieldHdr.java` replaces the earlier overlay hook in the packaged host.

## Media path

The local signed companion answers a capability query without starting a player. The activity requires a 3840×2160 HDR10 output at 59.9–60.1 Hz. On the top-level YouTube TV page, the extension allows supported clear WebM queries for 10-bit limited-range VP9 profile 2, 4:2:0 BT.2020 PQ. It checks native support for the equivalent generic VP9 container. It preserves the original WebM initialization segment, color metadata, compressed packets, audio and browser controls. Unsupported, encrypted and conflicting formats keep the platform behavior. If YouTube made its capability choices before the extension loaded, or supplies SDR only, the player may stay in SDR.

The codec factory accepts only explicitly signaled PQ, BT.2020, clear, untunneled VP9. The companion validates actual keyframe dimensions and bit depth. Reconstructed images stay in the decoder process. Cobalt releases them against its audio clock. The host marks HDR active only on a successful picture submission. Flush, error and close reset that signal. A display submission cannot establish final HDMI output or the TV's highlight rendering.

The codec follows Cobalt's selected track. Direct mode supports the tested landscape dimensions up to 3840×2160. Portrait playback and numbered live sources from the earlier independent player require separate verification in Cobalt. No external resolver is used as a fallback. Selecting SDR disables the extension for subsequent selections. The current codec remains intact until Cobalt changes it.

## Earlier test results

A private offline test used Cobalt's 32-bit WebContents and MediaSource
on a Shield with the 64-bit companion. The fixture restricted the script to
an isolated local page and used an offscreen PQ output in place of HDMI.
The exact type was initially rejected. With the extension, one 4K recording
and two 4K stress clips sent 4,139 releases to the decoder with no skipped
pictures. Of 4,133 timed output buffers, 15 missed their target, all in the
first 96 pictures of their runs. Later buffers met their deadlines but
three intervals between them exceeded 25 ms. The strict whole-run timing
check failed on all three clips. This test used silent video with the TV off.
It leaves real audio, YouTube selection and panel output unverified.

## Offline checks

* From `tizen-build`, run `node --test direct/tests/webm.test.cjs` to check
  type negotiation, rollback, encryption and the original browser methods.

* Run `python3 direct/tests/check_stage.py PATH_TO_SRC` on a verified 2.0.3
  decoded review tree after the normal manifest changes and before direct
  injection. It edits only temporary copies.
* Run `bash direct/tests/run.sh` with Android SDK 36, JDK 17 or newer,
  `DIRECT_TEST_CP` set to the player's absolute debug unit test runtime
  classpath including compiled player classes, Mockito, JUnit and Robolectric,
  and `DIRECT_ROBOLECTRIC_JARS` set to the API 34 instrumented jar directory.
  The protocol test uses the real companion endpoint with an empty stream.
  It exercises the Binder messages in-process without decoding video.
