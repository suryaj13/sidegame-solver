# Benchmark history

Appended by `python3 tools/bench.py --record "label"`. Each block is one run: fixed spots, iterations and seed 1, best of N wall times as printed by `sgs`. Only compare blocks with the same CPU and thread count.

## 2026-12-29 - baseline before speed work

Intel(R) Xeon(R) Processor @ 2.10GHz, 2 threads of 2 cores, g++ (Ubuntu 13.3.0-6ubuntu2~24.04.2) 13.3.0, commit a270f45+local changes, best of 3

| workload | work | seconds | rate |
|---|---|---|---|
| equity plo4 3-way flop | 4000000 | 0.87 | 4597701 samples/s |
| equity plojack 3-way flop | 4000000 | 1.42 | 2816901 samples/s |
| bj-train 4 players | 2000000 | 2.15 | 930233 deals/s |
| solve plo4 3-way Th9h2c | 2000000 | 7.65 | 261438 deals/s |
| solve plojack 3-way Th9h2c | 2000000 | 7.30 | 273973 deals/s |
| solve plo4 6-way Th9h2c | 500000 | 4.60 | 108696 deals/s |

## 2026-12-29 - experiment dropped: one-cache-line tree nodes

Same machine and compiler as above, 2 threads, commit 9ffe992. The `Node` struct was reordered and aligned so
everything training reads sits in one 64-byte cache line (labels moved behind it). Three alternating runs of
the old and new binary, wall seconds as printed by `sgs solve --flop Th9h2c --seed 1 --threads 2`:

| workload | before | after |
|---|---|---|
| plo4 3-way, 2,000,000 deals | 7.15, 6.92, 6.95 | 6.86, 6.90, 6.64 |
| plo4 6-way, 500,000 deals | 4.16, 4.13, 4.11 | 4.28, 4.59, 3.89 |

No gain outside run-to-run noise, so the change was not kept. (The same baseline workload measured 7.65 s and
6.69 s in two `bench.py` runs an hour apart on this container: differences under about 15% between separate
runs are not evidence.)
