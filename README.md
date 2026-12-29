# Side game solver

A solver for the poker side games a home game actually plays: PLO4 bomb pots, and the PLO / blackjack
split-pot game. One C++ binary (`sgs`), no dependencies, plus a small web viewer for the results.

What it does today:

| Piece | What you get | Status |
|---|---|---|
| Equity calculator | Multiway equity for PLO4, PLO5, hold'em and pineapple, one or two boards, exact when it can enumerate | Done, tested |
| Hit/stand solver | Full strategy for the blackjack half, 2 to 6 players, every seat | Done, passes a best-response check |
| Bomb pot betting solver | Flop-to-river strategy for one flop, 2 to 6 players, PLO4 or the blackjack split game | Done for 3 and 4 players; 5 and 6 run but need long solves |
| Web viewer | Hit/stand charts and a click-through explorer for solved hands | Done |

## Quick start

```
make            # builds ./sgs  (needs g++ with C++17)
make test       # runs the built-in checks, about 18 seconds on 2 cores
```

```
./sgs equity --game plo4 --hands AsKsQdJd,random,random --board Th9h2c
./sgs bj-chart --players 4
./sgs query --solve out/plo4_3way.bin
./sgs query --solve out/plo4_3way.bin --path x/x/b50/c/c --hand AhKhQsJs --turn 5d
```

The repo ships with a trained hit/stand strategy (`data/bj_policy.bin`) and three solved hands on
T♥ 9♥ 2♣ (`out/*.bin`), so every command above works straight after `make`.

To open the viewer: `cd web && python3 -m http.server`, then visit http://localhost:8000.

## The blackjack split game, as implemented

These are the house rules the solver plays:

- Four hole cards. At the river, the two cards that make your best PLO hand are locked to PLO. Your other
  two cards are your blackjack hand.
- Betting rounds are normal pot-limit. After the river bet, players hit or stand one at a time.
- Hit cards are face down. A player who busts just says "stand". So the only public information is how
  many cards each player took.
- Best total of 21 or less wins the blackjack half. A two-card 21 is the same as any other 21. Ties split.
- If everyone busts, the blackjack half is split between everyone still in the hand.

Three things were assumed. Each is one line to change if your game differs:

1. **Hit/stand order.** The button goes first, then the other players in betting order. Use
   `--bj-first left` to start left of the button instead.
2. **One player at a time.** Each player takes all their cards before the next player acts.
3. **Tied PLO pairs.** If two different pairs from your hand make the same best PLO hand, you keep the
   better blackjack leftover.

## What the solver found

### Hit or stand

Trained on 30 million deals per table size. Deals are real: four cards each plus a board, so the starting
blackjack totals are the ones this game produces.

| Players at showdown | Acting first, stand on | Later seats when others stood pat, stand on | Soft hands acting first, hit through |
|---|---|---|---|
| 2 | 17 | 18 | soft 18 |
| 3 | 17 (17 is a mix) | 19 | soft 18 |
| 4 | 18 | 19 to 20 | soft 19 |
| 5 | 18 | 19 to 20 | soft 19 |
| 6 | 18 | 20 | soft 19 |

- **More players means higher totals win,** so you hit more. Heads up you stand on 17. Six-handed you hit
  17 everywhere and hit 18 or 19 once players ahead of you have stood pat.
- **A player who takes no card is the one to fear.** Every pat player ahead of you pushes your standing
  total up by about one.
- **Position barely matters.** Acting first of three wins 33.0% of the blackjack half; acting last wins 33.7%.
- **Standing pat on a weak hand as a bluff is not part of the solution.** A fresh hard 14 or lower takes a
  card at least 85% of the time in every seat and situation, and 100% of the time in most.

`./sgs bj-chart --players N` prints the full chart for every seat. A best responder trained against these
charts gained at most 0.08% of the half-pot at any table size, about the size of the measurement's own
sampling noise (0.06%). Against a naive "hit 14 or less" rule the same responder gains 4.5%, so the check does find
weaknesses when they exist.

### Bomb pot betting on T♥ 9♥ 2♣

All three solves use 20 antes behind, bets of half pot or pot, and one pot-sized raise per street.

| Solve | Deals | Result by seat, first to act → button (antes per hand) | Most a seat gains by deviating |
|---|---|---|---|
| PLO4, 3 players | 20M | −0.11, −0.04, +0.15 | 0.016 antes (0.5% of the starting pot) |
| PLO4, 4 players | 60M | −0.12, −0.06, +0.02, +0.16 | 0.012 antes (0.3% of the starting pot) |
| PLO + blackjack, 3 players | 20M | −0.09, +0.00, +0.09 | 0.010 antes (0.3% of the starting pot) |

