#!/usr/bin/env python3
"""Check an unmodified, decoded, manifest-adjusted ARM release using throwaway copies."""
from pathlib import Path
import re
import shutil
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import inject

MEDIA = Path("smali_classes2/dev/cobalt/media")


class DirectHook(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.src = Path(tmp.name)
        self.manifest = self.src/"AndroidManifest.xml"
        shutil.copy2(STAGE/self.manifest.name, self.manifest)
        self.files = {}
        for name in [*inject.EXPECTED, "MediaCodecUtil", "MediaCodecUtil$CodecCapabilityInfo"]:
            relative = MEDIA/(name+".smali")
            path = self.src/relative
            path.parent.mkdir(exist_ok=True, parents=True)
            shutil.copy2(STAGE/relative, path)
            self.files[path] = path.read_bytes()
        self.bridge = self.src/MEDIA/"MediaCodecBridge.smali"
        self.surface = self.src/MEDIA/"VideoSurfaceView.smali"

    def test_only_bridge_and_surface_with_private_decoder(self):
        before = self.bridge.read_text()
        manifest = self.manifest.read_bytes()
        inject.main(self.src)
        after = self.bridge.read_text()
        for path, data in self.files.items():
            if path not in (self.bridge, self.surface):
                self.assertEqual(data, path.read_bytes())
        for method in ["queueSecureInputBuffer", "setupTunnelingPlayback", "configureAudio", "configureVideo"]:
            pattern = r"^\.method [^\n]+ "+method+r"\([\s\S]*?^\.end method"
            original, = re.findall(pattern, before, re.M)
            self.assertIn(original, after)
        self.assertIn("invoke-static/range {p0 .. p16}, "+inject.D+"->create", after)
        self.assertEqual(1, after.count(inject.D+"->create"))
        self.assertEqual(manifest, self.manifest.read_bytes())
        self.assertNotIn(b"app.hdrtube.local4k", manifest)
        with self.assertRaises(SystemExit):
            inject.main(self.src)
        self.assertEqual(after, self.bridge.read_text())

    def test_only_adds_guarded_hdr_order_to_surface(self):
        original = self.surface.read_text()
        inject.main(self.src)
        updated = self.surface.read_text()
        field = ".field private mShieldOrderThread:Ljava/lang/Thread;\n"
        self.assertEqual(updated.count(field), 1)
        self.assertTrue(updated.replace(field, "").startswith(original))
        extra = updated.replace(field, "")[len(original):]
        self.assertEqual(re.findall(r"^\.method (.*)$", extra, re.M), [
            "public final shieldSetZOrder(Z)V", "public getLocationInSurface([I)V"])
        self.assertEqual(extra.count("->setVisibility(I)V"), 1)
        self.assertIn("->SDK_INT:I", extra)
        self.assertIn("const/16 v1, 0x1e", extra)
        self.assertIn(".catchall {:refresh .. :end_refresh} :cleanup", extra)
        self.assertNotIn("setTranslation", extra)

    def test_changed_surface_aborts_before_mutating_bridge(self):
        changed = self.surface.read_bytes()+b"\n"
        self.surface.write_bytes(changed)
        with self.assertRaisesRegex(SystemExit, "VideoSurfaceView"):
            inject.main(self.src)
        self.assertEqual(changed, self.surface.read_bytes())
        self.assertEqual(self.files[self.bridge], self.bridge.read_bytes())

    def test_changed_abi_leaves_every_file_untouched(self):
        last = self.src/MEDIA/"MediaCodecOutputTracker.smali"
        last.write_text(last.read_text()+"\n")
        manifest = self.manifest.read_bytes()
        with self.assertRaisesRegex(SystemExit, "MediaCodecOutputTracker"):
            inject.main(self.src)
        self.assertEqual(manifest, self.manifest.read_bytes())
        self.assertEqual(self.files[self.bridge], self.bridge.read_bytes())

    def test_changed_version_or_exposed_decoder_stop(self):
        original = self.manifest.read_text()
        for value in [original.replace("2.0.3", "2.0.4"), original.replace("ShieldDecoderProvider", "other"),
                      original.replace('":decoder"', '":other"'), original.replace('exported="false"', 'exported="true"')]:
            self.manifest.write_text(value)
            with self.assertRaises(SystemExit):
                inject.main(self.src)
            self.assertEqual(self.files[self.bridge], self.bridge.read_bytes())


if __name__ == "__main__":
    STAGE = Path(sys.argv.pop(1))
    unittest.main()
