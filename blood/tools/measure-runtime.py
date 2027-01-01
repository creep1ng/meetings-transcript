#!/usr/bin/env python3
"""Compare Actas programs in throwaway XDG directories, without a display or recording."""

import argparse
import hashlib
import json
import math
import os
from pathlib import Path
import select
import signal
import socket
import sqlite3
import struct
import subprocess as sp
import tempfile
from time import perf_counter, sleep


def emit(program, **result):
    print(json.dumps(dict(variant=labels[program], **result)), flush=True)


def timed(command, timeout=10, stderr=None):
    # A pidfd avoids millisecond polling delays on short commands. wait4 accounts for this PID only.
    with tempfile.TemporaryFile(dir=home) as out:
        start = perf_counter()
        with sp.Popen(command, env=env, stdout=out, stderr=stderr) as p:
            fd = os.pidfd_open(p.pid)
            try:
                if not select.select([fd], [], [], timeout)[0]:
                    p.kill()
                    raise sp.TimeoutExpired(command, timeout)
            finally:
                os.close(fd)
            _, code, r = os.wait4(p.pid, 0)
            p.returncode = os.waitstatus_to_exitcode(code)
            wall = perf_counter() - start
        out.seek(0)
        output = out.read()
    if p.returncode:
        raise RuntimeError(f"{command} exited with {p.returncode}: {output[:500]!r}")
    return output, wall, r


def transcribe(program, device, sample):
    output, wall, r = timed([program / "transcribe", mic, system, device], 180, sp.STDOUT)
    text = output.decode()
    if f"· {device}" not in text:
        raise RuntimeError(f"{program} failed to use {device}: {text[:500]}")
    lines = [s for s in text.splitlines() if s.startswith("[")]
    assert lines
    digest = hashlib.sha256("\n".join(lines).encode()).hexdigest()
    emit(
        program,
        device=device,
        sample=sample,
        wall_s=round(wall, 4),
        cpu_s=round(r.ru_utime + r.ru_stime, 4),
        maxrss_kib=r.ru_maxrss,
        segments=len(lines),
        sha256=digest,
    )
    return digest


def cli(program, *args):
    return timed([program / "actas", *args])[0]


def cli_rss(program, cmd):
    # Linux wait4 includes the pre-exec high-water mark. Python dwarfs these programs.
    probe = ["zsh", "-fc", 'TIMEFMT="%M"; time "$@" >/dev/null', "rss", program / "actas", *cmd]
    return [int(sp.run(probe, env=env, capture_output=True, timeout=10, check=True).stderr) for _ in range(9)]


def footprint(program, pid, device):
    # Count all actasd processes, including a separate inference worker. The GUI is measured separately.
    pids = {pid}
    for task in Path(f"/proc/{pid}/task").glob("*/children"):
        try:
            for child in task.read_text().split():
                if Path(f"/proc/{child}/exe").resolve() == program / "actasd":
                    pids.add(int(child))
        except (FileNotFoundError, ProcessLookupError):
            pass
    pss = sum(
        int(line.split()[1])
        for process in pids
        for line in Path(f"/proc/{process}/smaps_rollup").read_text().splitlines()
        if line.startswith("Pss:")
    )
    result = dict(processes=len(pids), pss_kib=pss)
    if device == "cuda":
        rows = sp.check_output(
            ["nvidia-smi", "--query-compute-apps=pid,used_memory", "--format=csv,noheader,nounits"],
            env=env,
            text=True,
            timeout=10,
        )
        result["vram_mib"] = sum(
            int(m) for n, m in (line.split(",") for line in rows.splitlines()) if int(n) in pids
        )
    return result


def stop_ui(program):
    # The daemon starts a detached window process. Only stop our own socket peer.
    try:
        with socket.socket(socket.AF_UNIX) as s:
            s.connect(str(home / "actas-ui.sock"))
            pid = struct.unpack("3i", s.getsockopt(socket.SOL_SOCKET, socket.SO_PEERCRED, 12))[0]
            if Path(f"/proc/{pid}/exe").resolve() in (program / "actas", program / ".actas-ui/actas"):
                os.kill(pid, signal.SIGTERM)
    except OSError:
        pass


