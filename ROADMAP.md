# Roadmap

Priority order: correctness, speed, honesty about approximation, reference library, usability.
Tick a box only when the item is fully done; partial work goes in a sub-bullet.

## Correctness

- [x] Five-card and Omaha evaluators against textbook counts and brute force
- [x] House rules for the blackjack half tested one by one (payouts, silent busts, one player at a time, card split)
- [x] Equity: brute-force comparison, suit relabelling, seat order, sampling vs exact
- [x] Hit/stand charts refereed by measured action values (`sgs bj-ev`) and by an independent Python implementation
- [x] Betting solver showdown agrees with the equity calculator in a checked-down split-game pot
- [ ] Betting solver against an exact solution on a tiny game (few cards, one street) to test the MCCFR itself
- [ ] Suit symmetry of the hand buckets: a relabelled flop must give the relabelled buckets
- [ ] Seat-order symmetry of the hit/stand trainer (`--bj-first left` against relabelled seats)
- [ ] House-rule questions (see README, "Three things were assumed"): hit/stand order after the button, tied PLO pairs, pineapple discard

## Speed

- [x] Reproducible benchmark (`tools/bench.py`) and history (`BENCHMARKS.md`)
- [ ] Betting solver hot path: `traverse` is 57% of a 3-way solve and `deal` 15% (gprof, 2M deals, 1 thread). Six-handed the tree is 784,029 nodes at 104 bytes; splitting labels out of the hot node is the first thing to try
- [ ] More than 2 cores has not been measured

## Solution quality and honesty

- [x] `sgs advise` states the source, deal count and checked exploitability of every answer
- [ ] Report hit/stand exploitability per table size in `sgs library` from `bj-check`
- [ ] Hit/stand charts for players who bet their way to showdown (today: random hands at showdown)
- [ ] Printed hit/stand chart should split "took exactly one card" from "took more" where the play differs (3 players, last seat, hard 18)

## Reference library

- [x] Versioned on-disk format with a manifest, staleness rules, deterministic build script, lookup with live fall-back
- [x] Hit/stand value tables, 2 to 6 players
- [ ] Solved bomb pots by flop texture and table size
  - three-handed, both games, five textures in progress (rainbow dry, two-tone ace high, rainbow connected, paired, monotone)
  - four-handed and up: a four-handed solve is 5 MB and 60M deals; needs a smaller file format first
- [ ] Smaller solve files (8-bit probabilities would be about a quarter of the size) before the library grows past ~20 flops
- [ ] PLO4 and pineapple equity and hand-strength tables, starting-hand rankings per game
- [ ] Hit/stand tables by players left to act for non-random showdown ranges

## Usability

- [x] `sgs advise`: one command for betting spots and hit/stand, sensible defaults, clear errors
- [ ] Nearest-texture answer when the exact flop is not in the library (with a clear label)
- [ ] Web viewer reads the library manifest
