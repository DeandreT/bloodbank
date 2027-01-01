"""Run from the repository root with Blood 0.0.27 on PATH."""

import os
from pathlib import Path
import re
import shutil
import tempfile

from timing import Report, label


LIBRARIES = Path("libraries")
COMMIT = "635fdfc3b31d20361847ba01d5da6d3fd8193937"  # anomalyco/blood v0.0.27
VM_TESTS = {
    "efferent": ["src/fibers_tests.blood"],
    "graft": ["tasks_tests.blood"],
    "perfusion": ["deterministic_tests.blood", "fibers_tests.blood"],
}


def prepare(root, run):
    lock = root / "package.lock"
    if not lock.exists():
        if any("source: .Blood" in p.read_text() for p in root.glob("package.blood")):
            raise ValueError(f"missing {lock}")
        return
    original = lock.read_text()
    count = original.count("LockedDep {")
    for field, value in (("url", "https://github.com/anomalyco/blood.git"), ("commit", COMMIT)):
        if not count or re.findall(rf'{field}:\s*"([^"]*)"', original) != [value] * count:
            raise ValueError(f"expected Blood 0.0.27 dependencies in {lock}")
    print("blood pkg fetch", flush=True)
    run("fetch", ["blood", "pkg", "fetch"], cwd=root)
    if lock.read_text() != original:
        raise ValueError(f"fetch changed {lock}")


def test_groups(root):
    # Only these packages split their test files between engines or hosts.
    name = root.name
    if name == "carmine" or root == LIBRARIES / "paneo/app":
        # The desktop integration and nested host packages need separate setups.
        yield "native", [
            "host_tests.blood", "navigation_tests.blood", "storage_tests.blood", "windowless_tests.blood"
        ]
        return
    if name == "paneo":
        # The task suite mixes a deterministic fiber with host operations.
        # Complementary filters also cover new tests in the package.
        yield "native", ["--skip-tag", "vm"]
        yield "vm", ["--tag", "vm"]
        return
    if name in {"apheresis", "chimerism", "leukogram", "pulsus", "rouleaux", "serum"}:
        yield "native", []
        yield "vm", []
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


def stage_member(name, root):
    library = LIBRARIES / name
    member = root / name
    member.mkdir()
    # Each declared batch must match files, even when testing only the app.
    batched = name in ("aliquot", "serotype")
    for file in library.glob("*.blood"):
        if batched or not file.name.endswith("_tests.blood"):
            shutil.copy(file, member)
    manifest = member / "package.blood"
    text = manifest.read_text().replace('    toolchain: "0.0.27"\n', "")
    if batched:
        text = text.replace('"*', f'"{name}/*')
    if name == "afferent":
        # Only the workspace root may declare grants.
        start = text.index("    grants: [")
        stop = text.index("    ]\n", start) + len("    ]\n")
        grants = text[start:stop]
        if grants not in Path("examples/upload/workspace.blood").read_text():
            raise ValueError("upload workspace must preserve Afferent grants")
        text = text[:start] + text[stop:]
    if name == "capillary":
        # The upload workspace omits Capillary's model tests and uses Afferent's lock.
        text = text.replace('    test_deps: [Dep { name: "verify", source: .Blood }]\n', "")
    manifest.write_text(text)
    if name == "intima":
        shutil.copy(library / "native.c", member)


def stage_example(name, source, root):
    """Give the example and its libraries a common workspace pin."""
    stage_member(name, root)
    if source == Path("examples/upload"):
        stage_member("capillary", root)
        shutil.copy(LIBRARIES / "afferent/package.lock", root)
        shutil.copy(LIBRARIES / "capillary/blood-lint.json", root)
    if (source / "workspace.blood").exists():
        shutil.copytree(source, root, dirs_exist_ok=True)
        return

    app = root / source.name
    shutil.copytree(source, app)
    if name == "aliquot":
        # Compile the same README function as examples/buffered/run.sh.
        readme = (LIBRARIES / name / "README.md").read_text()
        marker = "<!-- retained-copy -->\n```blood\n"
        if readme.count(marker) != 1:
            raise ValueError("expected one retained-copy example")
        code, fence, _ = readme.split(marker)[1].partition("\n```\n")
        if not fence:
            raise ValueError("unterminated retained-copy example")
        (app / "copy.blood").write_text(code + "\n")
    if source.name == "catalog":
        (root / "catalog/package.lock").rename(root / "package.lock")
        (root / "workspace.blood").write_text("""Workspace {
    toolchain: "0.0.27"
    members: ["serotype", "catalog"]
    grants: [
        Grant { via: ["http", "schedule"], source: .Blood, caps: [.Clock] }
        Grant { via: ["http", "tls"], source: .Blood, caps: [.Fs] }
        Grant { via: ["http", "tls.io"], source: .Blood, caps: [.Fs, .Net] }
    ]
}
""")
    else:
        (root / "workspace.blood").write_text(
            f'Workspace {{ toolchain: "0.0.27", members: ["{name}", "{app.name}"] }}\n'
        )


