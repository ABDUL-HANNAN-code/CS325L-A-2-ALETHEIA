#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""ALETHEIA OS M6 experiments and graphs.

Measures the three algorithm pairs requested by the specification and writes
the raw measurements as CSV plus one PNG chart per experiment:

  1. Verification: x = image size (MiB), y = wall time (s), algorithms A/B.
  2. Chain check:  x = journal entries,  y = wall time (ms), algorithms A/B.
  3. Acquisition:  x = source size (MiB), y = wall time (s), algorithms A/B.

Every number in the CSVs comes from a real process run on this machine; no
timing value is hard-coded.  The extra-feature protection matrix is plotted
only when graphs/protection_experiment.csv exists (produced on a host booted
with the patched 6.12 kernel by extra-feature/experiment/protection_test.sh).

Usage:
    python3 graphs/experiment.py [--out-dir graphs] [--reps 5]
    python3 graphs/experiment.py --only-protection --out-dir graphs
"""

from __future__ import annotations

import argparse
import csv
import json
import os
import platform
import random
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
BIN = ROOT / "build"
MIB = 1024 * 1024

COLOR_A = "#2563eb"
COLOR_B = "#d97706"
INK = "#1f2937"
GRID = "#d1d5db"

VERIFY_SIZES = (1, 4, 16, 64, 128)
CHAIN_COUNTS = (100, 1000, 5000, 20000, 50000)
ACQ_SIZES = (1, 4, 16, 64, 128)


def run(cmd: list[str], timeout: float = 600.0) -> subprocess.CompletedProcess:
    return subprocess.run(
        cmd,
        capture_output=True,
        text=True,
        timeout=timeout,
        check=False,
    )


def write_csv(path: Path, rows: list[dict], fields: list[str]) -> None:
    with open(path, "w", newline="", encoding="utf-8") as fh:
        writer = csv.DictWriter(fh, fieldnames=fields)
        writer.writeheader()
        writer.writerows(rows)


def make_source(path: Path, size_bytes: int, seed: int = 0x5E57A4) -> None:
    """Create deterministic incompressible-enough test data."""
    block = random.Random(seed).randbytes(MIB)
    remaining = size_bytes
    with open(path, "wb") as fh:
        while remaining > 0:
            n = min(remaining, len(block))
            fh.write(block if n == len(block) else block[:n])
            remaining -= n


def warm_read(path: Path) -> None:
    with open(path, "rb") as fh:
        while fh.read(8 * MIB):
            pass


def environment_text(out_dir: Path, data_dir: Path) -> None:
    uname = platform.uname()
    cpu = ""
    try:
        for line in Path("/proc/cpuinfo").read_text().splitlines():
            if line.lower().startswith("model name"):
                cpu = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    mem = ""
    try:
        for line in Path("/proc/meminfo").read_text().splitlines():
            if line.startswith("MemTotal:"):
                mem = line.split(":", 1)[1].strip()
                break
    except OSError:
        pass
    gcc = run(["gcc", "--version"]).stdout.splitlines()
    lines = [
        "ALETHEIA OS experiment environment",
        f"generated_utc: {time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())}",
        f"system: {uname.system} {uname.release} {uname.version}",
        f"machine: {uname.machine}",
        f"hostname: {uname.node}",
        f"cpu: {cpu or 'unknown'}",
        f"memory_total: {mem or 'unknown'}",
        f"python: {platform.python_version()}",
        f"gcc: {gcc[0] if gcc else 'unknown'}",
        f"data_directory: {data_dir} (temporary files for sources, images and journals)",
        "page_cache: warm (source read once before timing; warm-up run discarded)",
        "storage: tmpfs preferred when it has >= 600 MiB free, otherwise /tmp; this",
        "         isolates CPU/copy/hash timing from WSL2 virtual-disk fsync stalls",
        "timing: wall clock via Python time.perf_counter around the process run",
    ]
    (out_dir / "environment.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def median_by(rows: list[dict], xkey: str, ykey: str) -> dict[str, list[tuple[float, float]]]:
    grouped: dict[tuple[str, float], list[float]] = {}
    for row in rows:
        grouped.setdefault((str(row["algo"]), float(row[xkey])), []).append(float(row[ykey]))
    series: dict[str, list[tuple[float, float]]] = {"A": [], "B": []}
    for (algo, x), values in sorted(grouped.items()):
        series.setdefault(algo, []).append((x, statistics.median(values)))
    for algo in series:
        series[algo].sort()
    return series


def plot_lines(
    rows: list[dict],
    xkey: str,
    ykey: str,
    xlabel: str,
    ylabel: str,
    title: str,
    out_png: Path,
    labels: dict[str, str],
    xfmt: str = "{:.0f}",
) -> None:
    series = median_by(rows, xkey, ykey)
    fig, ax = plt.subplots(figsize=(8.2, 4.6), dpi=160)
    styles = {"A": ("o", COLOR_A, "-"), "B": ("s", COLOR_B, "--")}
    for algo in ("A", "B"):
        pts = series.get(algo, [])
        if not pts:
            continue
        xs = [p[0] for p in pts]
        ys = [p[1] for p in pts]
        marker, color, ls = styles[algo]
        ax.plot(
            xs,
            ys,
            marker=marker,
            color=color,
            linestyle=ls,
            linewidth=2.0,
            markersize=6,
            label=labels[algo],
            zorder=3,
        )
        for x, y in (pts[0], pts[-1]):
            ax.annotate(
                f"{y:.3g}",
                (x, y),
                textcoords="offset points",
                xytext=(6, 7) if algo == "A" else (6, -14),
                fontsize=8,
                color=color,
            )
    ax.set_title(title, fontsize=12.5, fontweight="bold", color=INK, loc="left")
    ax.set_xlabel(xlabel, color=INK)
    ax.set_ylabel(ylabel, color=INK)
    ax.grid(True, which="major", color=GRID, linewidth=0.7, alpha=0.8)
    ax.set_axisbelow(True)
    ax.spines["top"].set_visible(False)
    ax.spines["right"].set_visible(False)
    ax.tick_params(colors=INK, labelsize=9)
    ax.xaxis.set_major_formatter(matplotlib.ticker.FuncFormatter(lambda v, _: xfmt.format(v)))
    ax.legend(frameon=False, fontsize=9, loc="upper left")
    fig.text(
        0.01,
        0.01,
        "ALETHEIA OS · median of repeated runs, warm page cache · machine details in graphs/environment.txt",
        fontsize=7.5,
        color="#6b7280",
    )
    fig.tight_layout(rect=(0, 0.035, 1, 1))
    fig.savefig(out_png, facecolor="white")
    plt.close(fig)


# --------------------------------------------------------------------------
# 1. Verification (verify_worker algorithms A and B)
# --------------------------------------------------------------------------


def run_verify(out_dir: Path, tmp: Path, sizes: tuple[int, ...], reps: int) -> None:
    rows: list[dict] = []
    print("== verification experiment ==")
    for size in sizes:
        src = tmp / f"verify-image-{size}.raw"
        make_source(src, size * MIB)
        warm_read(src)
        for algo in ("A", "B"):
            r = run([str(BIN / "verify_worker"), "--image", str(src), "--progress-fd", "1", "--algo", algo])
            if r.returncode != 0 or "RESULT|OK|" not in r.stdout:
                raise RuntimeError(f"warm-up verify_worker algo {algo} failed: {r.stdout} {r.stderr}")
        for rep in range(reps):
            order = ("A", "B") if rep % 2 == 0 else ("B", "A")
            for algo in order:
                start = time.perf_counter()
                r = run([str(BIN / "verify_worker"), "--image", str(src), "--progress-fd", "1", "--algo", algo])
                elapsed = time.perf_counter() - start
                if r.returncode != 0 or "RESULT|OK|" not in r.stdout:
                    raise RuntimeError(f"verify_worker algo {algo} failed: {r.stdout} {r.stderr}")
                rows.append(
                    {
                        "size_mb": size,
                        "algo": algo,
                        "run": rep,
                        "seconds": f"{elapsed:.6f}",
                        "throughput_mb_s": f"{size / elapsed:.2f}",
                    }
                )
        print(f"  {size:>4} MiB done")
        src.unlink(missing_ok=True)
    write_csv(
        out_dir / "verify_results.csv",
        rows,
        ["size_mb", "algo", "run", "seconds", "throughput_mb_s"],
    )
    plot_lines(
        rows,
        "size_mb",
        "seconds",
        "Evidence image size (MiB)",
        "Verification time (s)",
        "Verification: SHA-256 + BLAKE2b-256, sequential (A) vs parallel (B)",
        out_dir / "verify_time.png",
        {
            "A": "Algorithm A — sequential, one thread",
            "B": "Algorithm B — two threads, 512 KB stacks",
        },
    )


# --------------------------------------------------------------------------
# 2. Chain verification (chain_check algorithms A and B)
# --------------------------------------------------------------------------


def run_chain(out_dir: Path, tmp: Path, counts: tuple[int, ...], reps: int) -> None:
    rows: list[dict] = []
    print("== chain check experiment ==")
    for algo in ("A", "B"):
        for count in counts:
            db = tmp / f"chain-{algo}-{count}.db"
            for suffix in ("", "-wal", "-shm"):
                try:
                    os.unlink(str(db) + suffix)
                except FileNotFoundError:
                    pass
            case_id = f"CASE-CHAIN-{algo}-{count}"
            r = run([str(BIN / "gen_journal"), str(db), case_id, algo, str(count)])
            if r.returncode != 0:
                raise RuntimeError(f"gen_journal failed: {r.stdout} {r.stderr}")
            probe = run([str(BIN / "chain_check"), "--db", str(db), "--case", case_id, "--algo", algo, "--json"])
            if probe.returncode != 0:
                raise RuntimeError(f"chain_check probe failed: {probe.stdout} {probe.stderr}")
            info = json.loads(probe.stdout)
            if not info.get("valid") or info.get("entries") != count + 1:
                raise RuntimeError(f"unexpected chain status: {info}")
            for rep in range(reps):
                start = time.perf_counter()
                r = run([str(BIN / "chain_check"), "--db", str(db), "--case", case_id, "--algo", algo])
                elapsed_ms = (time.perf_counter() - start) * 1000.0
                if r.returncode != 0 or not r.stdout.startswith("CHAIN|valid|"):
                    raise RuntimeError(f"chain_check algo {algo} failed: {r.stdout} {r.stderr}")
                rows.append(
                    {
                        "entries": info["entries"],
                        "algo": algo,
                        "run": rep,
                        "milliseconds": f"{elapsed_ms:.4f}",
                    }
                )
        print(f"  algorithm {algo} done ({counts[-1] + 1:+d} max entries)")
    write_csv(
        out_dir / "chain_results.csv",
        rows,
        ["entries", "algo", "run", "milliseconds"],
    )
    plot_lines(
        rows,
        "entries",
        "milliseconds",
        "Journal entries in the case database",
        "Chain verification time (ms)",
        "Custody chain verification: SHA-256 links (A) vs BLAKE2b-256 links (B)",
        out_dir / "chain_time.png",
        {
            "A": "Algorithm A — SHA-256 chain link",
            "B": "Algorithm B — BLAKE2b-256 chain link",
        },
    )


# --------------------------------------------------------------------------
# 3. Acquisition (aletheia acquire -> acq_worker algorithms A and B)
# --------------------------------------------------------------------------


def run_acquisition(out_dir: Path, tmp: Path, sizes: tuple[int, ...], reps: int) -> None:
    rows: list[dict] = []
    print("== acquisition experiment ==")
    case = tmp / "CASE-ACQ-EXP"
    r = run([str(BIN / "aletheia"), "init", str(case), "--case-id", "CASE-ACQ-EXP", "--examiner", "Experiment"])
    if r.returncode != 0:
        raise RuntimeError(f"case init failed: {r.stdout} {r.stderr}")

    # Run custodyd so the custody FIFO has a reader: a missing daemon would
    # add a 400 ms FIFO connect timeout to every acquire and hide the
    # acquisition algorithm being measured.
    dlog = tmp / "custodyd-exp.log"
    logfh = open(dlog, "w", encoding="utf-8")
    daemon = subprocess.Popen(
        [str(BIN / "aletheia"), "daemon", str(case), "--interval", "3000"],
        stdout=logfh,
        stderr=subprocess.STDOUT,
    )
    try:
        deadline = time.time() + 5.0
        ready = False
        while time.time() < deadline:
            if daemon.poll() is not None:
                break
            try:
                if "custodyd ready" in dlog.read_text(encoding="utf-8", errors="replace"):
                    ready = True
                    break
            except OSError:
                pass
            time.sleep(0.05)
        if not ready:
            raise RuntimeError(f"custodyd did not become ready: {dlog.read_text(errors='replace')}")

        for size in sizes:
            src = tmp / f"acq-source-{size}.raw"
            make_source(src, size * MIB)
            warm_read(src)
            for algo in ("A", "B"):
                warm_id = f"EV-WARM-{size}-{algo}"
                r = run(
                    [
                        str(BIN / "aletheia"),
                        "acquire",
                        str(case),
                        str(src),
                        "--id",
                        warm_id,
                        "--label",
                        "warm-up",
                        "--algo",
                        algo,
                        "--no-verify",
                    ]
                )
                lines = r.stdout.splitlines()
                if r.returncode != 0 or not any(line.startswith("ACQUIRED|") for line in lines):
                    raise RuntimeError(f"acquisition warm-up failed: {r.stdout} {r.stderr}")
                (case / "evidence" / f"{warm_id}.raw").unlink(missing_ok=True)
            for rep in range(reps):
                order = ("A", "B") if rep % 2 == 0 else ("B", "A")
                for algo in order:
                    ev_id = f"EV-ACQ-{size}-{algo}-{rep}"
                    start = time.perf_counter()
                    r = run(
                        [
                            str(BIN / "aletheia"),
                            "acquire",
                            str(case),
                            str(src),
                            "--id",
                            ev_id,
                            "--label",
                            f"{size} MiB algorithm {algo} run {rep}",
                            "--algo",
                            algo,
                            "--no-verify",
                        ]
                    )
                    elapsed = time.perf_counter() - start
                    lines = r.stdout.splitlines()
                    if r.returncode != 0 or not any(line.startswith("ACQUIRED|") for line in lines):
                        raise RuntimeError(f"acquire algo {algo} failed: {r.stdout} {r.stderr}")
                    image = case / "evidence" / f"{ev_id}.raw"
                    if not image.exists():
                        raise RuntimeError(f"missing acquired image {image}")
                    image.unlink()
                    rows.append(
                        {
                            "size_mb": size,
                            "algo": algo,
                            "run": rep,
                            "seconds": f"{elapsed:.6f}",
                            "throughput_mb_s": f"{size / elapsed:.2f}",
                        }
                    )
            print(f"  {size:>4} MiB done")
            src.unlink(missing_ok=True)
    finally:
        if daemon.poll() is None:
            daemon.terminate()
            try:
                daemon.wait(timeout=5)
            except subprocess.TimeoutExpired:
                daemon.kill()
                daemon.wait(timeout=3)
        logfh.close()

    write_csv(
        out_dir / "acquisition_results.csv",
        rows,
        ["size_mb", "algo", "run", "seconds", "throughput_mb_s"],
    )
    plot_lines(
        rows,
        "size_mb",
        "seconds",
        "Source image size (MiB)",
        "Acquisition time (s)",
        "Acquisition: single-thread loop (A) vs reader/writer ring buffer (B)",
        out_dir / "acquisition_time.png",
        {
            "A": "Algorithm A — single-thread read→write loop",
            "B": "Algorithm B — two threads, 1 MiB ring slots",
        },
    )


# --------------------------------------------------------------------------
# 4. Extra feature: protection matrix (plotted only from measured CSV)
# --------------------------------------------------------------------------


def plot_protection(out_dir: Path) -> bool:
    csv_path = out_dir / "protection_experiment.csv"
    if not csv_path.exists():
        return False
    with open(csv_path, newline="", encoding="utf-8") as fh:
        rows = list(csv.DictReader(fh))
    attempts = ["write", "dd", "mkfs", "discard"]
    states = ["unprotected", "protected"]
    table: dict[tuple[str, str], str] = {}
    for row in rows:
        attempt = row.get("attempt", "")
        state = row.get("protection", "")
        result = row.get("result", "")
        if attempt in attempts and state in states and result:
            table[(attempt, state)] = result
    if len(table) < len(attempts) * len(states):
        print(f"  protection CSV incomplete ({len(table)}/8); not plotting", file=sys.stderr)
        return False

    fig, ax = plt.subplots(figsize=(6.8, 3.6), dpi=160)
    palette = {"permitted": "#dcfce7", "blocked": "#fee2e2"}
    text_color = {"permitted": "#166534", "blocked": "#991b1b"}
    for yi, attempt in enumerate(attempts):
        for xi, state in enumerate(states):
            result = table[(attempt, state)]
            color = palette.get(result, "#f3f4f6")
            ax.add_patch(
                plt.Rectangle((xi, len(attempts) - 1 - yi), 1, 1, facecolor=color, edgecolor="white", linewidth=2)
            )
            ax.text(
                xi + 0.5,
                len(attempts) - 1 - yi + 0.5,
                result,
                ha="center",
                va="center",
                fontsize=10,
                fontweight="bold",
                color=text_color.get(result, INK),
            )
    ax.set_xlim(0, len(states))
    ax.set_ylim(0, len(attempts))
    ax.set_xticks([x + 0.5 for x in range(len(states))])
    ax.set_xticklabels(["Unprotected (flag=0)", "Protected (flag=1)"], fontsize=9)
    ax.set_yticks([len(attempts) - 1 - y + 0.5 for y in range(len(attempts))])
    ax.set_yticklabels(["write()", "dd (write)", "mkfs.ext4", "BLKDISCARD"], fontsize=9)
    ax.tick_params(length=0)
    for spine in ax.spines.values():
        spine.set_visible(False)
    ax.set_title(
        "Extra feature: session-scoped block-device write protection",
        fontsize=11.5,
        fontweight="bold",
        color=INK,
        loc="left",
    )
    fig.text(
        0.01,
        0.01,
        "Measured on patched Linux 6.12 in QEMU. Blocked: the program failed and the raw data did not change.",
        fontsize=7.5,
        color="#6b7280",
    )
    fig.tight_layout(rect=(0, 0.04, 1, 1))
    fig.savefig(out_dir / "protection_matrix.png", facecolor="white")
    plt.close(fig)
    return True


def pick_data_dir() -> Path:
    shm = Path("/dev/shm")
    try:
        if shm.is_dir():
            st = os.statvfs(shm)
            if st.f_bavail * st.f_frsize >= 600 * MIB:
                return shm
    except OSError:
        pass
    return Path("/tmp")


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--out-dir", default=str(ROOT / "graphs"))
    ap.add_argument("--reps", type=int, default=5)
    ap.add_argument("--verify-sizes", default=",".join(map(str, VERIFY_SIZES)))
    ap.add_argument("--chain-counts", default=",".join(map(str, CHAIN_COUNTS)))
    ap.add_argument("--acq-sizes", default=",".join(map(str, ACQ_SIZES)))
    ap.add_argument("--only-protection", action="store_true", help="only plot the protection matrix from an existing CSV")
    args = ap.parse_args(argv)

    out_dir = Path(args.out_dir).resolve()
    out_dir.mkdir(parents=True, exist_ok=True)

    if args.only_protection:
        if plot_protection(out_dir):
            print(f"wrote {out_dir / 'protection_matrix.png'}")
            return 0
        print("graphs/protection_experiment.csv missing or incomplete", file=sys.stderr)
        return 1

    for name in ("aletheia", "verify_worker", "acq_worker", "chain_check", "gen_journal"):
        if not os.access(BIN / name, os.X_OK):
            print(f"missing {BIN / name}; run `make all experiment-bins` first", file=sys.stderr)
            return 2

    sizes = tuple(int(x) for x in args.verify_sizes.split(",") if x.strip())
    counts = tuple(int(x) for x in args.chain_counts.split(",") if x.strip())
    acq_sizes = tuple(int(x) for x in args.acq_sizes.split(",") if x.strip())

    data_root = pick_data_dir()
    environment_text(out_dir, data_root)
    tmp = Path(tempfile.mkdtemp(prefix="aletheia-exp-", dir=str(data_root)))
    print(f"temporary experiment data: {tmp}")
    try:
        run_verify(out_dir, tmp, sizes, args.reps)
        run_chain(out_dir, tmp, counts, args.reps)
        run_acquisition(out_dir, tmp, acq_sizes, args.reps)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    if plot_protection(out_dir):
        print(f"wrote {out_dir / 'protection_matrix.png'}")
    else:
        print(
            "note: graphs/protection_experiment.csv not present; protection_matrix.png not generated\n"
            "      run extra-feature/experiment/protection_test.sh on the patched kernel, then\n"
            "      python3 graphs/experiment.py --only-protection"
        )
    print("experiments complete")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
