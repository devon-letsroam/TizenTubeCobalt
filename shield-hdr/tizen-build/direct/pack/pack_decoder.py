#!/usr/bin/env python3
"""Build a decoder-only Cobalt DEX from the project's release Kotlin output, offline."""
import argparse
import hashlib
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import zipfile

# Pin exact artifacts from the project's Gradle runtime classpath. No test
# dependencies, AndroidX, activity resources or automatic latest-version picks.
ARTIFACTS = {
    "com.squareup.okhttp3:okhttp:4.12.0":
        "b1050081b14bb7a3a7e55a4d3ef01b5dcfabc453b4573a4fc019767191d5f4e0",
    "com.squareup.okio:okio-jvm:3.6.0":
        "67543f0736fc422ae927ed0e504b98bc5e269fda0d3500579337cb713da28412",
    "org.jetbrains.kotlin:kotlin-stdlib:2.5.0":
        "6163cdd7e635d01bf9f0329f9b4e7f67bb46454497c235e82d129fee470183a7",
    "com.github.TeamNewPipe:NewPipeExtractor:v0.27.1":
        "154fd5efc333d8fdc9cc60abac12d42cd6bf49c8df2f93c5a850fd60c8d7534a",
    "com.github.TeamNewPipe:nanojson:e9d656ddb49a412a5a0a5d5ef20ca7ef09549996":
        "d495881a322b3c72e5d43284afd7d7021520028ca8b7c6ba861e3fd8d90614d5",
    "org.jetbrains:annotations:23.0.0":
        "7b0f19724082cbfcbc66e5abea2b9bc92cf08a1ea11e191933ed43801eb3cd05",
    "org.jsoup:jsoup:1.24.1":
        "fabbb4aaf7fb5340aed0613826ecd110427999d765d8e0367cedde2950d7097c",
    "com.google.code.findbugs:jsr305:3.0.2":
        "766ad2a0783f2687962c8ad74ceecc38a28b9f72a2d085ee438b7813e928d0c7",
    "org.mozilla:rhino:1.8.1":
        "98a06d42bdd69da15bf9c2a7812b4cfe648ca9e64fe8baaeb502a32b0ed2c8ac",
}

# Include compiler-generated nested classes. R8 traces only from the private
# provider, retaining the JNI entry points and the interpreter's reflective roots.
SOURCES = """
App
decoder/DirectStream decoder/DirectVp9 decoder/HdrStaticInfo
decoder/ShaderCache decoder/ShaderWarmup decoder/TegraVp9
net/GoogleVideoInterceptor net/Http net/NewPipeDownloader
yt/AdaptiveFormat yt/DirectCalls yt/DirectFormats yt/DirectLive yt/DirectSession
yt/PlaybackException yt/ShieldDecoderProvider yt/YouTube
""".split()
NATIVES = set("""
nPrepareCached nOpen nSend nDrain nReceiveHeld nLastError nFlush nClose
nReleaseHeld nOpenOutput nPrimeOutput nStage nFinish nPresentAt nPresent
""".split())
PROVIDER = "Lapp/hdrtube/yt/ShieldDecoderProvider;"
DECODER = "Lapp/hdrtube/decoder/TegraVp9;"
RESOURCES = {
    "okhttp": ("okhttp3/internal/publicsuffix/publicsuffixes.gz", "okhttp3/internal/publicsuffix/NOTICE"),
    "rhino": tuple("org/mozilla/javascript/resources/Messages" + suffix + ".properties"
                   for suffix in ("", "_en", "_fr", "_zh_CN")),
    "jsoup": ("META-INF/jsoup/LICENSE",),
}


def require(condition, message):
    if not condition:
        raise SystemExit("Decoder packaging failed. " + message)


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def dependencies():
    root = Path(os.getenv("GRADLE_USER_HOME", Path.home() / ".gradle")) / "caches/modules-2/files-2.1"
    jars = {}
    for key, digest in ARTIFACTS.items():
        group, name, version = key.split(":")
        folder = root / group / name / version
        matching = [f for f in sorted(folder.glob(f"*/{name}-{version}.jar")) if sha(f) == digest]
        require(matching, f"Missing verified Gradle artifact {key}. Build the pinned release first.")
        jars[name] = matching[0]
    return jars


def write_jar(project, jar):
    classes = project / "app/build/tmp/kotlin-classes/release/app/hdrtube"
    with zipfile.ZipFile(jar, "w") as z:
        for stem in SOURCES:
            base = classes / (stem + ".class")
            require(base.is_file(), f"Missing {base}. Run :app:compileReleaseKotlin.")
            for path in [base, *sorted(base.parent.glob(base.stem + "$*.class"))]:
                z.write(path, "app/hdrtube/" + path.relative_to(classes).as_posix())


