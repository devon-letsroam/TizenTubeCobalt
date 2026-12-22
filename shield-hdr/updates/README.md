# Check player updates

Run from the workspace on the Mac with Python 3 and curl.

- `python3 updates/check.py` prints the Arc injector diff, TizenTube Cobalt and HDRTube main commits and latest GitHub releases. HDRTube reuses the tag `apk`, so check the publication date too.
- `python3 updates/check.py --stage-arc` also saves both Kotlin files and the diff under `updates/review/<commit>/`. An empty diff means the injector is unchanged. Existing review folders are never overwritten.

The [Arc baseline](https://github.com/ysosrs123/NuvioTV-Fork/blob/d1d3f95d96ea358d75c427b407c5b3798630e3b6/app/src/main/java/com/nuvio/tv/core/player/Hdr10SeiInjector.kt) is pinned by commit and SHA-256. The comparison covers that file alone. Review proposed changes and test them separately before porting any to the player. Neither command executes downloaded code, updates an app, contacts the Shield, or sets a schedule. Failures return a nonzero exit code.
