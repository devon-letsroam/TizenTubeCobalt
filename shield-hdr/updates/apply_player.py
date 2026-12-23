#!/usr/bin/env python3
"""Apply a reviewed companion patch to a clean or recognized pinned checkout."""
import os
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
PLAYER = ROOT / "player"
ENV = {k: v for k, v in os.environ.items() if k not in (
    "GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_OBJECT_DIRECTORY", "GIT_ALTERNATE_OBJECT_DIRECTORIES")}
ENV.update(GIT_LITERAL_PATHSPECS="1", GIT_OPTIONAL_LOCKS="0")


def git(*args, cwd=PLAYER, env=ENV, data=None):
    return subprocess.check_output(["git", *args], cwd=cwd, env=env, input=data)


def prior_patches(pin):
    repo = ROOT.parent
    if not (repo / ".git").exists():
        return
    path = "shield-hdr/player.patch"
    for rev in git("log", "--format=%H", "--diff-filter=AM", "--", path, cwd=repo).decode().splitlines():
        builder = git("show", rev + ":shield-hdr/build-player.sh", cwd=repo)
        if b"rev=" + pin in builder.splitlines():
            yield rev[:12], git("show", rev + ":" + path, cwd=repo)


def entries(tree, work):
    result = {}
    for row in git("ls-tree", "-rz", tree, env=work).split(b"\0"):
        if row:
            meta, name = row.split(b"\t", 1)
            mode, _, oid = meta.split()
            result[os.fsdecode(name)] = (mode, oid)
    return result


def matches(names, old):
    # Check whole files including ignored additions, literal bytes and the execute bit.
    present = []
    for name in names:
        path = PLAYER / name
        if path.resolve() != path or os.path.lexists(path) != (name in old):
            return False
        if name in old:
            if not path.is_file() or old[name][0] != (b"100755" if path.stat().st_mode & 0o100 else b"100644"):
                return False
            present.append(name)
    return not present or git("hash-object", "--no-filters", "--", *present).splitlines() == [
        old[name][1] for name in present]


def update(pin, work):
    def patched(data):
        git("read-tree", pin, env=work)
        git("apply", "--cached", "--whitespace=nowarn", "-", env=work, data=data)
        return git("write-tree", env=work).strip()

    current = (ROOT / "player.patch").read_bytes()
    target = patched(current)
    original, desired = entries(pin, work), entries(target, work)

    def candidates():
        yield "current", target
        yield "unpatched", pin
        for label, patch in prior_patches(pin):
            if patch != current:
                yield label, patched(patch)

    for label, tree in candidates():
        old = entries(tree, work)
        names = sorted(n for n in original.keys() | old.keys() | desired.keys()
                       if old.get(n) != original.get(n) or desired.get(n) != original.get(n))
        if not matches(names, old):
            continue
        # The real index must still match HEAD for every file the fork manages.
        if git("diff", "--cached", "--name-only", "--no-renames", pin, "--", *names):
            raise SystemExit("Staged changes affect companion files. Review them before rebuilding.")
        if tree == target:
            print("Companion patch already current")
            return
        delta = git("diff", "--binary", "--no-renames", "--no-ext-diff", "--no-textconv",
                    "--src-prefix=a/", "--dst-prefix=b/", tree, target, env=work)
        git("read-tree", tree, env=work)
        present = [n for n in names if n in old]
        if present:
            git("add", "--refresh", "--force", "--", *present, env=work)
        for flags in (["--check"], []):
            git("apply", "--index", "--whitespace=nowarn", *flags, "-", env=work, data=delta)
        print("Applied companion patch from " + label)
        return
    raise SystemExit("Unrecognized player files. Review edits and local Cobalt history before rebuilding.")


def main():
    pin = re.search(rb"^rev=([a-f0-9]{40})$", (ROOT / "build-player.sh").read_bytes(), re.M)
    if not pin or PLAYER.is_symlink() or not (PLAYER / ".git").exists() or git("rev-parse", "HEAD").strip() != pin[1]:
        raise SystemExit("Expected player at the reviewed HDRTube revision. Review the checkout before rebuilding.")
    with tempfile.TemporaryDirectory() as tmp:
        objects = git("rev-parse", "--path-format=absolute", "--git-path", "objects").decode().strip()
        work = dict(ENV, GIT_INDEX_FILE=tmp + "/index", GIT_OBJECT_DIRECTORY=tmp,
                    GIT_ALTERNATE_OBJECT_DIRECTORIES=objects)
        update(pin[1], work)


if __name__ == "__main__":
    try:
        main()
    except subprocess.CalledProcessError:
        raise SystemExit("Player update stopped. Review the patch and Git output before rebuilding.")
    except OSError as error:
        raise SystemExit(str(error))
