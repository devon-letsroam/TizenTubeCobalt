# Check player updates

Run from the workspace on the Mac with Python 3 and curl.

- `python3 updates/check.py` prints the Arc injector diff, TizenTube Cobalt and HDRTube main commits and latest GitHub releases. HDRTube reuses the tag `apk`, so check the publication date too.
- `python3 updates/check.py --stage-arc` also saves both Kotlin files and the diff under `updates/review/<commit>/`. An empty diff means the injector is unchanged. Existing review folders are never overwritten.

The [Arc baseline](https://github.com/ysosrs123/NuvioTV-Fork/blob/d1d3f95d96ea358d75c427b407c5b3798630e3b6/app/src/main/java/com/nuvio/tv/core/player/Hdr10SeiInjector.kt) is pinned by commit and SHA-256. The comparison covers that file alone. Review proposed changes and test them separately before porting any to the player. Neither command executes downloaded code, updates an app, contacts the Shield, or sets a schedule. Failures return a nonzero exit code.

## Update the bundled decoder source

From `shield-hdr`, run `./build-player.sh`, then `python3 tizen-build/refresh.py` to package the decoder inside the ARM64 host. At the pinned HDRTube revision it recognizes an unmodified checkout, the current patch, or an earlier patch in the local Cobalt branch history. It checks complete files and executable bits, tests the upgrade in a temporary Git index and leaves unrelated edits and the real index alone. A missing history, unknown edits to managed files, staged changes to those files, or an unexpected player revision require review. Keep the relevant Cobalt history when upgrading a shallow clone.

Run `python3 updates/apply_player.py` to apply just the local patch to an existing `player/` checkout without fetching or building. Run `python3 updates/test_apply_player.py` for temporary local Git fixtures.
