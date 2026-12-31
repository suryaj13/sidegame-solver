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

## 2026-12-31 - kept: the best-response check starts its responder from the strategy it checks

A quality change, not a speed change: the check costs the same deals and finds more. `sgs check` used to let one
seat re-learn its play from nothing; on a big tree or with few deals that responder never caught up with the
strategy it was checking and the check reported "no gain", which says nothing. Now the responder's regrets start
at 100 antes times the checked strategy's row and its average starts with one visit of it (`Engine::responder`).
`sgs check --from-scratch` is the old behaviour.

Gain by seat in antes per hand, first to act to button, same binary, 2 threads (the run-to-run wobble of a
two-thread check applies), measured while library solves were running on the same 2 cores (irrelevant to these
numbers, which are not timings):

| strategy checked | deals per seat / simulated | from scratch | from the strategy (new default) |
|---|---|---|---|
| plojack 4 players Th9h2c, the 60M-deal library solve | 2M / 2M | -0.018 -0.021 -0.024 -0.028 | -0.003 +0.001 -0.004 +0.002 |
| the same | 20M / 4M | -0.003 -0.001 -0.003 -0.002 | -0.000 +0.004 +0.003 +0.002 |
| plo4 4 players Ks8d3c, a 1M-deal solve (seed 1, one thread) | 1M / 2M | +0.049 +0.044 +0.027 +0.037 | +0.071 +0.077 +0.081 +0.092 |
| plo4 3 players Ks8d3c, the library solve | 4M / 4M | +0.022 +0.013 -0.003 | +0.025 +0.020 +0.004 |
| the same | 20M / 4M | +0.030 +0.025 +0.014 | +0.030 +0.027 +0.016 |
| plojack 3 players Ks8d3c, the library solve | 20M / 4M | +0.005 +0.002 +0.003 | +0.005 +0.003 +0.005 |
| the plo4 3-player 9s8d6c solve played on Kd7s2h (`--on-flop`, wrong shape) | 1M / 2M | +0.361 +0.345 +0.270 | +0.366 +0.349 +0.282 |

Each gain is measured to about +/- 0.004 to 0.010 (two standard errors, as `sgs check` prints). So: never worse
in these seven comparisons, about the same where the old check already had enough deals for the tree (the
three-handed solves at 20M), and much more where it did not (short checks, four-handed trees). The plojack
six-handed Ks8d3c library solve, checked the new way at 20M / 4M, gave +0.002 +0.001 -0.000 +0.003 +0.002 +0.002
(its manifest records 0.003 from the old check).

The quick check inside `sgs advise` (1M deals per seat) gains the most. `advise --flop Kd7s2h --hand AsAdKsQd
--path x/x` now reports 0.044 (+/- 0.010) for the live 2M-deal solve and 0.023 (+/- 0.010) for the stored Ks8d3c
solve played on that flop; the old quick check said 0.019 and 0.009, and the long 8M-deal checks of 2026-12-30
said 0.058 and 0.031. `advise --flop Qs8d3c ...`: live solve 0.037 (+/- 0.012), was 0.014.

Start weights tried on the first, third and fourth rows (regret start in antes; the average always started with
one visit): 300 gave -0.001 +0.005 -0.001 +0.003, +0.063 +0.075 +0.073 +0.087 and +0.024 +0.018 +0.005; 1000 gave
-0.001 +0.005 +0.002 +0.002, +0.053 +0.058 +0.060 +0.068 and +0.021 +0.013 +0.008; 10000 gave +0.007 +0.008 +0.005 on
the fourth row (too sticky). Starting only the average from the strategy and the regrets from zero gave -0.010
-0.008 -0.009 -0.008 on the first row. 100 was best or level everywhere except the first row, where 300 and 1000
were ahead by less than the measurement error.

On the two-street toy game with exact answers (self-test 31): with 40 deals the responder that starts from the
strategy is 0.022 and 0.004 antes below it, the one from scratch 0.561 and 0.288 below; with 1M deals both find
0.008 / 0.003 of the exact best reply's 0.009 / 0.005.

## 2026-12-31 (10:09 run) - hit/stand re-solved at real showdowns

aarch64, 2 cores, g++ 13.3.0. Not a speed change to existing code; recorded so the new routines have a baseline.

`sgs bj-train --solve <the twelve three-handed split-game solves> --iters 1000000` (12 million deals in all, 2 threads,
nothing else running): 11.9 s of training, 29.7 s wall including loading the twelve solves and building their hand
groups. The library charts are trained on one thread so that they repeat.

The betting engine keeps one more blackjack playout slot per deal so that it can play showdowns on these charts
(`Engine::bjLine`). `python3 tools/bench.py --only "solve plojack"` (2,000,000 deals, 2 threads, best of 3), run
alternately on the commit before this branch (a618b39) and on the branch: 5.04 s and 4.93 s before, 5.04 s and 5.01 s
after. No measurable change; a 300,000-deal split-game solve (K♠8♦3♣, one thread, seed 1) from the two builds is the
same file byte for byte. (A first version that cleared all 128 slots every deal measured 5.11 s and 5.10 s against
5.03 s and 4.98 s; the engine now clears the extra half only when the charts are in use.)

### The chart check's responder starts from the charts

`sgs bj-check --solve` trains one responder per hit/stand position. Started from nothing, a responder plays a rule of
thumb wherever it has seen too few showdowns, and in positions that are rarely reached it finished far below the
charts it was checking. Same charts, same solves, 4,000,000 deals per solve, 2 threads; gain in % of the blackjack
half, with two standard errors:

| charts checked | position | showdowns compared (in the run from the charts) | from nothing | from the charts (now the default) |
|---|---|---|---|---|
| re-solved, 4 dealt in | 4th to act after a bet | 15,750 | −0.422 (+/- 0.303) | +0.484 (+/- 0.263) |
| re-solved, 5 dealt in | 5th to act after a bet | 7,812 | −1.271 (+/- 0.567) | −0.191 (+/- 0.496) |
| re-solved, 6 dealt in | 5th to act after a bet | 33,121 | −0.210 (+/- 0.233) | +0.140 (+/- 0.215) |
| re-solved, 6 dealt in | 6th to act after a bet | 1,145 | −2.469 (+/- 1.686) | −0.376 (+/- 1.829) |
| re-solved, 3 dealt in | largest of the six positions | 742,387 or more | +0.004 (+/- 0.013) | +0.012 (+/- 0.015) |

In the positions that are reached often the two responders agree within the error. Start weight (regrets begin at
this many shares of the half times the chart's probabilities), on self-test 32, where the exact answer is known to be
"about 2.6% against the random-hands chart, nothing against the re-solved one": after only 3,000 deals of training the
responder's worst position was 0.89% of the half below the charts with weight 1, 0.01% with 10, 0.02% with 30 and
0.02% with 100, and 5.7% to 6.2% below when started from nothing; with full training it found 2.58%, 2.68%, 2.60% and
2.17% against the random-hands chart. On the twelve three-handed library solves at 1,000,000 deals per solve, against
the random-hands chart: largest gain 0.087% from nothing, 0.082% with 10, 0.081% with 30 (each +/- 0.012). 10 is used.
