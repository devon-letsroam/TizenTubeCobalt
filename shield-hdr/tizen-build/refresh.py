#!/usr/bin/env python3
"""Build the newest official ARM release with local hooks in a fresh review folder. Never install."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import zipfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parent
REPO = "reisxd/TizenTubeCobalt"
SIGNER = "378ea3935af1b95c32f6ce193f4ff7f420cdc2d7160c8c866d28d6a91042ec9a"
APKTOOL = "dbf930b076c6b9be08d57c449cacefc3bdd6b71ebd59b3066fc0e1f5b14f9423"
ID = "io.gh.reisxd.tizentube.cobalt"
PROBE = "app.hdrtube.local4k.PROBE"
A = "{http://schemas.android.com/apk/res/android}"


def require(ok, msg):
    if not ok:
        raise SystemExit("Stopped for manual review — " + msg)


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def output(*args):
    return subprocess.check_output(args, text=True)


def download():
    curl = ["curl", "-q", "-fsSL", "--proto", "=https", "--max-time", "180"]
    release = json.loads(output(*curl, "--max-filesize", "2000000",
                               f"https://api.github.com/repos/{REPO}/releases/latest"))
    tag = release["tag_name"]
    require(re.fullmatch(r"v\d+\.\d+\.\d+", tag) and not release["prerelease"], "release tag")
    asset, = [a for a in release["assets"] if a["name"] == "cobalt-arm.apk"]
    url = f"https://github.com/{REPO}/releases/download/{tag}/cobalt-arm.apk"
    require(asset["browser_download_url"] == url, "unexpected asset location")
    subprocess.run([*curl, "--max-filesize", "200000000", "-o", "cobalt.apk", url], check=True)
    require("sha256:" + sha("cobalt.apk") == asset["digest"], "release checksum")
    certs = output("apksigner", "verify", "--print-certs", "cobalt.apk")
    require(re.findall(r"Signer #\d+ certificate SHA-256 digest: (\w+)", certs) == [SIGNER], "upstream signer")
    with zipfile.ZipFile("cobalt.apk") as z:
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
    require(PROBE not in path.read_text(), "existing probe")
    root.set("package", ID+".hdr")
    app.set(A+"label", "TizenTube HDR")
    app.set(A+"debuggable", "false")
    provider.set(A+"authorities", ID+".hdr.fileprovider")
    root.insert(0, ET.Element("uses-permission", {A+"name": PROBE}))
    ET.register_namespace("android", A[1:-1])
    tree.write(path, encoding="utf-8", xml_declaration=True)
    return version


def hook():
    dev = Path("src/smali_classes2/dev/cobalt")
    browser = Path("src/smali_classes3/org/chromium/content_public/browser")
    host = (dev/"coat/CobaltActivity.smali").read_text().splitlines()
    require(".method public getActiveWebContents()Lorg/chromium/content_public/browser/WebContents;" in host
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
    parser.add_argument("--direct-vp9", action="store_true",
                        help="opt in to the pinned native clear VP9/PQ adapter for Shield")
    parser.add_argument("--webm-pq", action="store_true",
                        help="also enable clear VP9.2 WebM negotiation on a checked 4K HDR10 output")
    args = parser.parse_args()
    if args.webm_pq and not args.direct_vp9:
        parser.error("--webm-pq requires --direct-vp9")
    stage = Path(tempfile.mkdtemp(dir=ROOT, prefix="review-"))
    print("Staging in", stage, flush=True)
    os.chdir(stage)
    os.environ["PATH"] = ("/Applications/Android Studio.app/Contents/jbr/Contents/Home/bin:"
                          + str(Path.home()/"Library/Android/sdk/build-tools/36.0.0") + ":" + os.environ["PATH"])
    for name in ("bridge.sh", "build.sh", "hook.smali", "apktool.jar", "qualityTabs.js"):
        shutil.copy2(ROOT/name, name)
    require(sha("apktool.jar") == APKTOOL, "expected Apktool 3.0.3")
    Path("bridge").mkdir()
    for path in (ROOT/"bridge").glob("*.java"):
        shutil.copy2(path, "bridge")
    tag = download()
    subprocess.run(["java", "-jar", "apktool.jar", "d", "-p", "frameworks", "cobalt.apk", "-o", "src"], check=True)
    version = manifest(tag)
    hook()
    require(not Path("src/assets/shield-range.js").exists(), "existing range menu asset")
    if args.direct_vp9:
        require(tag == "v2.0.3", "direct codec ABI needs review")
        shutil.copytree(ROOT/"direct", "direct", ignore=shutil.ignore_patterns("tests", "__pycache__"))
        if args.webm_pq:
            shutil.copy2(ROOT/"direct/webm.js", "webm.js")
        subprocess.run(["python3", "direct/inject.py", "src"], check=True)
    subprocess.run(["./bridge.sh"], check=True)
    apk = "TizenTube-HDR.apk"
    subprocess.run(["zipalign", "-c", "-P", "16", "4", apk], check=True)
    subprocess.run(["apksigner", "verify", apk], check=True)
    info = output("aapt", "dump", "badging", apk)
    require(f"package: name='{ID}.hdr' versionCode='{version}'" in info and "application-debuggable" not in info
            and "application-label:'TizenTube HDR'" in info and PROBE in info and "native-code: 'armeabi-v7a'" in info, "output manifest")
    with zipfile.ZipFile(apk) as z:
        require(z.read("assets/shield-range.js") == Path("qualityTabs.js").read_bytes(), "missing quality menu")
        require(z.read("classes4.dex") == Path("compiled/classes.dex").read_bytes()
                and b"Ldev/cobalt/coat/ShieldHdr;" in z.read("classes2.dex"), "missing bridge")
        has_webm = b"Ldev/cobalt/media/ShieldWebm;" in z.read("classes4.dex")
        require(has_webm == args.webm_pq and ("assets/shield-webm.js" in z.namelist()) == args.webm_pq,
                "unexpected WebM extension configuration")
        if args.webm_pq:
            require(z.read("assets/shield-webm.js") == Path("webm.js").read_bytes(), "WebM extension")
        if args.direct_vp9:
            adapter = b"Ldev/cobalt/media/ShieldDirect;"
            require(all(adapter in z.read(name) for name in ("classes2.dex", "classes4.dex")), "missing direct adapter")
    print("Verified for review", tag, stage/apk, sha(apk))


if __name__ == "__main__":
    main()