def dex_tables(data):
    """Read DEX definition and method tables. Referenced types are not definitions."""
    require(data.startswith(b"dex\n"), "Expected a DEX file.")

    def read(offset):
        return struct.unpack_from("<I", data, offset)[0]

    def table(header, stride):
        start = read(header + 4)
        return range(start, start + read(header) * stride, stride)

    def string(index):
        start = read(read(60) + index * 4)
        while data[start] & 0x80:
            start += 1
        # Class and method names of interest are ASCII.
        return data[start + 1:data.index(b"\0", start + 1)].decode("utf-8", errors="replace")

    types = [string(read(offset)) for offset in table(64, 4)]
    defined = {types[read(offset)] for offset in table(96, 32)}
    methods = {string(read(offset + 4)) for offset in table(88, 8)
               if types[struct.unpack_from("<H", data, offset)[0]] == DECODER}
    return defined, types, methods


def verify(dex, stock):
    names, types, methods = dex_tables(dex.read_bytes())
    with zipfile.ZipFile(stock) as host:
        host_dex = [n for n in host.namelist() if re.fullmatch(r"classes\d*\.dex", n)]
        require(host_dex, "Missing stock DEX files.")
        for entry in host_dex:
            duplicates = names & dex_tables(host.read(entry))[0]
            require(not duplicates, f"Class collision in {entry} {sorted(duplicates)[:4]}")
    require({PROVIDER, DECODER, "Lorg/mozilla/javascript/Interpreter;",
             "Lorg/mozilla/javascript/jdk18/VMBridge_jdk18;",
             "Lorg/mozilla/javascript/regexp/RegExpImpl;"} <= names, "Missing decoder or interpreter.")
    require(NATIVES <= methods, f"Missing JNI names {sorted(NATIVES - methods)}")
    require(not any(t.lstrip("[").startswith(("Landroidx/media3/", "Lapp/hdrtube/ui/",
                                             "Lapp/hdrtube/R;", "Lapp/hdrtube/R$"))
                    for t in types), "Unexpected player UI, Media3 or Android resource dependency.")
    print(f"Checked {len(names)} decoder classes and {len(NATIVES)} JNI names against {len(host_dex)} host files.")


def build(project, stock, output):
    sdk = Path(os.environ.get("ANDROID_HOME") or os.environ.get("ANDROID_SDK_ROOT") or
               Path.home() / "Library/Android/sdk")
    android = sdk / "platforms/android-36/android.jar"
    r8 = sdk / "build-tools/36.0.0/lib/d8.jar"
    require(android.is_file() and r8.is_file(), "Android SDK 36 and Build Tools 36.0.0 are required.")
    tools = Path(os.environ["JAVA_HOME"]) / "bin" if os.getenv("JAVA_HOME") else Path()
    source = Path(__file__).resolve().parent
    jars = dependencies()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=output) as path:
        tmp = Path(path)
        write_jar(project, tmp / "app.jar")
        # Retarget only the post-Android-11 JDK calls used by NewPipe and Rhino.
        # The two compatibility methods are compiled into the same DEX.
        subprocess.run([tools / "javac", "--release", "11", "-d", tmp, source / "Api30.java"], check=True)
        subprocess.run([tools / "java", "-Xmx3G", "-cp", r8, "com.android.tools.r8.R8",
                        "--release", "--min-api", "30", "--thread-count", "4", "--no-data-resources",
                        "--lib", android, "--pg-conf", source / "decoder.pro",
                        "--desugared-lib", source / "api30.json",
                        # Keep the mapping outside of the device's DEX payload.
                        "--pg-map-output", tmp / "mapping.txt", "--output", tmp, tmp / "app.jar",
                        tmp / "app/hdrtube/platform/Api30.class", *jars.values()], check=True)
        dex = tmp / "classes.dex"
        require(list(tmp.glob("classes*.dex")) == [dex], "Expected one decoder DEX.")
        verify(dex, stock)
        for module, paths in RESOURCES.items():
            with zipfile.ZipFile(jars[module]) as archive:
                for name in paths:
                    resource = output / "unknown" / name
                    resource.parent.mkdir(parents=True, exist_ok=True)
                    resource.write_bytes(archive.read(name))
        shutil.copyfile(dex, output / "classes5.dex")
        print("Decoder DEX", sha(dex))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="HDRTube checkout with compiled release Kotlin classes")
    parser.add_argument("stock", type=Path, help="Verified ARM64 Cobalt APK")
    parser.add_argument("output", type=Path, help="Staging directory for classes5.dex and unknown/")
    args = parser.parse_args()
    build(args.project.resolve(), args.stock.resolve(), args.output.resolve())