def stage_workspace(name, source, root):
    """Match the source sets and grants in the standalone example guides."""
    library = LIBRARIES / name
    member = root / name
    if source.name == "unpack":
        shutil.copy(source / "workspace.blood", root)
        shutil.copytree(source / "receiver", root / "receiver")
        stage_member("hematocrit", root)
        stage_member("styptic", root)
        shutil.copy(LIBRARIES / "hematocrit/blood-lint.json", root)
        for src, dest in (("styptic/os", "styptic/os"), ("tetramer/lib", "tetramer")):
            (root / dest).mkdir()
            for file in (LIBRARIES / src).glob("*.blood"):
                if not file.name.endswith("_tests.blood"):
                    shutil.copy(file, root / dest)
        return
    if source.name == "scanner":
        shutil.copytree(source, root / "scanner")
        shutil.copy(source.parent / "workspace.blood", root)
        shutil.copytree(library, member)
    elif source.name == "completions":
        shutil.copytree(source, root / "completions")
        member.mkdir()
        for stem in ("channel", "group", "host", "net", "tasks", "time", "topic"):
            shutil.copy(library / f"{stem}.blood", member)
        (root / "workspace.blood").write_text("""Workspace {
    toolchain: "0.0.27"
    members: ["completions", "perfusion"]
}
""")
    elif source.name == "urn":
        member.mkdir()
        for stem in ("id", "text", "field", "non_nil"):
            shutil.copy(library / f"{stem}.blood", member)
        (root / "urn").mkdir()
        shutil.copy(source / "urn_tests.blood", root / "urn")
        (root / "workspace.blood").write_text(
            'Workspace { toolchain: "0.0.27", members: ["antigen", "urn"] }\n'
        )
        (member / "package.blood").write_text('Package { name: "antigen", src: ".", caps: [] }\n')
        (root / "urn/package.blood").write_text("""Package {
    name: "urn"
    src: "."
    caps: []
    deps: [Dep { name: "antigen", source: .Path { path: "../antigen" }, caps: [] }]
}
""")
        return
    else:
        return stage_example(name, source, root)

    manifest = (library / "package.blood").read_text()
    (member / "package.blood").write_text(manifest.replace('    toolchain: "0.0.27"\n', ""))


def verify(root, work, groups, run, entry=None, *, lock=False):
    prepare(root, run)
    env = dict(os.environ, BLOOD_DB=str(work / "store"), BLOOD_OFFLINE="1")

    def blood(phase, *args, engine=None):
        command = ["blood", *args]
        if engine:
            command.extend(["--json", "--slowest", "10000"])
        print(label(" ".join(map(str, command)), 4096), flush=True)
        run(phase, command, cwd=root, env=env, engine=engine)

    if lock:
        blood("lock", "pkg", "lock")
    # A fresh store needs an accepted snapshot before frozen commands.
    blood("initial check", "check")
    frozen = ("--frozen", "--read-only-store")
    blood("frozen check", "check", *frozen)
    blood("lint", "lint", *frozen)
    for engine, targets in groups:
        blood(engine, "test", *frozen, "--engine", engine, *targets, engine=engine)
    if entry:
        binary = work / "demo"
        blood("build", "build", entry, *frozen, "-o", binary)
        command = [binary]
        if entry == "trails.main":
            command = ["bash", "--noprofile", "--norc", root / "trails/check.sh", binary]
        run("run", command, cwd=work, env=env)


def library_roots():
    roots = sorted(p for p in LIBRARIES.iterdir() if p.is_dir() and (
        (p / "package.blood").is_file() or (p / "workspace.blood").is_file()
    ))
    if len(roots) < 34:
        raise ValueError("incomplete library checkout")
    for name in ("forma.xml", "paneo.app", "paneo.app.glx"):
        path = LIBRARIES.joinpath(*name.split("."))
        manifest = (path / "package.blood").read_text()
        if not re.search(rf'Package\s*\{{\s*name:\s*"{re.escape(name)}"', manifest):
            raise ValueError(f"expected {name} in {path}")
        # GLX needs separate native headers and an isolated display environment.
        if name != "paneo.app.glx":
            roots.append(path)
    return roots


def main():
    roots = library_roots()
    if os.environ.get("GITHUB_EVENT_NAME") == "pull_request":
        # Ubuntu's hosted image includes the OpenSSL development headers.
        roots.append(LIBRARIES / "crossmatch/provider")
    examples = {
        Path("examples/trails"): ("hilum", None, "trails.main"),
        Path("examples/porta"): ("porta", "catalog/main_tests.blood", "catalog.main"),
        Path("examples/perfusion"): ("perfusion", "frames/recovery_tests.blood", None),
        Path("examples/upload"): ("afferent", "relay/body_tests.blood", None),
        Path("examples/unpack"): ("hematocrit", "receiver/unpack_tests.blood", None),
        Path("examples/perfusion/completions"): ("perfusion", None, "completions.main"),
        Path("examples/venogram/scanner"): ("venogram", "scanner/main_tests.blood", "scanner.main"),
        Path("examples/urn"): ("antigen", "urn/urn_tests.blood", None),
        LIBRARIES / "serotype/catalog": ("serotype", "catalog/items_tests.blood", "catalog.main"),
        LIBRARIES / "serotype/lighting": ("serotype", "lighting/scene_tests.blood", None),
        LIBRARIES / "intima/examples/publication": ("intima", "publication/move_tests.blood", None),
        LIBRARIES / "aliquot/examples/buffered": (
            "aliquot", "buffered/main_tests.blood", "aliquot.buffered.main"
        ),
    }
    with Report() as report:
        for path in roots + list(examples):
            with report.package(path) as run, tempfile.TemporaryDirectory() as directory:
                work = Path(directory)
                if path in roots:
                    entry = "tetramer.demo.main" if path.name == "tetramer" else None
                    verify(path, work, test_groups(path), run, entry)
                else:
                    name, target, entry = examples[path]
                    root = work / "workspace"
                    root.mkdir()
                    stage_workspace(name, path, root)
                    groups = [] if target is None else [("native", [target])]
                    verify(root, work, groups, run, entry, lock=path.name in {"completions", "unpack"})


if __name__ == "__main__":
    main()
