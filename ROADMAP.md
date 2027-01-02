# Roadmap

Priority order: correctness, speed, honesty about approximation, reference library, usability.
Tick a box only when the item is fully done; partial work goes in a sub-bullet.

## Correctness

- [x] Five-card and Omaha evaluators against textbook counts and brute force
- [x] House rules for the blackjack half tested one by one (payouts, silent busts, one player at a time, card split)
- [x] Equity: brute-force comparison, suit relabelling, seat order, sampling vs exact
- [x] Hit/stand charts refereed by measured action values (`sgs bj-ev`) and by an independent Python implementation
- [x] The same referee for decisions after taking a card (`sgs bj-ev --after-hit`, self-test 25, Python cross-check)
- [x] Betting solver showdown agrees with the equity calculator in a checked-down split-game pot
- [x] Betting solver against exact solutions on tiny games: Kuhn poker, a two-street Leduc-style game, three-player Kuhn (self-tests 19 to 21; exact best response by enumeration)
- [x] Suit symmetry of the hand buckets: a relabelled flop gives exactly the relabelled buckets (self-test 18)
- [x] Hit/stand order: one function for the rule, checked for every table size and set of live players; `--bj-first left` against `button` gives the same results by position (self-tests 12 and 23)
- [ ] House-rule questions (see README, "Three things were assumed"): hit/stand order after the button, tied PLO pairs, pineapple discard
  - 2026-12-31: pineapple is built for all three discard times (`--discard flop|lazy|pre`, default after the flop betting); which one the home game plays is still to confirm
  - dramaha assumptions to confirm (README, "Dramaha, as implemented"): one draw, after the flop betting; high draw only

## New games (added 2026-12-31; see RESEARCH.md for what is published on each)

- [x] Pineapple bomb pots: rules, discard rule, hand groups, betting solver, `sgs discard`, self-tests 33 to 36
  - not done: the discard solved with the betting; a disk cache for the hand groups; library solves; starting-hand tables
  - [x] the discard rule measured over random hands and fixed (2026-12-31): `sgs discard --study` showed the rule kept small pairs and big cards with bad kickers where a draw was better, because it measured against random two-card hands. It now measures against the hands people keep (two more passes). Pot given up on average went from 0.06 to 0.16% to 0.00 to 0.01% on three flops; table in the README
