"""Local fixtures only. Never invoke a real player build or fetch an upstream."""
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest


def git(repo, *args, data=None):
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_") or
           k.startswith(("GIT_AUTHOR_", "GIT_COMMITTER_"))}
    return subprocess.check_output(["git", *args], cwd=repo, input=data, env=env)


class PlayerPatchTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        repo = Path(tmp.name)
        root = repo / "shield-hdr"
        self.player = player = root / "player"
        player.mkdir(parents=True)
        self.helper = root / "updates" / "apply_player.py"
        self.helper.parent.mkdir()
        shutil.copy(Path(__file__).with_name("apply_player.py"), self.helper)
        for checkout in (repo, player):
            git(checkout, "init", "--quiet", "--template=")
            git(checkout, "config", "core.hooksPath", "/dev/null")
        self.source = player / "source file"
        self.source.write_text("base\n" + "stable\n" * 20)
        (player / "notes").write_text("unrelated\n")
        git(player, "add", ".")
        git(player, "commit", "-qm", "Pinned fixture")
        self.pin = git(player, "rev-parse", "HEAD").decode().strip()
        self.builder = root / "build-player.sh"
        self.builder.write_text(f"rev={self.pin}\n")
        for version in ("old", "new"):
            self.source.write_text(version + "\n" + "stable\n" * 20)
            added = player / version
            added.write_text(version)
            added.chmod(0o755)
            git(player, "add", ".")
            patch = git(player, "diff", "--cached", "--binary")
            git(player, "restore", "--source=HEAD", "--staged", "--worktree", "--", ".")
            (root / "player.patch").write_bytes(patch)
            git(repo, "add", "shield-hdr/build-player.sh", "shield-hdr/player.patch")
            git(repo, "commit", "-qm", version)
            if version == "old":
                self.old = patch
        self.index = player / ".git" / "index"

    def check_update(self, success):
        index = self.index.read_bytes()
        result = subprocess.run([sys.executable, self.helper], capture_output=True)
        self.assertEqual(success, result.returncode == 0, result.stderr)
        self.assertEqual(index, self.index.read_bytes())

    def install_old(self):
        git(self.player, "apply", "-", data=self.old)

    def test_clean_install_and_repeat(self):
        self.check_update(True)
        self.check_update(True)
        self.assertTrue(self.source.read_text().startswith("new\n"))
        self.assertTrue((self.player / "new").stat().st_mode & 0o100)

    def test_upgrade_preserves_unrelated_work(self):
        self.install_old()
        notes = self.player / "notes"
        notes.write_text("staged")
        git(self.player, "add", "notes")
        notes.write_text("unstaged")
        (self.player / "scratch").write_text("untracked")
        self.check_update(True)
        self.check_update(True)
        self.assertEqual(git(self.player, "show", ":notes"), b"staged")
        self.assertEqual(notes.read_text(), "unstaged")
        self.assertEqual((self.player / "scratch").read_text(), "untracked")
        self.assertFalse((self.player / "old").exists())
        self.assertTrue(self.source.read_text().startswith("new\n"))

    def test_stops_on_edits_even_outside_hunks_or_at_new_paths(self):
        self.install_old()
        original = self.source.read_bytes()
        self.source.write_bytes(original + b"local\n")
        self.check_update(False)
        self.assertEqual(self.source.read_bytes(), original + b"local\n")
        self.source.write_bytes(original)
        (self.player / "new").write_text("untracked collision")
        self.check_update(False)
        self.assertEqual((self.player / "new").read_text(), "untracked collision")
        self.assertEqual(self.source.read_bytes(), original)

    def test_stops_on_mode_or_index_changes(self):
        self.install_old()
        old = self.player / "old"
        old.chmod(0o644)
        self.check_update(False)
        self.assertFalse(old.stat().st_mode & 0o100)
        old.chmod(0o755)
        git(self.player, "add", "old")
        self.check_update(False)
        self.assertFalse((self.player / "new").exists())

    def test_review_required_for_another_revision(self):
        self.install_old()
        git(self.player, "commit", "--allow-empty", "-qm", "Another revision")
        self.check_update(False)
        self.assertTrue((self.player / "old").exists())


if __name__ == "__main__":
    unittest.main()