def daemon(program, device, sample, db):
    with config.open("w") as f:
        f.write(
            f'[detection]\npipewire_mic=false\nwindow_title=false\non_detect="ignore"\n'
            f'[transcription]\ndevice="{device}"\nunload_after_secs=5\n[storage]\nrecordings_dir="{home}"\n'
        )
    start = perf_counter()
    with sp.Popen([program / "actasd"], env=env, stdout=sp.DEVNULL) as p:
        try:
            while json.loads(cli(program, "status", "--json"))["state"] != "idle":
                assert p.poll() is None and perf_counter() - start < 10
                sleep(0.002)
            ready = perf_counter() - start
            sleep(0.5)
            pss = footprint(program, p.pid, "cpu")["pss_kib"]
            emit(program, device=device, sample=sample, ready_ms=round(ready * 1000, 3), idle_pss_kib=pss)
            if sample:
                return
            (home / "transcript.md").unlink(missing_ok=True)
            cli(program, "transcribe", "m5")
            start = perf_counter()
            while True:
                row = db.execute("select status,model,error from meetings where id='m5'").fetchone()
                assert row[0] != "failed" and p.poll() is None and perf_counter() - start < 120, row
                if row[0] == "done" and (home / "transcript.md").exists():
                    break
                sleep(0.01)
            assert row[1].endswith(device), row
            seg = db.execute(
                "select start_ms,end_ms,track,label,text from segments join speakers "
                "on speaker_id=speakers.id where segments.meeting_id='m5' order by segments.id"
            ).fetchall()
            emb = {
                (k, v): struct.unpack(f"<{len(b)//4}f", b)
                for k, v, b in db.execute(
                    "select track,label,embedding from speakers where meeting_id='m5' and embedding is not null"
                )
            }
            assert seg and emb
            assert seg[0][-1].encode() in cli(program, "export", "m5", "srt")
            assert seg[-1][-1] in (home / "transcript.md").read_text()
            assert json.loads(cli(program, "export", "m5", "json"))
            loaded = footprint(program, p.pid, device)
            sleep(17)  # Rust checks for idle models every 15 seconds.
            emit(program, device=device, loaded=loaded, after_idle=footprint(program, p.pid, device))
            return seg, emb
        finally:
            if p.poll() is None:
                p.terminate()
            try:
                p.wait(10)
            except sp.TimeoutExpired:
                p.kill()
                raise
            stop_ui(program)


def compare(programs):
    cli(programs[0], "list")
    with sqlite3.connect(data / "actas.db", isolation_level=None) as db:
        db.executemany(
            "insert into meetings(id,title,started_at,duration_ms,dir,has_video,status) "
            "values(?,?,?,248000,?,0,'done')",
            [(f"m{i}", f"La reunión {i}", 1000000 * (1 + i), str(home)) for i in range(1, 6)],
        )
        db.execute("insert into speakers(id,meeting_id,track,label,color) values(1,'m1','mic','Yo',0)")
        db.execute(
            "insert into segments(meeting_id,speaker_id,start_ms,end_ms,text) values('m1',1,200,850,'Una frase')"
        )
        for cmd in (["list"], ["status", "--json"], ["--help"], ["export", "m1", "srt"]):
            times = {p: dict(ms=[], cpu_ms=[]) for p in programs}
            for i in range(66):
                for program in rotated(programs, i):
                    out, wall, r = timed([program / "actas", *cmd])
                    if i:
                        times[program]["ms"].append(round(wall * 1000, 4))
                        times[program]["cpu_ms"].append(round((r.ru_utime + r.ru_stime) * 1000, 4))
                    elif cmd[0] == "list":
                        assert out == cli(programs[0], *cmd)
                    elif cmd[0] == "export":
                        assert b"Una frase" in out
                    elif cmd[0] == "status":
                        assert json.loads(out)["state"] == "offline"
            for p, v in times.items():
                emit(p, command=cmd[0], rss_kib=cli_rss(p, cmd), **v)
        for device in args.devices:
            for i in range(args.runs + 1):
                for program in rotated(programs, i):
                    digest = transcribe(program, device, i)
                    if not i and program == programs[0]:
                        ref = digest
                    assert digest == ref, program
            for i in range(args.runs):
                for program in rotated(programs, i):
                    result = daemon(program, device, i, db)
                    if i:
                        continue
                    seg, emb = result
                    if program == programs[0]:
                        rows, voices = seg, emb
                    assert rows == seg and voices.keys() == emb.keys(), program
                    scores = [
                        math.sumprod(v, voices[k]) / math.hypot(*v) / math.hypot(*voices[k])
                        for k, v in emb.items()
                    ]
                    emit(
                        program,
                        device=device,
                        cosines=scores,
                        segments=len(seg),
                        timed_sha256=hashlib.sha256(json.dumps(seg).encode()).hexdigest(),
                    )
                    assert min(scores) > 0.999, program


