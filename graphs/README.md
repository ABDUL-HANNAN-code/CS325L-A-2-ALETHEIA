# M6 experiments and graphs

This directory holds the measured A/B algorithm experiments required by the
OS Lab semester project. Every number comes from a real process run on the
machine described in `environment.txt`; nothing is estimated or fabricated.

## How to reproduce

```sh
# from the repository root, on Linux with gcc, sqlite3 dev headers and matplotlib
make experiments          # builds binaries, runs all three experiments
# or with fewer repetitions:
bash graphs/run_experiments.sh --reps 3
```

The harness writes:

| File | Contents |
| :--- | :--- |
| `verify_results.csv` | raw verification timings (image size × algorithm × run) |
| `verify_time.png` | verification time vs image size, algorithms A/B |
| `chain_results.csv` | raw chain-check timings (journal entries × algorithm × run) |
| `chain_time.png` | chain verification time vs journal entries, algorithms A/B |
| `acquisition_results.csv` | raw acquisition timings (source size × algorithm × run) |
| `acquisition_time.png` | acquisition time vs source size, algorithms A/B |
| `protection_experiment.csv` | protection matrix, produced only on a patched kernel |
| `protection_matrix.png` | protection matrix heat table (when the CSV exists) |
| `environment.txt` | machine, kernel, compiler, cache and timing notes |

Each experiment runs a warm-up pass that is discarded, then `--reps` (default
5) measured runs per point, alternating the algorithm order so neither one
always benefits from a warm cache. Charts plot the **median** of the runs.
Sources are deterministic pseudorandom bytes, read once before timing so the
page cache is warm; data lives on tmpfs (`/dev/shm`) when it has at least
600 MiB free, otherwise `/tmp`.

`gen_journal.c` is an experiment-only helper: it creates synthetic case
databases through the production database layer (`db_case_init`,
`db_append_event`), so the hash links measured by `chain_check` are exactly
the ones used by the real services.

## What is measured

| Experiment | Algorithms | Command under test |
| :--- | :--- | :--- |
| Verification | **A** one thread hashing SHA-256 then BLAKE2b-256 sequentially; **B** two 512 KiB-stack threads hashing both digests in parallel and joining on `sem_done` | `build/verify_worker --image FILE --progress-fd 1 --algo A\|B` |
| Chain check | **A** SHA-256 hash links; **B** BLAKE2b-256 hash links (same linked-record construction) | `build/chain_check --db DB --case ID --algo A\|B` |
| Acquisition | **A** single-thread read→write loop; **B** reader thread (1 MiB stack) + writer thread connected by a 4-slot, 1 MiB ring buffer with `sem_empty`/`sem_full` | `build/aletheia acquire CASE SRC --algo A\|B --no-verify` |

The chain experiment includes the SQLite open/read cost, because that is what
a real checkpoint pays. Journal sizes are 100 to 50,000 entries.

## Measured results (this machine)

Environment: AMD Ryzen 5 7430U, 3.6 GiB RAM, Ubuntu 24.04 on WSL2 kernel
6.18.58.1, gcc 13.3, Python 3.12, data on tmpfs. Full details in
`environment.txt`; raw runs in the CSVs.

### 1. Verification time vs image size

| Image (MiB) | A: sequential (s) | B: parallel (s) | A/B speed-up |
| ---: | ---: | ---: | ---: |
| 1 | 0.0110 | 0.0083 | 1.33× |
| 4 | 0.0253 | 0.0193 | 1.31× |
| 16 | 0.0954 | 0.0703 | 1.36× |
| 64 | 0.3454 | 0.2642 | 1.31× |
| 128 | 0.6716 | 0.4793 | 1.40× |

Parallel hashing is consistently ~1.3–1.4× faster; the two digests are
independent, so the second core is used for the whole image.

### 2. Chain verification time vs journal entries

| Entries | A: SHA-256 (ms) | B: BLAKE2b-256 (ms) | A/B speed-up |
| ---: | ---: | ---: | ---: |
| 101 | 6.04 | 5.23 | 1.16× |
| 1,001 | 6.81 | 6.85 | 1.00× |
| 5,001 | 12.98 | 11.71 | 1.11× |
| 20,001 | 39.51 | 28.96 | 1.36× |
| 50,001 | 87.32 | 65.60 | 1.33× |

At small sizes the fixed SQLite open/scan cost dominates. From ~5k entries
the per-link hash cost dominates and BLAKE2b-256 links are ~1.3× faster.

### 3. Acquisition time vs source size

| Source (MiB) | A: single thread (s) | B: reader/writer threads (s) | A/B speed-up |
| ---: | ---: | ---: | ---: |
| 1 | 0.0135 | 0.0130 | 1.03× |
| 4 | 0.0256 | 0.0261 | 0.98× |
| 16 | 0.0765 | 0.0734 | 1.04× |
| 64 | 0.2686 | 0.2532 | 1.06× |
| 128 | 0.5523 | 0.5007 | 1.10× |

Acquisition is dominated by the memory copy and page-cache reads, so the
threaded ring buffer gives only a small gain (up to ~10% at 128 MiB). This is
an honest result: the ring buffer's purpose in the project is the M4/M5
thread and semaphore demonstration, not a large throughput claim. The
experiment runs with `custodyd` listening so the custody FIFO does not add a
400 ms connect timeout to every acquisition.

## Extra feature: protection matrix

`protection_experiment.csv` was measured on the patched Linux 6.12 kernel,
booted in QEMU. To repeat it and redraw the chart:

```sh
make vm-test KERNEL=linux-6.12/arch/x86/boot/bzImage
```

The matrix has 8 cells (write, `dd`, `mkfs.ext4`, `BLKDISCARD` × protected /
unprotected). A cell is "blocked" only if the program failed and the raw data
did not change; the script never guesses a result.
See `extra-feature/README.md` for the kernel patch and live-image build.
