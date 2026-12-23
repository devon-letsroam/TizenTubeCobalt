# Optional Cobalt clear VP9 adapter

The normal refresh keeps the stock codec bridge. For a separate review build, run
`python3 refresh.py --direct-vp9` from `tizen-build`. A new upstream version or a
change to the pinned 2.0.3 ARM bridge requires review. Use a fresh normal refresh
to remove this adapter. Rebuilding an already patched review folder keeps it.

Cobalt still chooses the stream, audio, playback clock and controls. Only an existing
clear, untunneled VP9 selection with both BT.2020 and PQ metadata can open the
signature-matched companion. The HDR preference is checked at codec creation.
With this flag alone, the adapter creates no streams and leaves the browser's
capability queries untouched. It cannot make a source offer HDR. Initial setup failure returns control to the stock
factory. Once started, decoder errors go to Cobalt's normal error callback.

`ShieldDirect.isActive()` covers the session, including seeks.
`ShieldDirect.hasPicture()` becomes true after a successful submission to the
surface. Flush, failure and release clear it. Neither indicates panel HDR mode
or a measured frame rate.

The stock host treats the missing adapter as inactive. When the review build
detects a native HDR session it cancels any pending second stream and closes
the extra layer. The menu shows **Starting HDR** until the first submitted
picture. Selecting SDR saves the preference for the next video. Changing
the current decoder midstream would interrupt Cobalt's audio clock. In the
stock build, choosing SDR closes the extra video layer immediately.

This adapter is experimental. The protocol tests below exercise the method
hooks, transport and state transitions. They cannot establish whether a
particular Cobalt release will select the format in a YouTube session. Use
the default build for playback until stream selection, seeking and visible
HDR output have been verified on the target device.

## Optional WebM negotiation

For a second review build use `python3 refresh.py --direct-vp9 --webm-pq`.
This requires both flags, the pinned Cobalt release and a companion that
reports successful Vulkan preparation. The activity checks that the physical
display is on, is at least 3840×2160 at 59.9–60.1 Hz and reports HDR10. The
checks run off the UI thread. The codec factory checks the output mode and
decoder again before opening.

On the top-level YouTube TV page only, `webm.js` extends MediaSource for
`video/webm` with the exact codec `vp09.02.51.10.01.09.16.09.00`. It requires
a rejection for this type and native acceptance of the equivalent generic
VP9 WebM type. Explicit dimensions must be one of the supported frame sizes.
It rejects queries above 60 fps or 42 Mb/s. It can retry a rejected
`addSourceBuffer` or `changeType` with the generic container label.
The browser still receives the original initialization segment, color
metadata and compressed frames. Video selection, requests, login and audio
stay with Cobalt. The extension stops on page exit, SDR selection or an
encrypted-media event. It cannot decode protected content. It does not
change capability checks that ran before installation.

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
