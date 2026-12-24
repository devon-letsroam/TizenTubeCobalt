#!/bin/bash
# Use the existing player debug test classpath and an already cached API 34 runtime.
set -eu
cd "$(dirname "$0")/.."
: "${DIRECT_TEST_CP:?Set DIRECT_TEST_CP to the player debug unit test runtime classpath}"
: "${DIRECT_ROBOLECTRIC_JARS:?Set DIRECT_ROBOLECTRIC_JARS to the cached API 34 instrumented runtime directory}"
sdk="${ANDROID_HOME:-$HOME/Library/Android/sdk}/platforms/android-36/android.jar"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
# These tests use no packaged resources. Ignore Gradle's project-relative paths.
mkdir -p "$work/com/android/tools"
: >"$work/com/android/tools/test_config.properties"
javac --release 17 -cp "$sdk:$DIRECT_TEST_CP" -d "$work" stubs/*.java ../bridge/{CobaltActivity,JavaScriptCallback,WebContents,WebContentsObserver,LoadCommittedDetails,GURL,MediaSession,MediaSessionObserver,MediaMetadata}.java single/ShieldHdr*.java ShieldDirect.java ShieldWebm.java tests/*.java
java --add-opens=java.base/java.io=ALL-UNNAMED --add-exports=java.base/jdk.internal.access=ALL-UNNAMED \
    -Drobolectric.offline=true -Drobolectric.dependency.dir="$DIRECT_ROBOLECTRIC_JARS" \
    -cp "$work:$DIRECT_TEST_CP" org.junit.runner.JUnitCore dev.cobalt.media.ShieldDirectTest \
    dev.cobalt.media.DirectFactoryTest dev.cobalt.media.DirectProtocolTest dev.cobalt.media.ShieldWebmTest \
    dev.cobalt.coat.SinglePlayerTest dev.cobalt.coat.ShieldHdrLayersTest
