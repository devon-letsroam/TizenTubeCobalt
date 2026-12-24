#!/usr/bin/env python3
"""Build a standalone HDR fork from the official ARM64 APK and the local decoder."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parent
REPO = "reisxd/TizenTubeCobalt"
SIGNER = "378ea3935af1b95c32f6ce193f4ff7f420cdc2d7160c8c866d28d6a91042ec9a"
APKTOOL = "dbf930b076c6b9be08d57c449cacefc3bdd6b71ebd59b3066fc0e1f5b14f9423"
ID = "io.gh.reisxd.tizentube.cobalt"
DECODER = "app.hdrtube.yt.ShieldDecoderProvider"
LIBRARY = "lib/arm64-v8a/libtegravp9.so"
UPSTREAM = "cobalt-arm64.apk"
REVIEWED = {"v2.0.3": "4e3df211abb243cb06b06ba3676fe62c3d5b59baa47c1a0050cb180b3493e539"}
A = "{http://schemas.android.com/apk/res/android}"


def require(ok, msg):
    if not ok:
        raise SystemExit("Stopped for manual review — " + msg)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def output(*args):
    return subprocess.check_output(args, text=True)


def download(cache=None):
    curl = ["curl", "-q", "-fsSL", "--proto", "=https", "--max-time", "180"]
    if cache:
        metadata = cache/"release.json" if (cache/"release.json").is_file() else cache/"upstream.json"
        original = cache/"cobalt.apk" if (cache/"cobalt.apk").is_file() else cache/UPSTREAM
        require(metadata.is_file() and original.is_file(), "cached release metadata and original APK")
        release = json.loads(metadata.read_text())
    else:
        release = json.loads(output(*curl, "--max-filesize", "2000000",
                                    f"https://api.github.com/repos/{REPO}/releases/latest"))
    tag = release["tag_name"]
    require(re.fullmatch(r"v\d+\.\d+\.\d+", tag) and not release["prerelease"], "release tag")
    require(tag in REVIEWED, "direct codec ABI needs review")
    asset, = [a for a in release["assets"] if a["name"] == UPSTREAM]
    url = f"https://github.com/{REPO}/releases/download/{tag}/{UPSTREAM}"
    require(asset["browser_download_url"] == url, "unexpected asset location")
    if cache:
        shutil.copyfile(original, "cobalt.apk")
    else:
        subprocess.run([*curl, "--max-filesize", "200000000", "-o", "cobalt.apk", url], check=True)
    require("sha256:" + sha("cobalt.apk") == asset["digest"] == "sha256:" + REVIEWED[tag], "release checksum")
    certs = output("apksigner", "verify", "--print-certs", "cobalt.apk")
    require(re.findall(r"Signer #\d+ certificate SHA-256 digest: (\w+)", certs) == [SIGNER], "upstream signer")
    with zipfile.ZipFile("cobalt.apk") as z:
        require("lib/arm64-v8a/libchrobalt.so" in z.namelist() and LIBRARY not in z.namelist(), "ARM64 browser")
        require(sorted(n for n in z.namelist() if n.endswith(".dex")) ==
                ["classes.dex", "classes2.dex", "classes3.dex"], "DEX layout")
    Path("release.json").write_text(json.dumps(release, indent=2))
    return tag


def manifest(tag):
    path = Path("src/AndroidManifest.xml")
    tree = ET.parse(path)
    root = tree.getroot()
    app, = root.findall("application")
    provider, = app.findall("provider")
    version = root.get(A+"versionCode")
    require(root.get("package") == ID and tag == "v"+root.get(A+"versionName") and int(version) >= 203, "version or package")
    require(app.get(A+"label") == "TizenTube" and provider.get(A+"authorities") == ID+".fileprovider", "label or provider")
    require(any(a.get(A+"name") == "dev.cobalt.app.MainActivity" for a in app.findall("activity")), "main activity")
    require(DECODER not in path.read_text() and "app.hdrtube.local4k" not in path.read_text(), "existing decoder")
    root.set("package", ID+".hdr")
    app.set(A+"label", "TizenTube HDR")
    app.set(A+"debuggable", "false")
    provider.set(A+"authorities", ID+".hdr.fileprovider")
    ET.SubElement(app, "provider", {
        A+"name": DECODER, A+"authorities": ID+".hdr.decoder",
        A+"process": ":decoder", A+"exported": "false",
    })
    ET.register_namespace("android", A[1:-1])
    tree.write(path, encoding="utf-8", xml_declaration=True)
    return version


def build_decoder(player):
    """Shrink against this verified host. No player APK or installed helper is needed."""
    lib = player/"native/out/arm64-v8a/translation/libtegravp9.so"
    require(lib.is_file(), "run build-player.sh first to build the ARM64 decoder")
    pack = ROOT/"direct/pack"
    folder = Path.cwd()/"decoder"
    subprocess.run([sys.executable, pack/"pack_decoder.py", player, "cobalt.apk", folder], check=True)
    subprocess.run([sys.executable, "-B", pack/"check_decoder.py", "cobalt.apk", folder/"classes5.dex"], check=True)
    shutil.copy2(lib, folder/lib.name)
    return folder


def embed_decoder(folder):
    """Add only the private decoder, its resources and its ARM64 native code."""
    dex = folder/"classes5.dex"
    lib = folder/"libtegravp9.so"
    require(dex.is_file() and lib.is_file(), "build the bundled decoder first")
    data = dex.read_bytes()
    require(data.startswith(b"dex\n") and b"Lapp/hdrtube/yt/ShieldDecoderProvider;" in data and
            b"Lapp/hdrtube/decoder/TegraVp9;" in data and b"Lapp/hdrtube/ui/MainActivity;" not in data,
            "decoder-only DEX")
    elf = lib.read_bytes()[:20]
    require(elf[:6] == b"\x7fELF\x02\x01" and elf[16:20] == b"\x03\x00\xb7\x00", "ARM64 shared library")
    files = {"classes5.dex": dex, LIBRARY: lib}
    for source in (folder/"unknown").rglob("*"):
        if not source.is_file():
            continue
        name = source.relative_to(folder/"unknown").as_posix()
        require((name.startswith(("okhttp3/internal/publicsuffix/", "org/mozilla/javascript/resources/"))
                 or name == "META-INF/jsoup/LICENSE")
                and not source.is_symlink(), "unexpected decoder resource")
        files[name] = source
    for name, source in files.items():
        dest = Path("src") / (name if name in ("classes5.dex", LIBRARY) else "unknown/"+name)
        require(not dest.exists(), "existing APK entry "+name)
        dest.parent.mkdir(exist_ok=True, parents=True)
        shutil.copy2(source, dest)
    return files


def hook():
    dev = Path("src/smali_classes2/dev/cobalt")
    browser = Path("src/smali_classes3/org/chromium/content_public/browser")
    host = (dev/"coat/CobaltActivity.smali").read_text().splitlines()
    require(".method public getActiveWebContents()Lorg/chromium/content_public/browser/WebContents;" in host
            and ".method public resetVideoSurface()V" in host
            and all(f".method protected {m}()V" in host for m in ("onStop", "onResume"))
            and not any(" dispatchKeyEvent(" in line for line in host), "Cobalt activity methods")
    for name, method in [
        ("WebContents", "getLastCommittedUrl()Lorg/chromium/url/GURL;"),
        ("WebContents", "evaluateJavaScript(Ljava/lang/String;Lorg/chromium/content_public/browser/JavaScriptCallback;)V"),
        ("JavaScriptCallback", "handleJavaScriptResult(Ljava/lang/String;)V")]:
        lines = (browser/(name+".smali")).read_text().splitlines()
        require(" interface " in lines[0] and ".method public abstract "+method in lines, name)
    observer = (browser/"WebContentsObserver.smali").read_text().splitlines()
    for method in ["constructor <init>(Lorg/chromium/content_public/browser/WebContents;)V",
                   "final observe(Lorg/chromium/content_public/browser/WebContents;)V",
                   "navigationEntryCommitted(Lorg/chromium/content_public/browser/LoadCommittedDetails;)V",
                   "mediaStartedPlaying()V", "mediaStoppedPlaying()V", "webContentsDestroyed()V"]:
        require(".method public " + method in observer, "WebContentsObserver." + method)
    details = (browser/"LoadCommittedDetails.smali").read_text().splitlines()
    require(".method public isSameDocument()Z" in details, "LoadCommittedDetails.isSameDocument")
    session = (browser/"MediaSession.smali").read_text().splitlines()
    require(".method public static fromWebContents(Lorg/chromium/content_public/browser/WebContents;)"
            "Lorg/chromium/content_public/browser/MediaSession;" in session, "MediaSession.fromWebContents")
    media = (browser/"MediaSessionObserver.smali").read_text().splitlines()
    require(media[0].startswith(".class public abstract "), "MediaSessionObserver class")
    for method in ["protected constructor <init>(Lorg/chromium/content_public/browser/MediaSession;)V",
                   "public mediaSessionMetadataChanged(Lorg/chromium/services/media_session/MediaMetadata;)V",
                   "public mediaSessionDestroyed()V", "public final stopObserving()V"]:
        require(".method " + method in media, "MediaSessionObserver." + method)
    metadata = (browser.parents[1]/"services/media_session/MediaMetadata.smali").read_text().splitlines()
    require(".method public getTitle()Ljava/lang/String;" in metadata, "MediaMetadata.getTitle")
    url = (browser.parents[1]/"url/GURL.smali").read_text().splitlines()
    require(".method public getSpec()Ljava/lang/String;" in url, "GURL.getSpec")
    path = dev/"app/MainActivity.smali"
    text = path.read_text()
    require(".super Ldev/cobalt/coat/CobaltActivity;" in text.splitlines()
            and not re.search(r"^\.method .* (onResume|onStop|dispatchKeyEvent)\(|^\.field .* hdr:", text, re.M)
            and not list(Path("src").glob("smali*/dev/cobalt/coat/ShieldHdr*.smali")), "hook conflicts")
    marker = ".method public constructor <init>()V"
    require(text.count(marker) == 1, "main constructor")
    field = ".field private hdr:Ldev/cobalt/coat/ShieldHdr;\n"
    path.write_text(text.replace(marker, field+marker) + "\n" + Path("hook.smali").read_text())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    # Keep the original explicit build switches working. All refreshed APKs
    # use the single Cobalt player, including builds with no arguments.
    parser.add_argument("--direct-vp9", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--webm-pq", action="store_true", help=argparse.SUPPRESS)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--player", type=Path, default=ROOT.parent/"player",
                        help="Patched checkout built by build-player.sh (default: ../player)")
    source.add_argument("--decoder", type=Path, help="Use an already packed decoder directory for tests")
    parser.add_argument("--offline", type=Path, help="Reuse original APK and release.json from a prior review")
    args = parser.parse_args()
    player = args.player.resolve()
    decoder = args.decoder and args.decoder.resolve()
    cache = args.offline and args.offline.resolve()
    stage = Path(tempfile.mkdtemp(dir=ROOT, prefix="review-"))
    print("Staging in", stage, flush=True)
    os.chdir(stage)
    java = os.environ.setdefault("JAVA_HOME", "/Applications/Android Studio.app/Contents/jbr/Contents/Home")
    sdk = os.environ.setdefault("ANDROID_HOME", os.getenv("ANDROID_SDK_ROOT") or str(Path.home()/"Library/Android/sdk"))
    os.environ["PATH"] = os.pathsep.join((java+"/bin", sdk+"/build-tools/36.0.0", os.environ["PATH"]))
    for name in ("bridge.sh", "build.sh", "hook.smali", "apktool.jar", "qualityTabs.js"):
        shutil.copy2(ROOT/name, name)
    require(sha("apktool.jar") == APKTOOL, "expected Apktool 3.0.3")
    Path("bridge").mkdir()
    for path in (ROOT/"bridge").glob("*.java"):
        if path.name != "ShieldHdr.java":
            shutil.copy2(path, "bridge")
    for path in (ROOT/"direct/single").glob("ShieldHdr*.java"):
        shutil.copy2(path, "bridge")
    tag = download(cache)
    if decoder is None:
        decoder = build_decoder(player)
    subprocess.run(["java", "-jar", "apktool.jar", "d", "-p", "frameworks", "cobalt.apk", "-o", "src"], check=True)
    version = manifest(tag)
    hook()
    require(not Path("src/assets/shield-range.js").exists(), "existing range menu asset")
    shutil.copytree(ROOT/"direct", "direct", ignore=shutil.ignore_patterns("tests", "single", "pack", "__pycache__"))
    shutil.copy2(ROOT/"direct/webm.js", "webm.js")
    subprocess.run(["python3", str(ROOT/"direct/tests/check_stage.py"), "src"], check=True)
    subprocess.run(["python3", "direct/inject.py", "src"], check=True)
    files = embed_decoder(decoder)
    subprocess.run(["./bridge.sh"], check=True)
    apk = "TizenTube-HDR.apk"
    subprocess.run(["zipalign", "-c", "-P", "16", "4", apk], check=True)
    subprocess.run(["apksigner", "verify", apk], check=True)
    info = output("aapt", "dump", "badging", apk)
    require(f"package: name='{ID}.hdr' versionCode='{version}'" in info and "application-debuggable" not in info
            and "application-label:'TizenTube HDR'" in info and "app.hdrtube.local4k" not in info
            and "native-code: 'arm64-v8a'" in info, "output manifest")
    with zipfile.ZipFile(apk) as z:
        for name, source in files.items():
            require(z.read(name) == source.read_bytes(), "decoder packaging "+name)
        require(b"app.hdrtube.local4k" not in z.read("classes4.dex") and
                (ID+".hdr.decoder").encode() in z.read("classes4.dex"), "external decoder dependency")
        require(z.read("assets/shield-range.js") == Path("qualityTabs.js").read_bytes(), "missing quality menu")
        require(z.read("classes4.dex") == Path("compiled/classes.dex").read_bytes()
                and b"Ldev/cobalt/coat/ShieldHdr;" in z.read("classes2.dex"), "missing bridge")
        has_webm = b"Ldev/cobalt/media/ShieldWebm;" in z.read("classes4.dex")
        require(has_webm and "assets/shield-webm.js" in z.namelist(), "WebM support")
        require(z.read("assets/shield-webm.js") == Path("webm.js").read_bytes(), "WebM extension")
        adapter = b"Ldev/cobalt/media/ShieldDirect;"
        require(all(adapter in z.read(name) for name in ("classes2.dex", "classes4.dex")), "missing direct adapter")
        require(b"Landroid/view/SurfaceView;" not in z.read("classes4.dex"), "unexpected video layer")
        require(b"codecInfo" in z.read("classes4.dex"), "missing local decoder check")
    print("Verified for review", tag, stage/apk, sha(apk))


if __name__ == "__main__":
    main()