def rotated(programs, i):
    start = i % len(programs)
    return programs[start:] + programs[:start]


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("audio", type=Path, help="directory from fixture.py")
parser.add_argument("models", type=Path, help="local Actas models directory")
parser.add_argument(
    "programs", nargs="+", type=Path, help="directories with actas, actasd and transcribe, reference first"
)
parser.add_argument("--devices", nargs="+", choices=["cpu", "cuda"], default=["cuda", "cpu"])
parser.add_argument("--runs", type=int, default=5, choices=range(1, 51))
args = parser.parse_args()
if not __debug__:
    parser.error("These checks require Python assertions. Run without -O.")
programs = [p.resolve(strict=True) for p in args.programs]
labels = {p: p.name for p in programs}
if len(set(labels.values())) != len(programs):
    labels = {p: p.parents[1].name for p in programs}
if len(set(labels.values())) != len(programs):
    parser.error("Use separate directories with distinct names for each variant")
cache = Path(os.environ.get("XDG_CACHE_HOME", Path.home() / ".cache"))
cache.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(prefix="actas-run-", dir=cache) as tmp:
    home = Path(tmp)
    data = home / "data/actas"
    data.mkdir(parents=True)
    (data / "models").symlink_to(args.models.resolve(strict=True))
    config = home / "config/actas/config.toml"
    config.parent.mkdir(parents=True)
    mic, system = home / "mic.wav", home / "system.wav"
    for track in (mic, system):
        track.symlink_to((args.audio / track.name).resolve(strict=True))
    addr = f"unix:path={home}/bus"
    env = {
        k: v
        for k, v in os.environ.items()
        if k in ["LANG", "LD_LIBRARY_PATH", "ORT_DYLIB_PATH", "CUDA_VISIBLE_DEVICES"]
    }
    env.update(
        HOME=tmp,
        PATH="/usr/bin:/bin",
        XDG_RUNTIME_DIR=tmp,
        XDG_DATA_HOME=str(home / "data"),
        XDG_CONFIG_HOME=str(home / "config"),
        XDG_DATA_DIRS=str(home / "share"),
        DBUS_SESSION_BUS_ADDRESS=addr,
        PULSE_SERVER=f"unix:{home}/pulse/native",
        PIPEWIRE_REMOTE="actas-test",
    )
    # No service directories: a private bus must not activate portals or mount GVFS.
    bus_config = home / "bus.conf"
    bus_config.write_text("""<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen>
        <auth>EXTERNAL</auth><policy context="default"><allow own="*"/>
        <allow send_destination="*"/><allow receive_sender="*"/></policy></busconfig>""")
    with sp.Popen(
        [
            "dbus-daemon",
            f"--config-file={bus_config}",
            "--nofork",
            "--nopidfile",
            f"--address={addr}",
            "--print-address=1",
        ],
        env=env,
        stdout=sp.PIPE,
    ) as bus:
        try:
            if not bus.stdout.readline():
                raise RuntimeError("Could not start the private D-Bus")
            sp.run(["gst-inspect-1.0", "--exists", "pulsesrc"], env=env, check=True)
            compare(programs)
        finally:
            bus.terminate()
