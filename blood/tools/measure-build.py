#!/usr/bin/env python3
"""Offline build comparison. Every edit and all outputs live in a disposable copy."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import tempfile
from time import perf_counter

root = Path(__file__).resolve().parents[2]
cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache"))
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("language", choices=["rust", "blood"])
parser.add_argument("profile", choices=["release", "dev", "check"])
parser.add_argument("--jobs", type=int, default=6)
parser.add_argument("--runs", type=int, default=3)
parser.add_argument("--memory", action="store_true", help="sample clean build tree PSS on Linux")
args = parser.parse_args()
if args.jobs < 1 or args.runs < 1:
    parser.error("--jobs and --runs must both be positive")
rust = args.language == "rust"
check = args.profile == "check"


def command(change):
    if rust:
        # Changing Cargo's package set also changes dependency feature unification.
        cmd = [
            "cargo",
            "check" if check else "build",
            "--offline",
            "--locked",
            "-j",
            str(args.jobs),
            "-p",
            "actas",
            "-p",
            "actasd",
        ]
        if args.profile == "release":
            cmd.append("--release")
        return cmd
    if check:
        return ["make", "check"]
    parallel = min(3, args.jobs)
    workers = args.jobs if change == "clean" else args.jobs // parallel
    return ["make", f"-j{parallel}", f"PROFILE={args.profile}", f"BLOOD_JOBS={workers}"]


def tree_pss(pid):
    proc = Path("/proc") / str(pid)
    children = set()
    try:
        with (proc / "smaps_rollup").open() as mem:
            own = next((int(s.split()[1]) for s in mem if s.startswith("Pss:")), 0)
        for task in proc.glob("task/*/children"):
            try:
                children.update(task.read_text().split())
            except (FileNotFoundError, ProcessLookupError):
                pass  # The compiler thread finished.
    except (FileNotFoundError, ProcessLookupError):
        return 0
    return own + sum(map(tree_pss, children))


def measure(change, sample=0):
    peak = 0
    start = perf_counter()
    with subprocess.Popen(command(change), cwd=source, env=env, stdout=log, stderr=log) as process:
        if args.memory and change == "clean":
            fd = os.pidfd_open(process.pid)
            try:
                while not select.select([fd], [], [], 0.1)[0]:
                    peak = max(peak, tree_pss(process.pid))
            finally:
                os.close(fd)
        _, code, usage = os.wait4(process.pid, 0)
        process.returncode = os.waitstatus_to_exitcode(code)
        if process.returncode:
            log.seek(0)
            raise RuntimeError(log.read()[-4000:])
    wall = perf_counter() - start
    result = dict(
        language=args.language,
        profile=args.profile,
        change=change,
        sample=sample,
        wall_s=round(wall, 4),
        cpu_s=round(usage.ru_utime + usage.ru_stime, 4),
        maxrss_kib=usage.ru_maxrss,
    )
    if peak:
        result["sampled_tree_pss_kib"] = peak
    if change == "clean":
        outputs = [tmp / "target"] if rust else [source / "target", tmp / "cache"]
        result["build_bytes"] = sum(p.stat().st_size for d in outputs for p in d.rglob("*") if p.is_file())
    if not check:
        out = (
            tmp / "target" / ("release" if args.profile == "release" else "debug")
            if rust
            else source / "target" / args.profile
        )
        paths = {"actas": out / "actas", "actasd": out / "actasd"}
        if not rust:
            paths["ui"] = out / ".actas-ui/actas"
        for name, path in paths.items():
            with path.open("rb") as stream:
                digest = hashlib.file_digest(stream, "sha256").digest()
            affected = change == "core" or (change == "ui" and name == ("actas" if rust else "ui"))
            if affected and previous[name] == digest:
                raise RuntimeError(f"{name} did not reflect the edit")
            previous[name] = digest
        if change == "clean":
            result["bytes"] = {name: p.stat().st_size for name, p in paths.items()}
    print(json.dumps(result), flush=True)


cache.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="actas-build-", dir=cache) as work:
    tmp = Path(work)
    source = tmp / "src"
    shutil.copytree(
        root / ("desktop" if rust else "blood"),
        source,
        ignore=shutil.ignore_patterns("target", ".git", "__pycache__"),
    )
    env = dict(os.environ, CARGO_TARGET_DIR=str(tmp / "target"), BLOOD_JOBS=str(args.jobs))
    previous = {}
    if not rust:
        env.update(
            XDG_CACHE_HOME=str(tmp / "cache"),
            BLOOD_PKG_CACHE=os.environ.get("BLOOD_PKG_CACHE", str(cache / "blood/v1/pkgs")),
        )
        for variable in ("BLOOD_CACHE_DIR", "BLOOD_OBJ_CACHE"):
            env.pop(variable, None)
    with (tmp / "build.log").open("w+") as log:
        measure("clean")
        measure("unchanged")
        # Real edits to the same default colour and the same duration conversion.
        for change, path, old in [
            ("ui", "crates/actas/src/ui/theme.rs" if rust else "app/theme.blood", "0xcba6f7"),
            ("core", "crates/actas-core/src/lib.rs" if rust else "core/base.blood", "/ 1000"),
        ]:
            path = source / path
            original = path.read_text()
            assert old in original
            for i in range(1, args.runs + 1):
                new = hex(0xCBA6F7 + i) if change == "ui" else f"/ {1000 + i}"
                path.write_text(original.replace(old, new, 1))
                measure(change, i)