- **First to act checks about 90% of hands** and check-raises its strong ones. Three-way, after two
  checks and a pot-sized bet from the button, the first player raises essentially every hand in its top
  11% and folds everything outside its top third.
- **The button bets about 36% of the time when checked to** in the 3-player PLO4 solve.
- **The button's edge shrinks in the blackjack game** (+0.15 antes per hand in PLO4, +0.09 in the split
  game). Half the pot no longer depends on betting position, and the button hits or stands first.

"Most a seat gains by deviating" is measured by freezing the other players on the solved strategy,
letting one seat re-learn its play from scratch for 40 million deals, and comparing results. It is a
measurement inside the solver's simplified game, not a promise against a human who plays outside it.

## What `make test` checks

Each check compares the fast code with something computed a second, slower way.

| Check | Against |
|---|---|
| Five-card evaluator | Textbook counts for all 2,598,960 hands |
| Omaha evaluator | Five-cards-at-a-time brute force on 300,000 flop, turn and river spots |
| Equity | Known hold'em and PLO numbers; a plain turn-and-river loop for PLO4 (exact match); relabelled suits and reversed seats must give identical answers; sampling must agree with exact |
| Blackjack payouts | Highest total wins, ties split, a two-card 21 ties a made 21, everybody bust is a table split |
| Hit/stand phase | Scripted decks: silent busts, one player at a time, cards in stub order |
| PLO / blackjack card split | Brute force on 200,000 random rivers: the locked pair makes the best PLO hand and the blackjack hand is the other two cards |
| Hit/stand charts | Measured stand and hit values at 3 players: no decided situation where the chart plays the worse action, and the same referee catches the rule of thumb |
| Betting tree | Chips conserved, folded players never act |
| Betting solver | Learns a heads-up pot; the best-response checker separates solved play from random play; a checked-down 3-way split-game pot pays what the equity calculator says |

Tied PLO pairs that leave different blackjack hands (assumption 3 above) came up in 999 of 200,000 random
river hands, 0.50%.

## Commands

### `sgs equity`

```
./sgs equity --game plo4 --hands AsKsQdJd,random,random --board Th9h2c
PLO4, 3 players, board Th9h2c  [Monte Carlo, 400000 samples]
  hand           equity   +/-
  AsKsQdJd       37.12%  0.15
  random         31.44%  0.14
  random         31.44%  0.14
```

- `--game` is `plo4`, `plo5`, `holdem`, `pineapple` or `plojack`.
- `--hands` is a comma-separated list. Use `random` for an unknown hand. Partial hands work (`AsKs` in PLO).
- `--board2` adds a second board and reports each board plus scoops.
- `plojack` reports the PLO half, the blackjack half and scoops, using the trained hit/stand strategy.
- With every hand known and a single board, the answer is exact enumeration, not sampling.

Pineapple here means three hole cards of which at most two play at showdown. That matches a game where you
keep all three to the end. If your game discards after the flop, these numbers are an upper bound for the
hand, and the betting solver does not cover pineapple yet.

### `sgs bj-train`, `sgs bj-chart`, `sgs bj-check`

```
./sgs bj-train --players 2-6 --iters 30000000     # about 3 minutes on 2 cores
./sgs bj-chart --players 3
./sgs bj-check --players 2-6                       # best-response check
```

### `sgs bj-ev`

```
./sgs bj-ev --players 3                  # what hitting gains over standing, every seat and situation
./sgs bj-ev --players 2-6 --quiet        # just the audit of the charts
```

Measures, by plain simulation with everyone else on the charts, the share of the blackjack half you win by
standing and by taking a card, for every fresh two-card hand in every seat and situation. Two uses:

- **How much a decision matters.** First to act of three, hitting hard 16 gains 1.3% of the half; hitting
  hard 18 costs 6.2%; hard 17 is a coin flip (−0.2%, inside the noise). From 4 million deals, seed 1.
- **A referee for the charts.** No regrets or learning are involved, so it checks the trained strategy from
  the outside. With 8 million deals per table size, the charts play the better action in every situation the
  measurement can decide (101, 251, 509, 883 and 1,381 situations for 2 to 6 players; 3, 9, 11, 27 and 75
  more are too close to call). The rule of thumb "hit 14 or less" fails 23 of 250 at three players.

The printed tables sum over one detail the strategy does use: whether an earlier player who drew took exactly
one card or more. `--tsv file` writes every situation with that detail, the two values and their standard
error.

### `sgs solve`

