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

## 2026-12-29 - kept: packed training nodes and prefetching (same answers, byte for byte)

Intel(R) Xeon(R) Processor @ 2.10GHz, 2 cores, g++ 13.3.0, `-O3 -march=native`. Before is commit 5c62093, after is
this change. `sgs solve --flop Th9h2c --seed 1 --cache <dir>`, old and new binary run alternately five times
each; wall seconds as printed by `sgs`, shown as minimum / median.

| workload | threads | before | after | change in minimum |
|---|---|---|---|---|
| plo4 3-way, 1,000,000 deals | 1 | 5.24 / 5.73 | 4.89 / 4.95 | -7% |
| plojack 3-way, 1,000,000 deals | 1 | 6.07 / 6.55 | 5.62 / 5.77 | -7% |
| plo4 4-way, 500,000 deals | 1 | 4.30 / 4.39 | 3.56 / 3.86 | -17% |
| plo4 6-way, 200,000 deals | 1 | 4.01 / 4.96 | 3.14 / 3.34 | -22% |
| plo4 3-way, 1,000,000 deals | 2 | 3.98 / 4.68 | 3.71 / 3.87 | -7% |
| plojack 3-way, 1,000,000 deals | 2 | 4.28 / 4.47 | 4.06 / 4.23 | -5% |
| plo4 4-way, 500,000 deals | 2 | 2.75 / 2.86 | 2.58 / 2.95 | -6% |
| plo4 6-way, 200,000 deals | 2 | 2.15 / 2.20 | 1.85 / 1.93 | -14% |

What changed: training reads a 64-byte copy of each tree node with street-change nodes skipped, walks the
other seats' nodes in a loop instead of recursing, and asks for the child nodes and their strategy rows
before it needs them. The arithmetic and the random draws are untouched: five solves (2, 3 and 6 players
PLO4, 3 and 5 players split game) and two `sgs check` runs gave identical 32-bit files and identical output
before and after, with and without `-march=native`. The gain is small three-handed, where the tables are
about 3 MB, and larger where they are not (160 MB six-handed).

The timings above also show 2 threads giving only about 1.3 to 1.7 times one thread on this container.

## 2026-12-29 - experiments dropped

Speed, same machine. Cachegrind's model predicted 2 branch mispredictions per node visit, so sampling and
regret matching were rewritten without data-dependent branches (rows read five wide and masked, action picked
by counting). `sgs solve --flop Th9h2c --players 3 --iters 2000000 --seed 1 --threads 1`, three alternating
runs: before 10.19, 10.55, 10.38 s; branch-free 12.31, 12.20, 12.34 s. Slower, so not kept.

Convergence, measured exactly on the small games of self-tests 19 to 21 (total a perfect opponent gains, in
antes, mean of seeds 1 to 6, one thread; three-player Kuhn is the sum over three seats):

| trainer | Kuhn 1.6M deals | Leduc-style 1.6M deals | 3-player Kuhn 1.6M deals |
|---|---|---|---|
| current: plain regrets, even average after a 10% warm-up | 0.00144 | 0.01178 | 0.00290 |
| average weighted by deal number, no warm-up | 0.00189 | 0.02633 | 0.00851 |
| regrets and average weighted by deal number (linear CFR) | 0.00161 | 0.01295 | 0.00399 |
| regrets floored at zero, average weighted by deal number | 0.00126 | 0.03392 | 0.00677 |

None beat the current trainer across the three games, so the trainer is unchanged.

## 2026-12-30 - kept: the best-response check plays each deal three ways instead of dealing three times

Intel(R) Xeon(R) Processor @ 2.60GHz, 2 cores, g++ 13.3.0, `-O3 -march=native`, 2 threads. Before is commit
d884455, after is this change. `sgs check --solve <library solve> --iters I --sim S --cache <dir>`, old and new
binary run alternately three times each with nothing else running; whole-command wall seconds, shown as the three
runs and the change in the minimum.

| workload | before | after | change in minimum |
|---|---|---|---|
| plo4 3-way Ks8d3c, 1M deals per seat, 1M simulated | 9.48, 8.71, 8.57 | 6.78, 6.44, 6.69 | -25% |
| plojack 6-way Ks8d3c, 1M deals per seat, 1M simulated | 27.67, 28.00, 25.92 | 22.10, 19.25, 17.85 | -31% |
| plo4 6-way Ks8d3c, 1,000 deals per seat, 4M simulated (simulation only) | 57.42, 57.98, 54.31 | 29.91, 30.61, 27.13 | -50% |
| plojack 3-way Ks8d3c, 4M deals per seat, 4M simulated | 37.26, 38.70, 38.45 | 32.90, 30.56, 30.53 | -21% |

What changed: for each seat the check used to run three separate simulations (everyone on the solved strategy; the
responder mixing; the responder on its most likely action), each dealing its own cards, plus one more for the
baseline. Now one pass per seat deals each hand once and plays it all three ways (`Engine::simulatePaired`), and
reports the standard error of each gain from the deal-by-deal differences. Dealing (hand groups, Omaha ranks, the
card split) is the expensive part of a simulated hand, so this roughly halves the simulation time. The training of
the responders is untouched, which is why the full checks gain less than the simulation-only row.

The numbers a check prints are not the same as before, because the deals differ: the same strategy checked the
old and the new way gives the same answer within sampling noise (self-test 19 holds `Engine::check` to the exact
gains on Kuhn poker either way).

## 2026-12-30 - experiment dropped: the same random number per decision point in all three playouts

Same machine. The hope was that sharing the cards would make the measured gain much less noisy than separate
simulations; to push that further each decision point was given one random number per deal, shared by the three
playouts, so they could only part ways where the responder really acts differently. `sgs check --solve
library/solves/plo4-3p-Ks8d3c.bin --iters 1000000 --sim 1000000`: the gains were measured to +/- 0.010, 0.011 and
0.011 antes (two standard errors, by seat) without it and +/- 0.010, 0.010 and 0.009 with it. A responder trained
on 1M deals plays differently from the solved strategy on so many hands that there is little shared luck to
cancel. No real gain, so not kept; the shared deal stays for its speed.
