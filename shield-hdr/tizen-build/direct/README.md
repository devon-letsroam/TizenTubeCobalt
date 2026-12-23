# Optional Cobalt clear VP9 adapter

The normal refresh keeps the stock codec bridge. For a separate review build, run
`python3 refresh.py --direct-vp9` from `tizen-build`. A new upstream version or a
change to the pinned 2.0.3 ARM bridge requires review. Use a fresh normal refresh
to remove this adapter. Rebuilding an already patched review folder keeps it.

Cobalt still chooses the stream, audio, playback clock and controls. Only an existing
clear, untunneled VP9 selection with both BT.2020 and PQ metadata can open the
signature-matched companion. The HDR preference is checked at codec creation.
The adapter creates no streams and advertises no extra capabilities. It cannot
make a source offer HDR. Initial setup failure returns control to the stock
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

## Offline checks

* Run `python3 direct/tests/check_stage.py PATH_TO_SRC` on a verified 2.0.3
  decoded review tree after the normal manifest changes and before direct
  injection. It edits only temporary copies.
* Run `bash direct/tests/run.sh` with Android SDK 36, JDK 17 or newer,
  `DIRECT_TEST_CP` set to the player's absolute debug unit test runtime
  classpath including compiled player classes, Mockito, JUnit and Robolectric,
  and `DIRECT_ROBOLECTRIC_JARS` set to the API 34 instrumented jar directory.
  The protocol test uses the real companion endpoint with an empty stream.
  It exercises the Binder messages in-process without decoding video.
