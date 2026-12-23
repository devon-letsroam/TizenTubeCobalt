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

    def test_only_bridge_and_provider_visibility(self):
        before = self.bridge.read_text()
        inject.main(self.src)
        after = self.bridge.read_text()
        for path, data in self.files.items():
            if path != self.bridge:
                self.assertEqual(data, path.read_bytes())
        for method in ["queueSecureInputBuffer", "setupTunnelingPlayback", "configureAudio", "configureVideo"]:
            pattern = r"^\.method [^\n]+ "+method+r"\([\s\S]*?^\.end method"
            original, = re.findall(pattern, before, re.M)
            self.assertIn(original, after)
        self.assertIn("invoke-static/range {p0 .. p16}, "+inject.D+"->create", after)
        self.assertEqual(1, after.count(inject.D+"->create"))
        authorities = [p.get(inject.A+"authorities") for p in ET.parse(self.manifest).findall("queries/provider")]
        self.assertEqual(1, authorities.count("app.hdrtube.local4k.probe"))
        with self.assertRaises(SystemExit):
            inject.main(self.src)
        self.assertEqual(after, self.bridge.read_text())

    def test_changed_abi_leaves_every_file_untouched(self):
        last = self.src/MEDIA/"MediaCodecOutputTracker.smali"
        last.write_text(last.read_text()+"\n")
        manifest = self.manifest.read_bytes()
        with self.assertRaisesRegex(SystemExit, "MediaCodecOutputTracker"):
            inject.main(self.src)
        self.assertEqual(manifest, self.manifest.read_bytes())
        self.assertEqual(self.files[self.bridge], self.bridge.read_bytes())

    def test_changed_version_and_missing_permission_stop(self):
        original = self.manifest.read_text()
        for value in [original.replace("2.0.3", "2.0.4"), original.replace("app.hdrtube.local4k.PROBE", "other")]:
            self.manifest.write_text(value)
            with self.assertRaises(SystemExit):
                inject.main(self.src)
            self.assertEqual(self.files[self.bridge], self.bridge.read_bytes())


if __name__ == "__main__":
    STAGE = Path(sys.argv.pop(1))
    unittest.main()