- [x] Dramaha bomb pots: rules, draw rule, hand groups, betting solver, `sgs draw`, self-tests 37 to 40
  - not done, in order of how much they matter: the number of cards each player drew as public information in the betting (the biggest gap: published strategy treats it as the main signal); the draw solved with the betting (standing pat as a bluff, breaking a made hand); deuce-to-seven dramaha; a disk cache; library solves
  - measured (2026-12-31, `sgs draw --study`, three players, the rule's top 8 plays and standing pat dealt out): on T♥9♥2♣ over 400 random hands the rule picks the best play 78% of the time and gives up 0.09% of the pot on average (+/- 0.04); on A♠7♦2♣ over 300 hands, 83% and 0.03% (+/- 0.04). 3.0% and 2.0% of hands give up more than 1%; the worst is 4.2%. The misses are spread out (a fourth card kept or thrown with a pair, standing pat with two pair for the Omaha half), with no single pattern to fix
  - tried and dropped: letting the rule stand pat with any pair or better. It fixed the stand-pat misses, made new ones of the same size (standing pat with two pair where drawing one is better), left the average at 0.07% and made the build three times slower
  - not measured: how much a drawing player could gain against the solved betting
- [x] Nit game and squid game on top of any game (`--nit`, `--squid`, `--won`), `sgs side`, self-tests 41 and 42
  - not done: the rest of the round modelled from solved play instead of "a random player wins the next pot" (players still holding a chip win more pots); the multiply-by-losers setting; a cap on squids; library solves
  - [x] progressive squid (2026-12-31): `--squid-scoring rising` (stacks worth 1, 3, 6, 10) and `doubling` (1, 3, 7, 15), priced exactly from the chance of each final stack; in the solver, `sgs side`, the sweep and the site's calculator
  - [x] a Side games tab on the site: the rules of each game, a calculator for what the next pot is worth to every seat (`web/sidegames.js`, checked against `sgs side` by `tools/check_sidegames_js.py`), and the headline numbers from the sweeps (`web/data/findings.json`, written by `tools/build_web.py --findings`)
  - not done: the same scoring in the Exploit Wizard branch (max-exploit PR 43 still has flat squids only)
- [x] No-limit hold'em with the nit game: `sgs preflop` (2 to 6 players, all 169 hands, no play after the flop), `--game holdem` from the flop with `--range`, `--ante`, `--table`, `--out-won`; self-tests 43 and 44; `tools/sweep.py` and `results/`
  - not done, in order: feed the preflop solver's ranges into the flop solves instead of "top X%"; feed flop values back so preflop calling is not worth full showdown value; more than three raise levels five- and six-handed; rake; antes and straddles in the sweeps
  - the goal is a full-hand nit-game answer good enough to sit in Exploit Wizard
- [ ] Two-board bomb pot betting (equity exists)
- not checked: the web viewer's new forms and the WebAssembly build of these commands were not run in a browser when they were written (no Emscripten on the build machine); the page's script parses and the native binary passes its tests

## Speed

- [x] Reproducible benchmark (`tools/bench.py`) and history (`BENCHMARKS.md`)
- [x] Best-response check: one deal played three ways per seat instead of three simulations (21 to 50% faster, see `BENCHMARKS.md`)
- [ ] Betting solver hot path: `traverse` is 57% of a 3-way solve and `deal` 15% (gprof, 2M deals, 1 thread). Packing the hot part of a tree node into one cache line was tried and gave nothing measurable (see `BENCHMARKS.md`); the regret tables (13.3 million numbers six-handed) are the next suspect
  - done: packed training nodes, no recursion at other seats' nodes, prefetching: 5 to 7% faster three-handed, 14 to 22% six-handed, identical output (see `BENCHMARKS.md`)
  - tried and dropped: branch-free sampling (slower); the next step needs a real profiler (`perf` is not in the build container), cachegrind's branch model was misleading
- [ ] More than 2 cores has not been measured (and 2 threads gave only 1.3 to 1.7 times one thread in the 2026-12-29 timings)

## Solution quality and honesty

- [x] `sgs advise` states the source, deal count and checked exploitability of every answer
- [x] Live answers in `sgs advise` are solved twice from different deals and report how far the two solves agree
- [x] Live answers in `sgs advise` get a best-response check on the spot (1M deals per seat by default)
- [x] Hit/stand advice that uses the nine cards the player can see (`sgs advise --bj --hand --board`, self-test 29, Python cross-check)
  - also for a hand that has already taken cards (`--took`)
  - measured: what the cards are worth over the chart (`sgs bj-ev --cards-study`): three-handed the play changes in 5.2% of decisions, 0.15% of the half per hand
  - not done: combining it with the showdown tables (`--table`, `--pot`); a chart that itself uses a count of bust cards, so the other players in the model use their cards too
- [x] Report hit/stand exploitability per table size in `sgs library` from `bj-check`: library entries `bj-check-2p` to `-6p` (`sgs bj-check --tsv`), printed by `sgs library` and under every `sgs advise --bj` table answer (self-test 30)
- [x] Best-response check that can find something on big trees: the responder starts from the strategy it checks (2026-12-31, self-test 31, `BENCHMARKS.md`)
  - not done: the library solves built before 2026-12-31 still carry the older check's figures (labelled as such); `python3 tools/build_library.py --recheck` re-measures them, about 3 to 5 minutes each on 2 cores
- [x] Hit/stand charts for players who bet their way to showdown: `sgs bj-train --solve` re-solves the hit/stand phase on the showdowns stored betting strategies reach, with its own referee and best-response check; library entries `bj-showdown-policy-3p` to `-6p`, value tables `bj-showdown-solved-*` (fresh hands) and `bj-showdown-solved-hit-*` (after a card), read by `sgs advise --bj --table N --pot ...` (2026-12-31, self-test 32)
  - done: measured (`sgs bj-ev --solve`, self-test 26) and stored as library tables. Six-handed over twelve flops the chart is the worse play in 18 of 2,318 decided situations: for the first to act on hard 15 to 17 in checked-down pots (by 0.8 to 1.8% of the blackjack half) and on hard 17 or 18 after betting (by 1.5 to 1.65%)
  - measured: playing the stored betting strategies with the re-solved charts at showdown (`sgs check --showdown-policy`) moves no seat's result by more than 0.001 antes a hand on the three flops tried (3, 4 and 6 players), so the stored betting solves were not rebuilt
  - not done: betting and hit/stand solved in one piece (alternate the two until neither moves); charts per flop texture instead of one per table size; the showdown answer combined with the cards you can see (below)
- [x] Printed hit/stand chart should split "took exactly one card" from "took more" where the play differs (3 players, last seat, hard 18): `sgs bj-chart` lists those cells under each seat's chart ("Mixed cells that are really a rule about the players who drew")

## Reference library

- [x] Versioned on-disk format with a manifest, staleness rules, deterministic build script, lookup with live fall-back
- [x] Hit/stand value tables, 2 to 6 players, for fresh hands and for hands that already took cards
- [ ] Solved bomb pots by flop texture and table size
  - done: three-handed, both games, six flops (Th9h2c plus rainbow dry, two-tone ace high, rainbow connected, paired, monotone)
  - done: five- and six-handed, both games, the same six flops, one pot-sized bet per street (20M and 40M deals each)
  - done: six-handed, both games, six more flops (A♠K♦6♣, K♥Q♥5♣, 7♠5♦2♣, Q♠J♦T♣, 6♥5♥4♣, 8♠8♦3♣), 2026-12-30
  - done: three-handed, both games, the same six more flops (2026-12-30), and `bj-showdown-3p` rebuilt over all twelve three-handed split-game solves
  - done: five-handed, both games, the same six more flops (2026-12-30), and `bj-showdown-5p` rebuilt over all twelve five-handed split-game solves. Everything planned in `tools/build_library.py` is built. Note for the next addition: `--only=-5p-` does not match `bj-showdown-5p`, so the showdown table needs its own `--only bj-showdown-5p` run
  - not done: more flops per texture (1,755 distinct flops exist; one three-handed PLO4 solve took 115 s on one core, before its check; a six-handed one took 327 s while the machine was also running checks), four-handed on the second six flops, five- and six-handed with two bet sizes, seven players and up (the solver stops at six)
  - done: four-handed, both games, the first six flops, 60M deals each (2026-12-31), with `bj-showdown-4p` over the six split-game solves. About 10 minutes a solve on one core plus 4 to 5 for its check; the pair of games on one flop adds about 1.5 MB
  - not done four-handed: the six flops of the second set
- [x] Smaller solve files: 8-bit probabilities and 16-bit log-scale row weights, about a third of the 32-bit size
  - also leaves out rows never seen in training (2026-12-29)
- [x] Library size: solve files are packed with a built-in range coder (2026-12-30). `library/` went from 45.0 MB to 12.7 MB with every strategy unchanged; a six-handed flop now adds about 0.9 MB for the two games instead of 4.8 MB. With the twelve six-handed solves added the same day it was 18.8 MB, with twelve three-handed ones 21.0 MB, and with twelve five-handed ones 23.1 MB (largest file 0.68 MB); with eleven four-handed ones 31 MB (largest file 1.1 MB), and `out/` holds 11 MB more. That is about as much as should live in git: the next batch of solves should go to release assets
  - 2026-12-31 (10:09 run): the re-solved showdown charts and their value tables added 2.1 MB (no new solves); `library/` is 33 MB
  - when it grows past what git should hold again: move solves to release assets fetched by `tools/build_library.py`
- [ ] PLO4 and pineapple equity and hand-strength tables, starting-hand rankings per game
  - done: starting-hand rankings (`sgs rank-hands`) for PLO4 and the split game, 3 and 6 players
  - not done: pineapple (waiting on the discard rule), per-flop hand-strength tables
- [x] Hit/stand tables by players left to act for non-random showdown ranges: `bj-showdown-3p`, `-5p`, `-6p`, read by `sgs advise --bj --table N --pot checked|bet`; `-4p` added 2026-12-31
  - these are values against opponents on the random-hands chart; since 2026-12-31 `advise` answers from the tables for the re-solved charts first and quotes these only when they say the opposite

## Usability

- [x] `sgs advise`: one command for betting spots and hit/stand, sensible defaults, clear errors
- [x] Hit/stand advice from the four cards and the board (works out the split), and after taking a card (`--drawn`)
- [x] After-a-card values in the library (`bj-ev-hit-2p` to `bj-ev-hit-6p`)
- [x] Nearest-texture answer when the exact flop is not in the library (with a clear label): the two nearest stored solves are played on the flop and checked against the live solve; one that is not measurably worse answers
  - not done: the texture distance is a shortlist, not a prediction (Q♠8♦3♣ is "near" K♠8♦3♣ and the stand-in is poor); more stored flops per shape would make stand-ins win more often
- [x] Web viewer lists the library: a Library tab fed by `web/data/library.json`, which `tools/build_web.py --library` writes from the manifest (CI checks the two agree)
