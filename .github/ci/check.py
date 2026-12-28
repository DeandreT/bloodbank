"""Run from the repository root with Blood 0.0.23 on PATH."""

import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


LIBRARIES = Path("libraries")
COMMIT = "f3fc22cb0beab5bef698feaf274a7d472deb61af"  # anomalyco/blood v0.0.23
VM_TESTS = {
    "efferent": ["src/fibers_tests.blood"],
    "graft": ["tasks_tests.blood"],
    "perfusion": ["deterministic_tests.blood", "fibers_tests.blood"],
}


def prepare(root):
    lock = root / "package.lock"
    if not lock.exists():
        if any("source: .Blood" in p.read_text() for p in root.glob("package.blood")):
            raise ValueError(f"missing {lock}")
        return
    original = lock.read_text()
    count = original.count("LockedDep {")
    for field, value in (("url", "https://github.com/anomalyco/blood.git"), ("commit", COMMIT)):
        if not count or re.findall(rf'{field}:\s*"([^"]*)"', original) != [value] * count:
            raise ValueError(f"expected Blood 0.0.23 dependencies in {lock}")
    print("blood pkg fetch", flush=True)
    subprocess.run(["blood", "pkg", "fetch"], cwd=root, check=True)
    if lock.read_text() != original:
        raise ValueError(f"fetch changed {lock}")


def test_groups(root):
    # Only these packages split their test files between engines or hosts.
    name = root.name
    if name == "carmine":
        # The desktop integration and nested host packages need separate setups.
        yield "native", ["host_tests.blood", "storage_tests.blood", "windowless_tests.blood"]
        return
    if name not in VM_TESTS:
        yield "native", []
        return
    vm = VM_TESTS[name]
    files = {str(p.relative_to(root)) for p in root.rglob("*_tests.blood")}
    native = sorted(files.difference(vm))
    if not native or not files.issuperset(vm):
        raise ValueError(f"check the test selection for {name}")
    yield "native", native
    if vm:
        yield "vm", vm


def stage_example(name, root):
    """Give the example and its library a common workspace pin."""
    library = LIBRARIES / name
    member = root / name
    member.mkdir()
    for source in library.glob("*.blood"):
        if not source.name.endswith("_tests.blood"):
            shutil.copy(source, member)
    manifest = member / "package.blood"
    text = manifest.read_text().replace('    toolchain: "0.0.23"\n', "")
    if name == "serotype":
        text = text.replace('"*', '"serotype/*')
        shutil.copytree(library / "catalog", root / "catalog")
        (root / "catalog/package.lock").rename(root / "package.lock")
        (root / "workspace.blood").write_text("""Workspace {
    toolchain: "0.0.23"
    members: ["serotype", "catalog"]
    grants: [
        Grant { via: ["http", "schedule"], caps: [.Clock] }
        Grant { via: ["http", "tls"], caps: [.Fs] }
        Grant { via: ["http", "tls.io"], caps: [.Fs, .Net] }
    ]
}
""")
    else:
        shutil.copytree(Path("examples") / name, root, dirs_exist_ok=True)
    manifest.write_text(text)


def verify(root, work, groups, entry=None):
    prepare(root)
    env = dict(os.environ, BLOOD_DB=str(work / "store"), BLOOD_OFFLINE="1")

    def blood(*args):
        print("blood", *args, flush=True)
        subprocess.run(["blood", *args], cwd=root, env=env, check=True)

    # A fresh store needs an accepted snapshot before frozen commands.
    blood("check")
    blood("check", "--frozen")
    blood("lint", "--frozen")
    for engine, targets in groups:
        blood("test", "--frozen", "--engine", engine, *targets)
    if entry:
        binary = work / "demo"
        blood("build", entry, "--frozen", "-o", binary)
        subprocess.run([binary], cwd=work, env=env, check=True)


def main():
    roots = sorted(p for p in LIBRARIES.iterdir() if p.is_dir())
    if len(roots) < 25:
        raise ValueError("incomplete library checkout")
    if os.environ.get("GITHUB_EVENT_NAME") == "pull_request":
        # Ubuntu's hosted image includes the OpenSSL development headers.
        roots.append(LIBRARIES / "crossmatch/provider")
    examples = {
        "porta": ("catalog/main_tests.blood", "catalog.main"),
        "perfusion": ("frames/recovery_tests.blood", None),
        "serotype": ("catalog/items_tests.blood", "catalog.main"),
    }
    failures = []
    for path in roots + [Path("examples") / name for name in examples]:
        print(f"::group::{path}", flush=True)
        try:
            with tempfile.TemporaryDirectory() as directory:
                work = Path(directory)
                if path in roots:
                    entry = "tetramer.demo.main" if path.name == "tetramer" else None
                    verify(path, work, test_groups(path), entry)
                else:
                    target, entry = examples[path.name]
                    root = work / "workspace"
                    root.mkdir()
                    stage_example(path.name, root)
                    verify(root, work, [("native", [target])], entry)
        except (OSError, ValueError, subprocess.CalledProcessError) as error:
            print(f"::error::{path}: {error}", flush=True)
            failures.append(str(path))
        finally:
            print("::endgroup::", flush=True)
    if failures:
        raise SystemExit("Failed: " + ", ".join(failures))


if __name__ == "__main__":
    main()