```
./sgs solve --flop Th9h2c --players 3 --iters 20000000 --out out/my_solve.bin
./sgs solve --game plojack --flop Ks7d2c --players 3 --stack 30 --out out/kings.bin
```

| Option | Default | Meaning |
|---|---|---|
| `--game` | `plo4` | `plo4` or `plojack` |
| `--flop` | required | three cards |
| `--players` | 3 | 2 to 6 |
| `--stack` | 20 | chips behind after the ante, in antes |
| `--bets` | `50,100` | bet sizes as % of pot, every street (`--flop-bets`, `--turn-bets`, `--river-bets` to split) |
| `--raises` | 1 | pot-sized raises allowed per street after the first bet |
| `--iters` | 20000000 | deals to train on |
| `--cache` | off | folder to keep hand buckets in (36 MB per flop and table size) |
| `--threads` | all cores | worker threads (every `sgs` command takes this) |

Speed on a 2-core machine: about 220,000 deals per second 3-handed, 160,000 4-handed, 100,000 6-handed.
Training, the best-response check and the equity calculator all run on every core by default. Going from
1 thread to 2 roughly doubled the speed here; more than 2 cores has not been measured. Threads share the
strategy tables without locks, so expect the gain per core to tail off on very high core counts.

To measure speed on your machine: `python3 tools/bench.py` runs six fixed workloads (fixed spot, iterations
and seed) and prints deals per second; `--record "label"` appends the run to `BENCHMARKS.md`. Any speed change
to the solver should come with a before and an after block from the same machine.

### `sgs query`

Walk a solved hand. Paths are actions joined with `/`: `x` check, `c` call, `f` fold, `b50` / `b100` bets,
`r100` raise, `allin`. Street changes are implied.

```
./sgs query --solve out/plo4_3way.bin --path x/x
./sgs query --solve out/plojack_3way.bin --path x/x/x/x/x/x --hand AhKhQsJs --turn 5d --river 3h
```

Add `--hand` (and `--turn`, `--river` as needed) to mark the row your hand falls in.

### `sgs check`

```
./sgs check --solve out/plo4_3way.bin --iters 40000000
```

## How it works

1. **Evaluator.** A lookup table over the five ranks plus a flush table gives any five-card hand in one
   read. Omaha hands use "exactly two from the hand, three from the board" on top of that. Verified against
   the textbook counts for all 2,598,960 five-card hands and against brute force on 300,000 Omaha spots.
2. **Hand buckets.** For one flop, every four-card hand is ranked on all 1,176 turn-and-river runouts
   (exact, about a second). Flop and turn hands are grouped by their chance of having the best hand at the
   river against the number of opponents at the table, then split into "made" and "draw". River hands are
   grouped by percentile. The blackjack game adds four classes of blackjack hand on the river.
3. **Betting tree.** Pot-limit, everyone antes, action starts on the flop.
4. **Training.** External-sampling Monte Carlo CFR, all seats learning at once, two threads sharing the
   tables.
5. **Blackjack half.** The hit/stand phase is solved on its own first. The betting solver then plays that
   strategy out at every showdown.

## Limits

- **Multiway solutions carry no guarantee.** With three or more players CFR is not proven to reach an
  equilibrium. The best-response check is how this project measures what it actually got.
- **One flop per solve.** There is no library of flops yet and no preflop (bomb pots have none).
- **Bucketed hands.** 24 groups on the flop and turn and 15 on the river. Blockers are invisible to the
  strategy, and two hands in the same group always play the same.
- **Blackjack and betting are solved separately.** Players at a real showdown are not random, since they
  bet their way there, but the hit/stand charts assume random hands. Flop and turn buckets in the split
  game also ignore the blackjack hand, because it is not fixed until the river.
- **Few bet sizes.** Two bet sizes and one raise per street by default.
- **No double-board or pineapple betting solver.** Both have equity support only.
- **Equal stacks.** Uneven stacks and side pots are not modelled.

## Layout

```
src/eval.*          hand evaluator
src/equity.*        equity calculator
src/bj.*            blackjack rules and hit/stand solver
src/abstraction.*   hand buckets for one flop
src/tree.*          pot-limit betting tree
src/solver.*        MCCFR, simulation, files, reports
src/solve_cmd.cpp   solve / query / check commands
src/selftest*.cpp   built-in checks
tools/build_web.py  turns solver output into viewer data
tools/bench.py      fixed speed benchmark; history in BENCHMARKS.md
web/                viewer
data/, out/         trained hit/stand strategy and example solves
```

To rebuild everything shipped here from scratch: `make solves` (about 15 minutes on 2 cores), then
`python3 tools/build_web.py`.
