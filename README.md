# Side game solver

A solver for the poker side games a home game actually plays: PLO4 bomb pots, the PLO / blackjack
split-pot game, pineapple and dramaha bomb pots, and the nit game or squid game running on top of any
of them. One C++ binary (`sgs`), no dependencies, plus a small web viewer for the results.

**[Open it in the browser](https://suryaj13.github.io/sidegame-solver/)**: the charts, the solved hands, and the
solver itself under "Ask the solver", compiled to WebAssembly and running on your own cores. No install, no account.

What it does today:

| Piece | What you get | Status |
|---|---|---|
| Equity calculator | Multiway equity for PLO4, PLO5, hold'em and pineapple, one or two boards, exact when it can enumerate | Done, tested |
| Hit/stand solver | Full strategy for the blackjack half, 2 to 6 players, every seat; and solved again for the showdowns the betting solves really reach, 3 to 6 players dealt in | Done, both pass a best-response check |
| Bomb pot betting solver | Flop-to-river strategy for one flop, 2 to 6 players, PLO4 or the blackjack split game | Done for 3 and 4 players with two bet sizes, and for 5 and 6 players with one (pot); 5 and 6 with two sizes run but need very long solves |
| Web viewer | Hit/stand charts, a click-through explorer for solved hands, and "Ask the solver": `sgs` itself in the browser, on every core | Done |
| Pineapple bomb pots (added 2026-12-31) | Betting solver for three-card bomb pots with the discard after the flop betting (crazy pineapple), never (lazy) or before the flop; `sgs discard` for which card to throw | First version: 2 to 6 players, the discard is a fixed rule, not solved with the betting. See "Pineapple, as implemented" |
| Dramaha bomb pots (added 2026-12-31) | Betting solver for five-card dramaha (half the pot to the best Omaha hand, half to the best five cards in hand, one draw after the flop betting); `sgs draw` for which cards to keep | First version: 2 to 6 players, the draw is a fixed rule, and the betting does not use how many cards the others drew. See "Dramaha, as implemented" |
| Nit game and squid game (added 2026-12-31) | `--nit X` or `--squid X` on `solve` and `advise`, for any of the games: every hand's result also counts what it does to each seat's side-game prospects; `sgs side` prints what a pot is worth | First version: the rest of the round is reckoned with a simple model. See "Nit game and squid game, as implemented" |
| No-limit hold'em with the nit game (added 2026-12-31) | `sgs preflop`: the whole preflop betting round for 2 to 6 players, with or without a nit or squid game. `--game holdem` on `solve` and `advise`: a hold'em pot from the flop on, with a range per seat, any starting pot, and a side game that can include players who already folded | First version. The preflop solver deals hands that see a flop straight to showdown (no play after the flop); the flop solver takes ranges as "top X% of hands". See "No-limit hold'em, as implemented" and `results/` |
| Reference library | Precomputed answers with a manifest; `sgs advise` looks there first and solves live otherwise | 119 entries: hit/stand values for 2 to 6 players (fresh hands, after taking a card, and at the showdowns solved strategies reach), hit/stand charts re-solved for those showdowns with their value tables, a best-response check of the hit/stand chart per table size, 84 solves (twelve flops three-, five- and six-handed, six flops four-handed), starting-hand rankings; see below |

## Quick start

```
make            # builds ./sgs  (needs g++ with C++17)
make test       # runs the built-in checks, about two minutes on 2 cores
```

```
./sgs advise --flop Ts9s2d --hand AsKsQdJd --path x/x          # what do I do here?
./sgs advise --bj --players 4 --seat 2 --pat 1 --total 16     # hit or stand?
./sgs advise --bj --players 3 --seat 1 --hand 2s3d7s9d --board 2h3h4h5c3c   # hit or stand with these exact cards?
./sgs equity --game plo4 --hands AsKsQdJd,random,random --board Th9h2c
./sgs advise --game pineapple --flop Kd7s2h --hand AhKh7s --path x/x    # pineapple bomb pot (solved live)
./sgs discard --flop Th9h2c --hand AhKh7s                               # pineapple: which card to throw
./sgs advise --game dramaha --flop Kd7s2h --hand KsKh7d4c3c --path x/x  # dramaha bomb pot (solved live)
./sgs draw --flop Th9h2c --hand AhAdKh7s2d                              # dramaha: which cards to keep
./sgs side --nit 3 --players 6                                          # nit game: what a pot is worth
./sgs advise --flop Kd7s2h --hand AsAdKsQd --path x/x --nit 3 --won 0,1,0   # PLO4 with a nit game on, seat 2 already safe
./sgs preflop --players 6 --nit 3 --show f/f/f                           # hold'em preflop with a nit game; the button's first-in range
./sgs solve --game holdem --flop Ks7d2c --players 2 --ante 2.75 --stack 97.5 --range 55,40 --nit 3 --table 6 --won 0,0 --iters 6000000   # a raised pot from the flop
./sgs bj-chart --players 4
./sgs query --solve out/plo4_3way.bin
./sgs query --solve out/plo4_3way.bin --path x/x/b50/c/c --hand AhKhQsJs --turn 5d
```

The repo ships with a trained hit/stand strategy (`data/bj_policy.bin`) and six solved hands on
T♥ 9♥ 2♣ (`out/*.bin`: PLO4 three- and four-handed, the split game, pineapple, dramaha, and PLO4 with a nit
game), so every command above works straight after `make`. [RESEARCH.md](RESEARCH.md) lists what is published
on these games and how other people solve them.

To open the viewer: `cd web && python3 -m http.server`, then visit http://localhost:8000. Its Library tab lists every
library entry with its deal count and accuracy; `python3 tools/build_web.py --library` refreshes that list after
the library changes (CI fails if it is out of step with the manifest).

### The solver in the browser

`make wasm` (needs Emscripten; `sudo apt-get install emscripten` on Ubuntu 24.04) compiles the same sources to
WebAssembly and writes `web/sgs/`, together with a copy of the library, the stored solves and the hit/stand
policy. The viewer's "Ask the solver" tab then runs `sgs` in the page: hit or stand from your cards or your total,
a betting spot, a starting hand, equity, or any command typed as in a terminal. Files a command writes (`--out`,
`--json`, `--tsv`) come back as downloads. The "Side games" tab needs no build: it has the rules of the nit
game and the three squid scorings, a calculator for what the next pot is worth to each seat (`web/sidegames.js`,
the same arithmetic as `src/side.h`; `python3 tools/check_sidegames_js.py` compares the two), and the headline
numbers from the sweeps. `.github/workflows/pages.yml` does this build and publishes `web/` to
GitHub Pages on every push to `main`.

- It is the same code as the binary, called once per question. Checked on 2026-12-30: `equity --game plo4 --hands
  AsKsQdJd,random,random --board Th9h2c --iters 2000000` and `advise --bj --players 3 --seat 1 --hand 2s3d7s9d
  --board 2h3h4h5c3c` printed the same numbers from both builds. Live solves share tables between threads, so
  their numbers move a little from run to run in either build.
- It uses every core. Browsers only allow threads on pages served with two headers that a static host cannot
  send, so `web/coi-sw.js` (a service worker) adds them and the page reloads once the first time it is opened.
- Library files are fetched when the solver first opens them: a hit/stand question downloads a few KB, and a
  betting question pulls only the stored solves it reads.
- Speed, measured on 2026-12-30 on 2 cores (aarch64, headless Chrome 159): `advise --flop Kd7s2h --hand AsAdKsQd
  --path x/x` (a live 2,000,000-deal solve and its check) took 23 s in the page against 19.8 s for the native
  binary on the same machine; a stored flop answered in 2.8 s including the downloads, hit or stand in 0.1 s.
- A browser tab gets at most 2 GB of memory, so the long five- and six-handed two-size solves still belong on
  the native binary. The Stop button ends a running command by discarding its worker.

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

## Pineapple, as implemented

Three hole cards each, a bomb pot (everyone antes, no betting before the flop), hold'em showdown with the two
cards you keep. `--discard` says when the third card goes:

| `--discard` | Game | What happens |
|---|---|---|
| `flop` (default) | Crazy pineapple | Bet the flop holding three cards, then everyone throws one face down, then turn and river |
| `lazy` | Lazy pineapple (Tahoe) | Nobody throws anything; at showdown at most two of your three cards play |
| `pre` | Pineapple | Everyone throws one card before the flop is dealt |

**The discard is not solved with the betting.** Everyone throws the card a fixed rule names, and the betting is
solved around that:

- `flop`: keep the pair with the best chance of beating the other players by the river, averaged over every
  turn and river. The other players are not random two-card hands: each was dealt three cards and kept the best
  two. So the rule is built in three passes. The first measures every pair against random hands; the next two
  measure it against the hands people hold after the previous pass's discards.
- `pre`: keep the pair that is the better hold'em starting hand against that many opponents who each kept the
  best two of three (a table of 169 kinds of hand, 12,000 deals each, two passes, fixed seeds).

`sgs discard` prints the rule's number for each of your three cards and deals all three choices out against
opponents who discard by the rule. The discard is face down, so there is nothing to gain by throwing a card to
mislead.

**How good the rule is** (`sgs discard --study`, 1,500 random hands per line, three players, each hand dealt out
twice with 20,000 deals: one set picks the best discard, the other measures it; run 2026-12-31; every hand is in
`results/rules/`):

| | Rule picks the best discard | Pot given up on average | Hands giving up more than 1% of the pot |
|---|---|---|---|
| T♥9♥2♣, measured against random hands (the rule before 2026-12-31) | 94.1% | 0.07% | 1.9% |
| T♥9♥2♣, measured against kept hands (now) | 96.2% | 0.00% | 0.1% |
| A♠7♦2♣, before | 88.6% | 0.16% | 5.3% |
| A♠7♦2♣, now | 95.4% | 0.01% | 0.5% |
| 8♠8♦3♥, before | 93.5% | 0.06% | 2.2% |
| 8♠8♦3♥, now | 97.1% | 0.01% | 0.0% |
| Before the flop, before | 90.7% | 0.09% | 4.3% |
| Before the flop, now | 94.8% | 0.03% | 1.3% |

What the old rule got wrong, and the study found: it kept a small pair or a big card with a bad kicker where a
draw was better. On T♥9♥2♣ with 4♥7♦7♥ it kept the sevens; keeping 4♥7♥ for the flush draw does 9.4% of the pot
better, because two opponents who each kept their best two cards beat a pair of sevens far more often than two
random hands do. On A♠7♦2♣ with 3♦4♣K♥ it kept K-4; keeping 3-4 for the wheel draw does 8.4% better. The worst
hand left on those three flops gives up 2.4%. "Dealt out" is showdown value with no betting, so this says the rule
is close to the best showdown discard, not that a discard solved together with the betting would agree with it.

Hand groups: 24 on the flop (by the three-card hand, after its discard), 24 on the turn, 15 on the river, cut
from the hands people actually hold after the rule. A thrown card cannot come on the turn or river, and the
groups know that.

## Dramaha, as implemented

Five hole cards each, a bomb pot. Half the pot goes to the best **Omaha** hand (exactly two of your cards with
exactly three from the board) and half to the best **draw** hand (the five cards you hold at the end, high hands
only). The order is: flop, a betting round, **one draw** (throw any number of cards and take that many new ones,
first to act draws first), turn, a betting round, river, a betting round, showdown. A tie in either half splits
that half.

Three things were assumed. Say so if your game differs:

1. **The draw comes after the flop betting**, and there is only one.
2. **High draw.** Deuce-to-seven dramaha is not implemented.
3. **Cards thrown away go back under the stock** if it runs out (it cannot run out with up to four players;
   five-handed the stock is 22 cards and six-handed 17).

**The draw is not solved with the betting**, and this is the part to be sceptical about:

- Everyone draws by a fixed rule: of the 32 ways to play a hand, take the one with the best chance of winning
  each half, reckoned against the hands the other players end up with after their own draws (three passes:
  nobody draws, everybody draws by the first rule, everybody draws by the second). Standing pat is only considered
  with a straight or better.
- **The betting does not use how many cards the others drew.** Against a real table this is the biggest thing
  missing: a player who stands pat has told you something, and the solver does not listen. It also never stands
  pat as a bluff and never breaks a made hand to improve its Omaha half.
- `sgs draw` prints the rule's numbers for a hand and deals the best options out against opponents who draw by
  the same rule. On the five test hands in the self-test the rule's choice is within 1.5% of the pot of the best
  option dealt out. On T♥ 9♥ 2♣ three-handed the rule draws 2.5 cards per player on average (self-test 39).

Hand groups: 24 on the flop (12 bands of the rule's number for the hand, each split by whether the draw half or
the Omaha half carries it), 32 on the turn (8 bands of Omaha strength, 4 of the finished draw hand), 60 on the
river (15 bands of the Omaha hand, 4 of the draw hand).

## Nit game and squid game, as implemented

Both sit on top of the poker and pay only when a round ends. Until then all they do is make winning a pot worth
more than the chips in it. Add one to `sgs solve` or `sgs advise` for any game:

| Option | Game | Rules as implemented |
|---|---|---|
| `--nit X` | Nit game, also called the stand-up game | Everyone starts with a nit chip. Scooping a pot clears yours. The round ends when one player still holds a chip; that player pays every other player X antes |
| `--squid X` | Squid game | Every pot scooped earns a squid, and a player can hold several. The round ends when one player has none; that player pays every other player X antes for each squid that player holds |
| `--squid X --squid-scoring rising` | Progressive squid | The same round, but each squid in a stack is worth one more than the last: stacks of 1, 2, 3, 4 are worth 1, 3, 6, 10 times X |
| `--squid X --squid-scoring doubling` | Doubling squid | Each squid is worth twice the last: stacks are worth 1, 3, 7, 15 times X |

`--won 0,1,0` says how many pots each seat has scooped this round, in betting order (first to act first, button
last); leave it out for a fresh round.

- **Only a scooped pot counts.** Winning when everyone folds counts. A tie does not, and in the split games
  (PLO + blackjack, dramaha) you must win both halves outright.
- **How it enters the solve.** At the end of every hand each seat gets its chips plus the change in what the
  round is worth to it. That is per seat: the seat that scoops gains, and every seat still without a win loses
  a little, because one fewer player stands between it and paying. `sgs side` prints the whole table.
- **What a round is worth** is reckoned with one assumption: every later pot goes to one of the players at
  random, all equally likely. Under it the numbers are exact for every scoring: the solver works out the chance of
  each final stack size and prices it (self-test 41 plays 400,000 rounds out per state, flat and rising scoring,
  and agrees to 0.06 antes at a payout of 2; doubling scoring has too long a tail to check that way and is checked
  against a case worked by hand). For the nit game it gives the published formula: in a fresh six-handed
  round at a payout of 3, winning the pot instead of another chip-holder winning it is worth 6 × 3 / 5 = 3.6.
- **What that assumption misses.** Players still holding a chip play more hands and win more pots than players
  who are safe, so the real value of a pot is somewhat different, most of all late in a round. Solving the round
  as a whole is on the roadmap.
- With rising or doubling scoring a player who already has a squid still gains a lot from the next one (fresh
  six-handed round at a payout of 3, rising: the first squid is worth 13.9 antes to its winner and a second one 9.9),
  so nobody is "safe and done" the way they are in the nit game.
- Not implemented: multiplying the settlement by the number of players with none, and a cap on squids.

## No-limit hold'em, as implemented

Two separate solvers, because the bomb pots never needed a preflop round.

**Before the flop: `sgs preflop`.** Blinds of a half and one, 100 big blinds each by default, seats in preflop
order (UTG, HJ, CO, BTN, SB, BB; fewer players drop seats from the front; heads-up is SB/BTN then BB). Every seat
can fold, call or limp, or raise: open to 2.5 (plus one per limper), re-raise to 3 times the bet, then 2.3 times,
and the last raise allowed is all-in (four raises up to four players, three for five and six). All 169 kinds of
starting hand are solved separately, with no grouping.

- **Nothing after the flop is solved.** When the preflop betting closes, the hand is dealt to showdown with no
  more betting. Every player who sees the flop therefore gets the full showdown value of the hand: calling and
  limping are worth more than at a real table, and position after the flop is worth nothing. Treat the ranges
  as a model's ranges. What carries over is the comparison between runs: the same game with and without the
  nit game, at different payouts, with different players already safe.
- `--nit X --won a,b,...` works as everywhere else (amounts in big blinds, `--won` in seat order).
- Each run prints a check: every seat in turn re-learns its play against the others, and the gain is reported.
- `--show f/f/f` prints the 13 by 13 grid at a point in the betting; `--csv file --tag name` appends the run's
  numbers to a file.

**From the flop: `--game holdem` on `sgs solve` and `sgs advise`.** The bomb-pot machinery with two hole cards:

- `--ante X` is what each player has in the pot when the flop comes and `--stack` what is left behind, in big
  blinds. A 2.5 open called by the big blind is `--ante 2.75 --stack 97.5` (the small blind's half is split).
- `--range 55,40` gives each seat the best X% of starting hands, in betting order (first to act first). Hands
  are ranked by their share of the pot against one random hand. This is a stand-in for real preflop ranges,
  which are not "the top X%": a caller's range has few of the very best hands in it, and this ignores that.
  Ranges are not stored in solve files; give `--range` again to `sgs query`.
- `--table 6 --won 0,0 --out-won 1,0,0,1` runs the side game for the whole table: the players in the hand
  first, then the ones who folded. Who scoops this pot changes what the round is worth to the two in the hand,
  and the solver counts exactly that.

`tools/sweep.py` runs both, and the four bomb-pot games, over 302 configurations; `results/` holds what came out
(one line per solve in the CSV files, the setup in the columns), and [PAPER.md](PAPER.md) is the write-up: what
the nit game and the squid game do to strategy, with the method and the limits.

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

### Pineapple, dramaha and the nit game on T♥ 9♥ 2♣

Added 2026-12-31. Three players, 20 antes behind, bets of half pot or pot and one pot-sized raise per street, 20
million deals each (2 cores, x86-64; the PLO4 row is the older solve above, for comparison). Results by seat and
the check are from `sgs check --iters 10000000 --sim 4000000`.

| Solve | Solve time | Result by seat, first to act → button (antes per hand) | Most a seat gains by deviating | First to act checks | Button bets when checked to |
|---|---|---|---|---|---|
| PLO4 | | −0.11, −0.04, +0.15 | 0.016 antes | 90% | 38% (36% half pot, 2% pot) |
| Pineapple, discard after the flop betting (solved again 2026-12-31 with the better discard rule) | 72 s | −0.12, −0.03, +0.15 | 0.021 antes (+/- 0.005) | 87% | 39% (30% half pot, 9% pot) |
| Dramaha | 131 s | −0.09, −0.03, +0.12 | 0.005 antes (+/- 0.004) | 80% | 48% (44% half pot, 4% pot) |
| PLO4 with a nit game at 3 antes, fresh round | 77 s | −0.23, −0.06, +0.28 | 0.016 antes (+/- 0.007) | 89% | 41% (6% half pot, 34% pot) |

- **Position is worth about the same in pineapple as in PLO4** on this flop, and a little less in dramaha, where
  half the pot is decided by five cards the betting cannot move.
- **The nit game nearly doubles what the button is worth** (+0.28 against +0.15; the nit row counts chips and the
  change in each seat's nit-game prospects together). With 3 antes riding on who scoops, the button's bets
  move from half pot to pot: it bets pot 34% of the time when checked to, against 2% without the nit game.
- The dramaha and pineapple rows are answers to the games as implemented above, with the draw and the discard
  fixed by rule. The small "gain by deviating" says the betting is well solved **inside** that simplified game;
  it says nothing about what a player who draws differently, or who reads the draw counts, could gain.

### Six-handed bomb pots

Twenty-four library solves: both games on twelve flops (the last six rows were added on 2026-12-30), 20 antes behind, one pot-sized bet and one raise per street,
40 million deals each. Results by seat are from 4 million simulated deals per solve (antes per hand):

| Flop | PLO4: first to act … button | PLO + blackjack: first to act … button |
|---|---|---|
| T♥9♥2♣ | −0.075, −0.049, −0.042, −0.009, +0.047, +0.129 | −0.053, −0.031, −0.005, +0.023, +0.059, +0.006 |
| K♠8♦3♣ | −0.099, −0.073, −0.038, +0.002, +0.072, +0.136 | −0.052, −0.032, −0.022, +0.004, +0.054, +0.048 |
| A♠7♦4♦ | −0.085, −0.075, −0.050, −0.003, +0.063, +0.149 | −0.054, −0.042, −0.016, +0.016, +0.056, +0.041 |
| 9♠8♦6♣ | −0.100, −0.068, −0.046, +0.004, +0.052, +0.158 | −0.058, −0.040, −0.015, +0.017, +0.068, +0.028 |
| Q♥7♥7♣ | −0.060, −0.044, −0.029, +0.003, +0.040, +0.090 | −0.049, −0.032, −0.017, +0.004, +0.042, +0.052 |
| J♥8♥4♥ | −0.076, −0.054, −0.029, +0.006, +0.050, +0.102 | −0.065, −0.045, −0.015, +0.012, +0.049, +0.064 |
| A♠K♦6♣ | −0.091, −0.068, −0.044, +0.006, +0.054, +0.143 | −0.066, −0.047, −0.027, +0.009, +0.069, +0.062 |
| K♥Q♥5♣ | −0.082, −0.050, −0.037, −0.007, +0.051, +0.125 | −0.055, −0.032, −0.009, +0.012, +0.054, +0.030 |
| 7♠5♦2♣ | −0.071, −0.060, −0.039, +0.011, +0.034, +0.125 | −0.046, −0.028, −0.009, +0.026, +0.066, −0.009 |
| Q♠J♦T♣ | −0.069, −0.046, −0.023, +0.008, +0.039, +0.091 | −0.056, −0.030, −0.014, +0.009, +0.045, +0.046 |
| 6♥5♥4♣ | −0.075, −0.053, −0.034, −0.010, +0.046, +0.127 | −0.052, −0.033, −0.005, +0.024, +0.063, +0.004 |
| 8♠8♦3♣ | −0.062, −0.046, −0.016, +0.005, +0.034, +0.084 | −0.045, −0.029, −0.023, +0.004, +0.033, +0.060 |

- **In PLO4 the button is worth 0.08 to 0.16 antes a hand** and the first three seats all lose.
- **In the split game the button gives most of that back.** It bets last but hits or stands first. On eight
  of the twelve flops the seat to the button's right earns more than the button does; on 7♠5♦2♣ the button loses.
- **First to act mostly checks.** On T♥9♥2♣ in PLO4 it checks 89% of hands. Checked to, the button bets 29% of
  the time in PLO4 and 43% in the split game.

The most any seat gained by deviating in the best-response check was 0.003 to 0.016 antes per hand across the
twenty-four solves.

### Four-handed bomb pots

Added 2026-12-31: both games on six flops, 20 antes behind, bets of half pot or pot and one pot-sized raise per
street (the same tree as the three-handed solves), 60 million deals each. Results by seat are from 4 million
simulated deals per solve (antes per hand); T♥9♥2♣ in PLO4 is the older solve in `out/`:

| Flop | PLO4: first to act … button | PLO + blackjack: first to act … button |
|---|---|---|
| T♥9♥2♣ | −0.117, −0.063, +0.016, +0.164 | −0.072, −0.032, +0.048, +0.057 |
| K♠8♦3♣ | −0.115, −0.058, +0.020, +0.152 | −0.090, −0.044, +0.035, +0.098 |
| A♠7♦4♦ | −0.117, −0.067, +0.021, +0.164 | −0.080, −0.025, +0.041, +0.064 |
| 9♠8♦6♣ | −0.116, −0.050, +0.019, +0.147 | −0.093, −0.029, +0.050, +0.072 |
| Q♥7♥7♣ | −0.085, −0.044, +0.019, +0.111 | −0.092, −0.035, +0.037, +0.089 |
| J♥8♥4♥ | −0.087, −0.041, +0.018, +0.110 | −0.091, −0.037, +0.034, +0.094 |

- **Four-handed the button still earns the most in the split game** on all six flops, unlike six-handed, but by
  less than in PLO4 (0.06 to 0.10 antes against 0.11 to 0.16), and the seat on its right earns roughly two to three times
  what it does in PLO4.
- The most any seat gained by deviating, measured with the 2026-12-31 check (20 million deals per seat): 0.012 to
  0.027 antes per hand in PLO4 on the five new flops, 0.001 to 0.006 in the split game. The check as it was before
  that day reported 0.000 for three of the six split-game solves, which is why it was changed (see `sgs check`).
- Hit/stand at the showdowns these strategies reach (`bj-showdown-4p`, read by `sgs advise --bj --table 4`):
  5.7% of deals are checked down four ways and 37.8% end heads-up after betting; 3.4% of players in a
  checked-down pot hold 20 or 21 against 16.1% after betting and 9.6% of all hands dealt. The chart plays the worse
  action in 5 of 942 decided situations: checked down, first to hit or stand, stand on hard 15, 16 and 17 (hitting
  costs 0.5%, 0.6% and 2.1% of the blackjack half); after betting with three left, hit hard 17 first to act
  (+1.85%) and hit hard 19 last to act behind two pat players (+4.2%). These are replies to players on the random-hands
  chart; with the charts re-solved for these showdowns (below) the first player in a checked-down pot hits 15 and 16.

## What `make test` checks

Each check compares the fast code with something computed a second, slower way.

| Check | Against |
|---|---|
| Five-card evaluator | Textbook counts for all 2,598,960 hands |
| Omaha evaluator | Five-cards-at-a-time brute force on 300,000 flop, turn and river spots |
| Equity | Known hold'em and PLO numbers; a plain turn-and-river loop for PLO4 (exact match); relabelled suits and reversed seats must give identical answers; sampling must agree with exact |
| Blackjack payouts | Highest total wins, ties split, a two-card 21 ties a made 21, everybody bust is a table split |
| Hit/stand phase | Scripted decks: silent busts, one player at a time, cards in stub order |
| PLO / blackjack card split | Brute force on 200,000 random rivers: the locked pair makes the best PLO hand and the blackjack hand is the other two cards; the split `sgs advise` prints agrees on all of them and on five hands worked out by hand |
| Hit/stand charts | Measured stand and hit values at 3 players: no decided situation where the chart plays the worse action, and the same referee catches the rule of thumb; the same for decisions after taking a card |
| Hit/stand for your exact cards | `sgs advise --bj --hand`: first to act, the first card busts as often as the count of bust cards among the 43 unseen says; averaged over 20,000 random hands and boards the card-aware values come back to the table values for the first seat and for the second seat behind a pat or a drawing player (43 situations); a deck with the small cards gone makes hitting 16 worse than one with the big cards gone; impossible inputs are refused |
| Reference library | Manifest reader on good and broken input; every staleness rule; all 22,100 flops reduce to the 1,755 distinct ones under suit renaming; every shipped entry is usable; every stored solve opens, passes its checksum and is the spot its manifest entry says; stored hit/stand values match a fresh measurement |
| Solve files | 32-bit files read back exactly, 8-bit files within one step of 1/255 with rows still summing to one, packed files exactly as the 8-bit file; a file cut short, a file with a byte appended and a packed file with any one byte changed are all refused; the range coder on its own returns what was written |
| Starting hands | 169 / 1,755 / 16,432 distinct two-, three- and four-card hands; aces rank first in hold'em at the known 85%; the table is identical on 1 and 2 threads |
| Hand groups | Groups for T♠ 9♠ 2♦ are exactly the groups for T♥ 9♥ 2♣ with suits renamed, on flop, turn and river |
| Betting tree | Chips conserved, folded players never act; default bet sizes by table size, and that `--bets` overrides them |
| Betting solver | Learns a heads-up pot; the best-response checker separates solved play from random play; a checked-down 3-way split-game pot pays what the equity calculator says |
| Hit/stand order | The order starts at the button and goes round in betting order, skipping folded players: all 238 combinations of table size, players still in and variant, against a plain walk round the table. In a checked-down three-way pot the button-first and button-last variants must give the same results by hit/stand position, with the first to act doing worst |
| Hit/stand chart check | `sgs bj-check --tsv`: a written check reads back the same; a wrong header, a missing or repeated seat, a gain that is not "best minus solved", a share above one, a short or over-long row are all refused; `advise` quotes a check only from a usable entry for the table size asked; every shipped check is complete, its manifest headline equals its file, and the chart's share by seat in it matches a fresh simulation of the shipped policy (20 shares, 1 million deals each) |
| Showdown tables | Written tables read back the same; unknown line names, impossible seats, short rows and other kinds of table are refused; every row of the shipped tables shows the policy's own hit rate for its key, and a checked-down table only has rows for full tables; the same for the tables on re-solved charts against their policy file, fresh hands and after a card; the after-a-card table reader refuses wrong headers, line names, card counts and extra columns |
| Hit/stand at real showdowns | `sgs bj-ev --solve`: with everyone checking, every deal is a checked-down three-way showdown and 156 situations match hands dealt by hand in the test; with a strategy that bets the river only on 20-21, bets happen as often as 20-21 is dealt and the bettor holds 20-21 at every such showdown. Asking for after-a-card decisions leaves the fresh-hand table exactly as it was, and 154 after-a-card situations match hands dealt by hand |
| Flop texture and stand-ins | Suit pattern, pairing and straight windows of known flops (the ace plays low in A-2-3); a different suit pattern or pairing is never a stand-in; the shortlist for K♦7♠2♥ starts with the K♠8♦3♣ solve, is sorted, respects its size limit and is empty for another stack depth |
| Best-response check | `Engine::check`, the routine behind `sgs check` and the live check in `sgs advise`, on Kuhn poker: against coin flips it reports the exact gains 3/8 and 13/24 within 0.02, against the textbook strategy less than 0.01, and with a limit it stops after the first seat |
| Best-response check, starting point | On the two-street game with exact answers: after 40 deals a responder that starts from the checked strategy still earns within 0.03 antes of it while one that starts from nothing is more than 0.2 below; after 1M deals it finds the exact best reply to within 0.02, never exceeds it, and is never below the strategy itself; against coin flips it finds the weakness; `Engine::check` uses it by default and the from-scratch flag gives the old behaviour |
| Hit/stand re-solved at real showdowns | On a hand-made betting strategy that bets the river only with 20 or 21: after a bet the re-solved chart hits hard 17, 18 and 19 first to act and last to act (standing can no longer win), where the random-hands chart stands; the referee finds 5 decided situations where the random-hands chart plays the worse action there (the worst costs over 3% of the half), while no decided situation costs the re-solved charts 1%; a re-trained player gains over 1% of the half against the random-hands chart and under 0.4% against the re-solved ones, and after only 3,000 deals stays within 0.4% of the charts when it starts from them and falls over 2% behind when it starts from nothing. One thread repeats exactly; with everyone checking only the nobody-bet chart is trained; bad input is refused without touching the tables; the policy file reads back, and a file cut short, with a byte added or a bit flipped is refused |
| Betting engine on re-solved charts | With everyone checking and the random-hands chart on both lines the results are exactly the plain engine's; with the tell strategy the bettor earns less and both callers more; chips are conserved |
| Stability measure | The "act differently" number on hand-built strategies: identical is 0, never-against-always is 1, groups weighted by how often they occur, unseen groups ignored |
| Betting trainer on small games | The same trainer, simulator and best-response checker run on Kuhn poker, a two-street Leduc-style game and three-player Kuhn, where every deal can be listed. Kuhn must reach the textbook value of −1/18; the exact amount a perfect opponent could gain must be small and shrink with more deals; the checker's gain must never exceed the exact best reply and must come close to it |

| Pineapple: rules, discard rule, hand groups | Three-card indexing is one-to-one; hold'em ranks against every five-card combination on 30,000 spots; on T♥ 9♥ 2♣ every live hand has a group on the flop and on every turn, the thrown card is the best by the rule's own numbers, and five hands throw the obvious card; river groups against a direct count over every three-card hand on three runouts; groups unchanged when the suits are renamed; the rule's discard within 1% of the pot of the best one dealt out on four hands |
| Pineapple: lazy and before-the-flop | Best two of three against brute force on 20,000 hands; a discarded hand never beats the same hand with all three cards; the starting-hand table orders AA, KK, QQ, AKs, AKo as it should |
| Pineapple: betting engine | With everyone checking to the river and the button betting pot with the top river group, each seat's result matches a separate deal-out with brute-force ranks (600,000 deals); a hand looked up by its two kept cards lands in the group of the three it came from or the next one |
| Pineapple: solver | Learns a heads-up lazy-pineapple pot (a re-trained seat gains little against it and a lot against coin flips); solve files remember the discard rule and older files still read as PLO4 |
| Dramaha: showdown and tables | The two halves are paid separately (a full house in hand against a flush on board splits; winning both scoops; equal hands split both); five-card Omaha ranks against brute force on 20,000 spots; a better hand never scores lower; draw-half tables equal a separate loop over every way to fill the hand; Omaha-half tables within 0.05 of a separate sample |
| Dramaha: draw rule | A full house, an ace-high flush and a straight stand pat; trips and a pair of aces are kept; two pair draws one; the choice is the best of the rule's own options; dealt out on five hands it is within 2% of the pot of the best of its top seven options |
| Dramaha: betting engine | With everyone checking to the river and the button betting pot with a top-class draw hand, each seat's result matches a separate deal-out with brute-force ranks (600,000 deals), and that class holds about 5% of hands |
| Dramaha: solver | Learns a heads-up pot: a re-trained seat gains little against it and a lot against coin flips |
| Hold'em before the flop | Heads-up: results sum to zero, a re-trained seat gains under 0.02 big blinds, the small blind plays most hands and the big blind earns more; three-handed with and without a nit game at 3: the check finds under 0.03 and the nit game loosens the button and the small blind |
| Hold'em from the flop | The top-X% ranges hold the right number of combinations, aces and no seven-deuce; a checked-down heads-up pot, one seat on the top 40%, at a six-handed nit table with one folded player already safe, matches a separate deal-out with brute-force ranks; five chips left at a payout of 3 makes the pot worth 3.6 to the winner and −0.9 to the loser |
| Nit game and squid game | What a round is worth, for three states of each game and two of the progressive squid game, against 400,000 rounds played out; doubling squids against a case worked by hand; values sum to zero; the published 3.6 for a fresh six-handed nit game at 3; on top of pineapple, each seat's result matches a separate deal-out that adds the change in the round's value, a folded-out pot pays exactly the chips plus that change, and solve files remember the side game |

Tied PLO pairs that leave different blackjack hands (assumption 3 above) came up in 999 of 200,000 random
river hands, 0.50%.

## Commands

### `sgs advise`

The "what do I do here" command. It looks the spot up in the reference library, computes it live if the
library has nothing usable, and always says which it did and how approximate the answer is.

```
./sgs advise --flop Ts9s2d --hand AsKsQdJd --path x/x
./sgs advise --game plojack --flop Tc9c2h --hand AcKcQsJs --path x/x/x/x/x/x --turn 5d --river 3c
./sgs advise --bj --players 4 --seat 2 --pat 1 --total 16
```

Betting spots take the same options as `sgs solve` (`--game`, `--players`, `--stack`, `--bets`) plus `--hand`,
`--path`, `--turn` and `--river`. `--board Th9h2c5d` works in place of `--flop Th9h2c --turn 5d`. Defaults match the home game: PLO4, 3 players, 20 antes behind, half-pot and
pot bets. With `--players 5` or `6` the default is one pot-sized bet per street, which keeps the tree small
enough to solve in seconds (1.0 million strategy numbers six-handed instead of 13.3 million); `--bets 50,100`
brings the second size back. Suits are interchangeable: T♠ 9♠ 2♦ is answered from the stored T♥ 9♥ 2♣ solve with your cards
renamed to match. The answer ends with a line for your hand and the source:

```
=> your hand: x 0%, b50 100%, b100 0%   (most often: b50)

source: library entry plo4-3p-Th9h2c: 20000000 deals, built 2026-12-28 at 04c5a2d
  checked: the most any seat gains by deviating is 0.016 antes per hand (inside the solver's simplified game)
  your flop Ts9s2d is the stored Th9h2c with the suits renamed; the strategy is identical
```

#### Flops that are not in the library

A flop that is not in the library is solved on the spot (`--live-iters`, default 2,000,000 deals), twice, side by
side, from different random deals. Since 2026-12-30 the answer is also checked on the spot, and the library gets a
second chance: a stored strategy is kept per hand group (how strong, made or drawing), so the solve of another
flop can be played on yours by regrouping the hands for your flop. `advise` runs the same quick best-response
check on the live solve and on the two stored solves whose flops are nearest in shape (same suit pattern and
pairing; then straight possibilities and ranks). A stored solve that is not measurably worse than the live solve
(by more than one combined standard error of the two measurements, and at least 0.005 antes) answers instead of
it; one that is, is thrown out.

```
./sgs advise --flop Kd7s2h --hand AsAdKsQd --path x/x

=> your hand: x 0%, b50 100%, b100 0%   (most often: b50)
   this flop solved live:         x 5%, b50 90%, b100 5%   (they roughly agree)

source: this flop (rainbow, unpaired, king high, unconnected) is not in the library.  Solved live in 48s (2000000 deals) and checked in 56s:
  live solve:   the most any seat gains by deviating is 0.019 antes per hand (+/- 0.011)
  fits:        the stored solve of Ks8d3c (rainbow, unpaired, king high, unconnected) played on this flop: 0.009 antes (+/- 0.010)
  does not fit: the stored solve of 9s8d6c (rainbow, unpaired, nine high, three to a straight) played on this flop: at least 0.356 antes (+/- 0.016)
  => answering from library entry plo4-3p-Ks8d3c (20000000 deals on Ks8d3c), with hands regrouped for your flop: it is not
     measurably worse than the live solve here and was trained on 10 times the deals.
```

(The times in this example were taken with two other solves running on the same 2 cores; see below for clean ones.)
The example predates the six three-handed flops added later on 2026-12-30: the shortlist for K♦7♠2♥ is now K♠8♦3♣, then
A♠K♦6♣, so the second stand-in tried is a different one.

Why that rule. A stand-in of the right shape is as good as a fresh 2M-deal solve or better, and one of the wrong
shape is a disaster, so it has to be measured each time. But the quick check (1M deals per seat) measures a gain
to about +/- 0.01 antes, which is the size of the gap between two decent strategies: it cannot rank them, it can
only catch the disaster. The ranking comes from long checks done once, here. Three-handed PLO4, the most any seat
gains by deviating (antes per hand) with 8M deals per seat and 4M simulated deals, each measured to +/- 0.005 or
0.006; the live solves are 2M deals, one thread, seed 1:

| Flop (not in the library) | Live solve, 2M deals | Nearest stored solve played on it | What the quick check in `advise` said |
|---|---|---|---|
| J♥T♥3♣ | 0.064 | 0.023 (T♥9♥2♣) | fits |
| K♦7♠2♥ | 0.058 | 0.031 (K♠8♦3♣) | fits |
| Q♠7♠3♠ | 0.052 | 0.045 (J♥8♥4♥) | fits |
| A♥8♥3♣ | 0.055 | 0.054 (A♠7♦4♦) | does not fit (0.030 against 0.009) |
| T♠8♦7♣ | 0.058 | 0.059 (9♠8♦6♣) | does not fit (0.040 against 0.021) |
| J♥4♥4♣ | 0.056 | 0.070 (Q♥7♥7♣) | does not fit |
| six-handed K♦7♠2♥ | 0.042 | 0.008 (K♠8♦3♣) | fits |
| | | 0.078 (A♠K♦6♣, second nearest) | does not fit (0.044 against 0.011) |
| six-handed 9♥8♥3♣ | 0.062 | 0.003 (T♥9♥2♣) | fits |
| | | 0.118 (6♥5♥4♣; `advise` tried A♠7♦4♦ second) | A♠7♦4♦ does not fit (0.113 against 0.008) |

So the five stand-ins the quick check accepted were better than the live solve by 0.007 to 0.059 in the long
check, and of the four it rejected that have a long check, two were level and two were worse: it errs on the side
of the flop's own solve. Six-handed the gap is widest, because 2M deals is very little for that tree: there the
right stand-in is about as good as a library solve. Eight flops is a small sample; `sgs check --on-flop` repeats
the measurement for any other pair. (The six-handed rows use the one-pot-bet tree; their live solves are 2M
deals, one thread, seed 1, like the rest.)

For scale, a full 20M-deal solve of K♦7♠2♥ itself gave 0.022 in an 8M-deal check (measured the old way, before
the check shared deals), and stored solves of the wrong shape scored 0.14 to 2.1 in quick checks: K♠8♦3♣ on
Q♠8♦3♣ 0.139 (one straight window apart), a monotone or paired solve on a rainbow flop above 1. Only solves of the
same suit pattern and pairing are ever tried.

(All numbers in this section up to here were measured with the check as it was on 2026-12-30. On 2026-12-31 the
quick check got a better responder, see `sgs check`: the K♦7♠2♥ example now prints 0.044 for the live solve and
0.023 for the K♠8♦3♣ stand-in, much nearer the long-check figures of 0.058 and 0.031 in the table than the 0.019
and 0.009 above, with the same verdicts; Q♠8♦3♣ prints 0.037 for the live solve and still rejects both stand-ins.)

The check costs time. On 2 cores with nothing else running, the K♦7♠2♥ example took 41 to 45 s in all against
19 s with `--no-check`, and six-handed (`--players 6`) 77 s; those were timed before the check was made 21 to 31%
faster (`BENCHMARKS.md`). `--check-iters` sets the deals per seat (default half of `--live-iters`), `--carry N`
how many stored solves to try (default 2, 0 for none). "At least" marks a stand-in whose check was stopped at the
first seat that gained too much. The check trains on two threads that share tables, so its numbers move a little
from run to run. A 500,000-deal check was tried and dropped: it found nothing at all against the live solve of
Q♠8♦3♣, so it could not have caught a bad stand-in there.

When a stored solve answers, the line under your hand shows what the live solve of your flop does with it, and
how far the two strategies disagree over all hand groups. When the live solve answers, that line and the
`stability` line compare the two live solves:

```
./sgs advise --flop Qs8d3c --hand AsAdKsQd --path x/x

source: this flop (rainbow, unpaired, queen high, loosely connected) is not in the library.  Solved live in 53s (2000000 deals) and checked in 40s:
  live solve:   the most any seat gains by deviating is 0.014 antes per hand (+/- 0.012)
  does not fit: the stored solve of Ks8d3c (rainbow, unpaired, king high, unconnected) played on this flop: at least 0.142 antes (+/- 0.015)
  does not fit: the stored solve of 9s8d6c (rainbow, unpaired, nine high, three to a straight) played on this flop: at least 0.426 antes (+/- 0.017)
  => answering from the live solve: no stored solve fits this flop.
```

"They disagree" on the stability line means the spot is close or under-sampled: do not read much into which
action came out on top. Each of the two live solves runs on half the cores.

Hit or stand (`--bj`): `--players` is how many reached showdown, `--seat` is your place in the hit/stand
order (1 is the button), `--pat` is how many of the players before you took no card, `--total` is your
two-card total, `--soft` if it includes an ace counted as 11.

```
Blackjack half, 4 players at showdown.  You act 2nd, 1 of the 1 before you stood pat.  You hold hard 16.
  HIT.  Hitting wins 12.5% of the half, standing 0.0%: +12.5% for hitting (+/- 0.1).
  The solved chart hits 100% of the time here.
  source: library entry bj-ev-4p (20000000 deals, built 2026-12-29 at a6a2d75)
```

When the right play turns on whether a player who drew took one card or more, it says so and lists both
cases (add `--one N`).

**If your game turns the Omaha cards face up before the hitting starts**, add `--shown` with the two cards each
other player turned up, in hit/stand order (needs `--hand` and `--board`):

```
./sgs advise --bj --players 2 --seat 1 --hand 9s7dKhKc --board Ks8d3c2h5s --shown TdJd
```

Those cards leave the deck, and each other player's blackjack hand is dealt only from pairs of unseen cards that
really leave the shown pair as that player's best Omaha pair. The second part can matter more than the count: a
player who shows a weak Omaha pair cannot be holding a card that pairs the board, or a pocket pair that beats it.
In the example, standing on 16 wins 36% of the half with nothing shown, 34% when the other player shows 3♠3♦ and
47% when they show T♦J♦. Measured on 1,600 real heads-up showdowns after a bet (first to act, hard 14 to 17,
2027-01-01): the shown cards change the better play in 17 to 19% of hands with 14 to 16 and 7% with 17, and using
them gains 0.21% of the blackjack half per decision (+/- 0.04). The hit/stand charts themselves do not use the shown
cards, and the other players are taken to play the chart without using them either.

After you have taken a card the question changes, because the players behind you now know you drew. Say how
many cards you have taken with `--drawn` and give your current total:

```
./sgs advise --bj --players 3 --seat 1 --drawn 1 --total 15
Blackjack half, 3 players at showdown.  You act 1st, 0 of the 0 before you stood pat.  You have taken 1 card and hold hard 15.
  HIT.  Taking another card wins 21.9% of the half, standing 14.8%: +7.1% for hitting (+/- 0.1).
  The solved chart hits 100% of the time here.
  source: library entry bj-ev-hit-3p (40000000 deals, built 2026-12-29 at 6baa69c)
```

A fresh hard 15 in the same seat gains 1.7% by hitting; after one card it gains 7.1%, because standing on 15
is worth less once everyone knows you drew. These values come from the library as well (40 million deals per
table size); without the library they are measured on the spot.

Those answers assume the others reached showdown with random hands. They did not: they bet or checked their way
there. Add how many players were dealt in (`--table`) and whether anyone bet during the hand (`--pot checked` or
`--pot bet`) for a second answer measured at the showdowns the solver's own betting strategies reach:

```
./sgs advise --bj --players 6 --seat 1 --total 16 --table 6 --pot checked
Blackjack half, 6 players at showdown.  You act 1st, 0 of the 0 before you stood pat.  You hold hard 16.
  HIT.  Hitting wins 10.5% of the half, standing 9.8%: +0.8% for hitting (+/- 0.1).
  ...
At showdowns the solver's own betting reaches (6 dealt in, nobody bet, 6 still in):
  HIT.  Hitting wins 11.1% of the half, standing 9.9%: +1.2% for hitting (+/- 0.1).
  Same play as the random-hands answer above.
  source: library entry bj-showdown-solved-6p (12 solved flops, 20000000 deals each, built 2026-12-31 at 0c7d122)
  Assumes everyone plays the hit/stand charts re-solved for these showdowns.  A player re-trained against them gained
  0.004% of the half per showdown on average, and at most 0.140% in one position (+/- 0.215).
  That position: bets went in, position 5: 0.05% of all players at showdowns (library entry bj-showdown-policy-6p).
  The solver checks the river with weak blackjack hands and bets strong ones more reliably than people do, so real
  tables sit somewhere between this answer and the one above.
  If the others stay on the random-hands chart at these showdowns instead, the better play is to STAND (-0.8% for hitting,
  +/- 0.1; library entry bj-showdown-6p).
```

Since 2026-12-31 the second answer comes from the tables `bj-showdown-solved-3p` to `-6p`, in which every player is on the
hit/stand charts re-solved for those showdowns (see "Hit or stand, re-solved for real showdowns" below). Until then it
came from `bj-showdown-3p` to `-6p`, which keep the other players on the random-hands chart; that answer is still
quoted, on the last line, whenever it says the opposite. In this example it does: STAND was the best reply to five players
who hit their weak hands as the random-hands chart does, and it stops being right once they adjust too. The older
tables still answer on their own if the newer ones are missing or stale.

It also works after you have taken a card (`--drawn`, with your current `--total`), from `bj-showdown-solved-hit-3p`
to `-6p`:

```
./sgs advise --bj --players 3 --seat 1 --total 15 --drawn 1 --table 6 --pot bet
  ...
At showdowns the solver's own betting reaches (6 dealt in, bets went in, 3 still in):
  HIT.  Taking another card wins 19.9% of the half, standing 12.0%: +7.9% for hitting (+/- 0.1).
  Same play as the random-hands answer above.
  source: library entry bj-showdown-solved-hit-6p (12 solved flops, 40000000 deals each, built 2026-12-31 at 1be0a66)
```

Give your four cards and the board instead of `--total` and it works out the split first, which is the easy
part to get wrong at the table: the two cards that make your best PLO hand are locked, whatever they would
have been worth in blackjack.

```
./sgs advise --bj --players 3 --seat 1 --hand AsKd7s5d --board Th9h2h5c3d
Your cards AsKd7s5d on Th9h2h5c3d:
  PLO hand: As5d (pair).  Blackjack hand: Kd7s = hard 17.
Blackjack half, 3 players at showdown.  You act 1st, 0 of the 0 before you stood pat.  You hold hard 17.
  TOO CLOSE TO CALL.  Hitting wins 20.2% of the half, standing 20.2%: +0.1% for hitting (+/- 0.1).
```

Here the ace is the kicker to the pair of fives, so it goes to PLO and the blackjack hand is K-7, not A-K.
If two different pairs make the same PLO hand, it says so and keeps the better blackjack hand (assumption 3
above).

With your cards given, a second answer follows that uses them. The tables only know "hard 16". You know nine
cards: your four and the board. Those nine cannot be in anyone else's hand and cannot come when you hit, and
that moves the answer by more than most chart decisions are worth:

```
./sgs advise --bj --players 3 --seat 1 --hand 2s3d7s9d --board 2h3h4h5c3c
Your cards 2s3d7s9d on 2h3h4h5c3c:
  PLO hand: 2s3d (full house).  Blackjack hand: 7s9d = hard 16.
Blackjack half, 3 players at showdown.  You act 1st, 0 of the 0 before you stood pat.  You hold hard 16.
  HIT.  Hitting wins 21.8% of the half, standing 20.4%: +1.3% for hitting (+/- 0.1).
  The solved chart hits 100% of the time here.
  source: library entry bj-ev-3p (20000000 deals, built 2026-12-29 at a6a2d75)
  Assumes everyone else plays the solved chart and reached showdown with random hands.

With the nine cards you can see taken out of the deck:
  STAND.  Hitting wins 15.6% of the half, standing 19.1%: -3.5% for hitting (+/- 0.2).
  30 of the 43 cards you cannot see bust you (69.8%); going by your two blackjack cards alone it would be 30 of 50 (60.0%).
  This is the opposite of the answer above.  Follow this one: it is the same measurement, but it knows which cards are gone.
  source: measured live just now in 0.1s: 400000 deals that matched what you saw, of 400000 dealt
  Assumes everyone else plays the solved chart and holds random hands from the cards you cannot see.

=> STAND  (the answer for your cards)
```

Every small card you can see is one that can no longer save a 16. (For the K-7 example above, which the table
could not call, the card-aware answer is STAND: -2.4% for hitting, +/- 0.2.) For this answer the other players are dealt
from the 43 cards you cannot see and split on the real board, the players before you play the chart, and only
deals where they did what you saw (`--pat`, `--one`) count; on each you stand, and you take a card and then
follow the chart. 400,000 matching deals by default (`--cards-deals`), at most ten times that dealt; `--no-cards`
leaves it out. It keeps the table answer's other assumptions: the others play the chart and hold random hands.
Once you have taken a card you know that one too. Add `--took` with the cards you were dealt, in order, and the
question becomes "stand now, or one more":

```
./sgs advise --bj --players 3 --seat 1 --hand Ts9s5c3d --board TdTc9h2s2h --took 4h4d
Your cards Ts9s5c3d on TdTc9h2s2h:
  PLO hand: Ts9s (full house).  Blackjack hand: 5c3d = hard 8.
  You took 4h4d: now hard 16.
Blackjack half, 3 players at showdown.  You act 1st, 0 of the 0 before you stood pat.  You have taken 2 cards and hold hard 16.
  HIT.  Taking another card wins 19.9% of the half, standing 10.8%: +9.1% for hitting (+/- 0.1).
  The solved chart hits 100% of the time here.
  source: library entry bj-ev-hit-3p (40000000 deals, built 2026-12-29 at 6baa69c)
  Assumes everyone else plays the solved chart and reached showdown with random hands.

With the eleven cards you can see taken out of the deck:
  HIT.  Taking another card wins 17.4% of the half, standing 10.2%: +7.2% for hitting (+/- 0.1).
  27 of the 41 cards you cannot see bust you (65.9%); going by your four blackjack cards alone it would be 32 of 48 (66.7%).
  Same play as the answer above.
  source: measured live just now in 0.2s: 400000 deals that matched what you saw, of 400000 dealt
  Assumes everyone else plays the solved chart and holds random hands from the cards you cannot see.

=> HIT  (the answer for your cards)
```

A bust hand is told to say "stand", as the house rule has it.

The last line (`=>`) is the play. With `--table` and `--pot` as well there are two corrections to the table
answer, one for your cards and one for the hands that reach that kind of showdown. They have not been measured
together, so when they point opposite ways the last line says NO CLEAR PLAY, shows both, and adds what the two
corrections come to when both are applied to the table answer, as a rough guide.

`python3 tools/verify_library.py --only-cards` repeats five such spots (2 to 6 players, first and later seats) in
its independent Python implementation: largest difference 1.58 standard errors with 60,000 deals each (seed 2026).

### `sgs equity`

```
./sgs equity --game plo4 --hands AsKsQdJd,random,random --board Th9h2c
PLO4, 3 players, board Th9h2c  [Monte Carlo, 400000 samples]
  hand           equity   +/-
  AsKsQdJd       37.12%  0.15
  random         31.44%  0.14
  random         31.44%  0.14
```

- `--game` is `plo4`, `plo5`, `holdem`, `pineapple`, `plojack` or `dramaha`.
- `--hands` is a comma-separated list. Use `random` for an unknown hand. Partial hands work (`AsKs` in PLO).
- `--board2` adds a second board and reports each board plus scoops.
- `plojack` reports the PLO half, the blackjack half and scoops, using the trained hit/stand strategy.
- With every hand known and a single board, the answer is exact enumeration, not sampling.

Pineapple here means three hole cards of which at most two play at showdown. That matches a game where you
keep all three to the end (lazy pineapple). If your game discards after the flop, these numbers are an upper
bound for the hand; `sgs discard` deals the hand out with the discard.

Dramaha here reports the Omaha half, the draw half and scoops for the five cards as given: nobody draws. Use it
for hands after the draw, and `sgs draw` for the decision before it.

### `sgs draw`, `sgs discard`, `sgs side`

```
./sgs draw --flop Th9h2c --hand AhAdKh7s2d
  keep        throw        draw | the rule's numbers         | dealt out against the rule
                                |    Omaha     draw      pot |    Omaha     draw      pot  +/-
  KhAdAh      2d7s            2 |    48.8%    66.3%    57.6% |    48.4%    68.5%    58.4%  0.3   <= the rule   <= best dealt out
  7sKhAdAh    2d              1 |    51.1%    63.6%    57.4% |    47.1%    65.5%    56.3%  0.3
  ...
```

- `sgs draw --flop F --hand H [--players 3] [--iters 40000] [--top 6]`: dramaha. Every way to play the draw
  with the rule's numbers, and the top few (always including standing pat and the rule's choice) dealt out
  against opponents who draw by the rule. It tells you when another play beats the rule's.
- `sgs discard --flop F --hand H [--players 3] [--iters 200000]`: pineapple, the same for the three discards.
  `--discard pre --hand H` answers for a discard before the flop.
- `sgs discard --flop F --study 2000` and `sgs draw --flop F --study 300` (`--iters`, `--top`, `--worst 8`,
  `--csv file`): how good the rule is over that many random hands. Each hand is dealt out twice; the first deals
  pick the best choice and the second measure how much better it is than the rule's, so luck in the picking does
  not count against the rule. Prints how often the rule picks the best choice, the pot it gives up on average, and
  the hands where it did worst.
- `sgs side --nit X | --squid X [--squid-scoring flat|rising|doubling] --players N [--won a,b,...]`: what each seat's round is worth and what every
  seat gains or loses when a given seat scoops the pot. These are the numbers the solver adds at the end of a hand.

"Dealt out" means everyone goes to showdown: no betting, no folding. The example is three players, 40,000 deals
per option, run on 2026-12-31.

### `sgs bj-train`, `sgs bj-chart`, `sgs bj-check`

```
./sgs bj-train --players 2-6 --iters 30000000     # about 3 minutes on 2 cores
./sgs bj-chart --players 3
./sgs bj-check --players 2-6                       # best-response check
```

`bj-check --tsv file` also writes the result as a table: per seat, the share of the blackjack half the chart wins
and the share a player re-trained against the chart wins in its place. The library keeps one per table size
(`bj-check-2p` to `bj-check-6p`, 8 million deals per training run and per simulation, built 2026-12-31): the most a
seat gained was 0.040%, 0.034%, 0.040%, 0.021% and 0.013% of the half for 2 to 6 players, against the check's own
noise of about 0.035%. `sgs library` prints that figure per table size and `sgs advise --bj` adds it under every
table answer:

```
./sgs advise --bj --players 4 --seat 2 --pat 1 --total 16
  ...
  The chart itself: a player re-trained against it gained no more than 0.04% of the half in any seat (the check's own noise
  is about +/- 0.04%; library entry bj-check-4p, 8000000 deals).
```

That is a lower bound on what a perfect opponent could gain, and the re-trained player sees only what the chart
sees: its own total and how many cards each earlier player took. What the cards in view are worth on top is the
`--cards-study` measurement below.

Under each seat's chart, `bj-chart` lists the mixed cells that are really a rule about the players who drew.
Example, last to act of three with hard 18 after one player stood pat and one drew: stand if the drawer took
two or more cards, hit if they took exactly one.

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

`--after-hit` runs the same referee on decisions made after taking one or more cards. With 8 million deals per
table size (seed 1, 2 threads) the charts play the better action in every decided situation there too: 196,
464, 875, 1,426 and 2,099 situations for 2 to 6 players, with 8, 23, 36, 63 and 106 too close to call. The rule
of thumb fails 54 of 386 at three players (2 million deals). `tools/verify_library.py` repeats the measurement
in its independent Python implementation: 88 situations compared at 2 and 3 players, largest difference 3.38
standard errors. Because 3.38 is on the high side for 88 comparisons, the three-player comparison was repeated
with two more seeds and 700,000 Python deals each against 32 million solver deals: 142 and 141 situations, the
differences average −0.13 and +0.01 standard errors with a spread of 0.97 and 1.05 (1.0 is what pure chance
gives), largest 2.71 and 3.90. No sign of a systematic difference; the cells that stood out the first time
did not repeat.

`--cards-study N` measures what the chart leaves on the table by knowing only your total. It plays N random
deals on the chart and, for every player with a decision, measures standing and hitting for that player's exact
cards (the measurement behind `sgs advise --bj --hand`), twice, from different deals. The first measurement
picks the play: the better action when the gap is at least 3 standard errors, the chart's own play otherwise.
The second, which the choice never saw, says what that play gains, so picking winners out of noise cannot
flatter the number.

```
./sgs bj-ev --players 3 --cards-study 2000 --per-hand 50000
```

Three players, 2,000 deals, 50,000 matching deals per hand and measurement, seed 1 (5,877 decisions):

- **The cards change the play in 5.2% of decisions,** and following them gains 0.15% of the blackjack half per
  hand (+/- 0.02) over the chart. For scale, the best responder that sees only what the chart sees gains at
  most 0.08% (`sgs bj-check`), which is inside that check's noise. So the cards you can see are the largest
  known leak in the chart, and it is still a small one on average.
- **It is concentrated in the stiff hands.** The play changes for 7.7% of hard 14s, 17.0% of hard 15s, 22.1% of
  hard 16s, 32.9% of hard 17s and 9.3% of hard 18s, worth 0.20%, 0.42%, 0.58%, 1.09% and 0.39% of the half each
  time you hold one. Hard 12 and below, hard 20, and soft hands up to 18: never, in this sample.
- **Counting bust cards gets most of it.** First to act of three, by how many of the 43 cards you cannot see
  would bust you (rows with at least 20 hands; a small sample, so read it as a direction, not a chart):

| Hard total | Bust cards among the 43 unseen | Hands | Hitting gains (% of the half) | Hitting was better in |
|---|---|---|---|---|
| 15 | 22 | 22 | +3.29 (+/- 0.35) | 100% |
| 15 | 23 | 37 | +1.54 (+/- 0.34) | 97% |
| 15 | 24 | 20 | −0.33 (+/- 0.41) | 50% |
| 16 | 25 | 23 | +2.89 (+/- 0.36) | 100% |
| 16 | 26 | 23 | +1.18 (+/- 0.41) | 83% |
| 16 | 27 | 35 | −0.53 (+/- 0.49) | 29% |
| 17 | 28 | 23 | +2.71 (+/- 0.30) | 100% |
| 17 | 29 | 28 | +1.28 (+/- 0.33) | 96% |

  Outside a hard 16 there are 30 cards that bust it (sixes and up). Each one you can see in your PLO pair or on
  the board is one fewer among the 43. With five or four of them in view (25 or 26 left) hitting gained 2.9% and
  1.2%; with three (27 left) it lost 0.5% (+/- 0.5). In these rows one more bust card costs hitting 1.4 to 1.9% of
  the half.

Six players (400 deals, 30,000 matching deals per hand and measurement, seed 1; 2,331 decisions, 20 more in
situations too rare to measure): the play changes in 3.8% of decisions and gains 0.08% of the half per hand
(+/- 0.03); for hard 15 to 19 it changes in 10.6%, 11.2%, 14.3%, 15.7% and 11.8% of hands.

`--solve file.bin` asks a different question: the charts were trained on random hands, but the players at a real
showdown bet their way there. It plays deals with every seat on a solved split-game strategy and runs the same
referee at the showdowns that strategy reaches, separately for pots nobody bet into and pots with bets, and for
each number of players left.

```
./sgs bj-ev --solve library/solves/plojack-6p-Th9h2c.bin --iters 12000000
```

On that six-handed solve (12 million deals, seed 1) 15.5% of the players at a showdown after betting hold 20 or 21
and 1.3% of the players in a checked-down pot do, against 8.3% of all hands dealt. The chart still plays the
better action in almost every decided situation, but not all, and the exceptions point the way you would expect:

- **Checked down, six at showdown, first to hit or stand:** the chart hits hard 15 and 16 and mostly hits 17;
  standing is better by 2.1%, 1.7% and 3.0% of the blackjack half (standard errors 0.4%). Nobody showed strength,
  so a middling total wins more often than it does against random hands.
- **After betting, three or four at showdown, first to hit or stand:** the chart stands on hard 18 four-way and
  mostly stands on 17 three-way; hitting is better by 1.9% and 2.5% (standard errors 0.4% and 0.15%).
- Heads-up showdowns after betting (53% of all deals there): no disagreement in 102 decided situations.
- For scale: under the solved strategy only 1.9% of deals are checked down six ways and 15.6% end three-way
  after betting. A table that checks more than the solver does will see the first case far more often.

The library tables add this up over every stored split-game solve of a table size (`bj-showdown-3p`, `-4p`, `-5p`,
`-6p`; 20 million deals per solve), and the full list of situations where the chart plays the worse action is in
`library/bj_showdown_*.report.txt`. Six-handed, over twelve flops:

- 5.8% of deals are checked down six ways, 9.1% end three-way after betting and 43.4% heads-up after betting.
  3.1% of players in a checked-down pot hold 20 or 21, 16.2% of players at a showdown after betting, 9.7% of all
  hands dealt.
- The chart plays the worse action in 18 of 2,318 decided situations. Checked down, first to hit or stand: stand
  on hard 15, 16 and 17 (hitting costs 0.8%, 0.8% and 1.8% of the blackjack half). Second and third to act there,
  with nobody pat before you: stand on hard 17 and 18; with one player pat before you, stand on hard 19, which the
  chart hits (hitting costs 5.0% second to act).
- After betting, first to hit or stand: hit hard 17 three-way (+1.65%) and hard 18 four-way (+1.5%).
- Followed everywhere, the chart gives up 0.026% of the blackjack half per player per showdown, so these are
  corrections at the edges, not a different game.

Three- and five-handed (twelve flops each since 2026-12-30) the chart plays the worse action in 5 of 607 and 12 of
1,721 decided situations. On the single three-handed T♥ 9♥ 2♣ solve (4 million deals) it plays the better action in all 335
decided situations. In this measurement the other players stay on the chart, so it shows where the chart is a poor reply
to real showdown hands, not what a re-solved hit/stand strategy would be; and "real" means the solver's own
betting strategy, which checks the river with its weak blackjack hands more reliably than people do. Every exception
listed in this section is a best reply to players who stay on the random-hands chart; the next section solves the
hit/stand phase again on these showdowns, and most of them do not survive.

### Hit or stand, re-solved for real showdowns

Added 2026-12-31. The measurement above keeps the other players on the random-hands chart, so its exceptions are
best replies to people who play that chart, and a best reply to one fixed chart can itself be exploited. `sgs bj-train
--solve` solves the hit/stand phase again where it is really played: every deal is played through a stored betting
strategy, and at the showdowns reached the hit/stand strategy is learned by self-play, with one chart for pots nobody
bet into and one for pots with a bet, each by the number of players left. The betting strategies stay as stored.

```
./sgs bj-train --solve library/solves/plojack-6p-Th9h2c.bin,library/solves/plojack-6p-Ks8d3c.bin --out my_charts.bin
./sgs bj-ev    --solve <the same solves> --showdown-policy my_charts.bin      # the referee, everyone on the new charts
./sgs bj-ev    --solve <the same solves> --showdown-policy my_charts.bin --after-hit
./sgs bj-check --solve <the same solves> --showdown-policy my_charts.bin      # best-response check
./sgs bj-check --solve <the same solves>                                      # the same check of the random-hands chart
./sgs bj-chart --table 6 --line checked --players 6     # the library's chart: six dealt in, nobody bet, six left
```

The viewer's Hit or stand tab shows these charts: pick how many players were dealt in and whether anybody bet. Cells
trained on fewer than 2,000 visits are drawn as dots, and a showdown too rare for a full chart says so instead of
offering a rule of thumb (`python3 tools/build_web.py` rewrites `web/data/bj.json` from the library's policy files).

`--iters` is deals per solve; deals are taken from the solves in turn, so every flop is seen all through training.
The library holds one pair of charts per table size (`bj-showdown-policy-3p` to `-6p`: every stored split-game solve
of that size, 20 million deals each, one thread, seed 1; 24 to 166 KB a file). Both checks on the same showdowns, the
referee at 20 million deals per solve and the best-response check at 4 million per solve:

| Players dealt in | Stored solves | Random-hands chart: worse action in | Random-hands chart: a re-trained player gains, average / most in one position | Re-solved charts: worse action in | Re-solved charts: a re-trained player gains, average / most in one position |
|---|---|---|---|---|---|
| 3 | 12 | 5 of 607 | 0.060% / 0.079% (+/- 0.006) | 0 of 599 | 0.003% / 0.012% (+/- 0.015) |
| 4 | 6 | 5 of 942 | 0.072% / 0.114% (+/- 0.033) | 0 of 930 | 0.003% / 0.484% (+/- 0.263) |
| 5 | 12 | 12 of 1,721 | 0.049% / 0.083% (+/- 0.006) | 0 of 1,700 | -0.002% / 0.053% (+/- 0.075) |
| 6 | 12 | 18 of 2,318 | 0.056% / 0.428% (+/- 0.453) | 0 of 2,282 | 0.004% / 0.140% (+/- 0.215) |

"Worse action in" counts decided situations (4 standard errors, at least 400 showdowns) in which the chart mostly plays
the action that measures worse with everyone else on that same chart. The gains are the best-response check: for each
hit/stand position on each line a player is re-trained against the charts and compared with them on the same cards,
in % of the blackjack half per showdown with a player in that position. "Average" is over every player at every
showdown; "most in one position" is the largest of them, with two standard errors. Where that figure is large its error
is too: it sits in a showdown that is hardly ever reached (the fourth to act after a bet four-handed is 0.06% of all players at
showdowns, the fifth six-handed 0.05%), where the charts saw few deals and the check few showdowns. Both are lower
bounds on what a perfect opponent could gain, and each re-trained player sees only what the chart sees. The re-trained
players start from the charts they are trained against (`--from-scratch` for the older kind, which finished 0.2% to 2.5% of
the half behind the charts in those rare positions for lack of deals: `BENCHMARKS.md`).

What changed, and what did not:

- **The corrections largely cancel once everyone makes them.** Six-handed, checked down, first to hit or stand with
  hard 16: against five players on the random-hands chart standing is better by 0.8% of the half; with everyone on the
  re-solved charts hitting is better by 1.2%. The re-solved first player takes a card on everything up to 18, so a
  player who stands pat in a checked pot really has 19 or better, and the players behind draw to beat that. Standing on
  a weak total only worked while they did not.
- **The charts differ in few places.** Counting situations seen at least 400 times, the re-solved chart's usual action
  differs from the random-hands chart's in 11 of 624 (three dealt in), 19 of 1,018, 29 of 1,820 and 33 of 2,475 (six),
  which is 2.6% to 2.9% of all decisions, and most of those are close calls either way.
- **The clear ones:** heads-up after a bet, second to act behind a player who drew, hard 15: stand (the random-hands
  chart hits 86% of the time; five- and six-handed hitting costs 0.6% of the half). Five- and six-handed, checked
  down, first to act, hard 18: hit (+0.3% and +0.2%). Three left after a bet, first to act, hard 17: stand, where the
  measurement against the random-hands chart said hit.
- **After a card** (`--after-hit`, 40 million deals per solve): the charts play the worse action in 2 of 1,165, 2 of
  1,795, 3 of 3,158 and 1 of 4,216 decided situations. Seven of the eight are spots where the chart mixes (for example
  fifth to act of five after a bet, hard 17 after one card); the eighth is heads-up after a bet, first to act, hard 16
  after two cards, where the chart stands and hitting measures 0.15% of the half better. `sgs advise` answers from the
  measured values, not the chart. The full lists are in `library/bj_showdown_solved_hit_*.report.txt`.
- **It barely moves the betting.** `sgs check --solve ... --showdown-policy` plays a stored betting strategy with
  these charts at showdown. Results by seat, antes per hand, random-hands chart then re-solved charts (8 million deals
  per seat and simulated, one thread; four-handed 6 million): three-handed K♠8♦3♣ −0.105, −0.001, +0.106 both ways;
  four-handed K♠8♦3♣ −0.093, −0.042, +0.040, +0.096 against −0.094, −0.043, +0.039, +0.097; six-handed T♥9♥2♣ −0.050,
  −0.024, −0.013, +0.025, +0.054, +0.007 against −0.049, −0.024, −0.014, +0.026, +0.053, +0.008. The most a seat gained
  by deviating in the betting was 0.004, 0.002 and 0.003 antes before and 0.005, 0.001 and 0.003 after, all inside the
  measurement's +/- 0.002 to 0.003. Solving six-handed T♥9♥2♣ again with the charts in place (`sgs solve
  --showdown-policy`, 40 million deals, seed 1) gave a first player who checks 83% of hands, as in the stored solve,
  and a button that bets 41% when checked to against 43%. So the stored betting solves were left as they are.

Still a model: the charts are an equilibrium of the hit/stand phase given the solver's own betting, which checks the
river with weak blackjack hands and bets strong ones more reliably than people do. They are per table size, not per
flop, and the hit/stand position is counted among the players left, whichever seats those are.

### `sgs rank-hands`

```
./sgs rank-hands --game plojack --players 6 --samples 20000 --out library/rank_plojack_6p.tsv
./sgs advise --hand AhKhTsTd --game plojack --players 6
```

Ranks every distinct starting hand of a game (16,432 for four cards once suits are interchangeable) by its
share of the pot against random hands with all five board cards to come; the split game also reports the PLO
half and the blackjack half. The table does not depend on the thread count. `sgs advise --hand ...` without a
flop reads the library table for that game and table size, or samples the one hand live if there is none.

Nobody folds in these numbers, so they say how a hand does when the pot is checked down, not how it plays.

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
| `--bets` | `50,100` for 2 to 4 players, `100` for 5 and 6 | bet sizes as % of pot, every street (`--flop-bets`, `--turn-bets`, `--river-bets` to split) |
| `--raises` | 1 | pot-sized raises allowed per street after the first bet |
| `--iters` | 20000000 | deals to train on |
| `--cache` | off | folder to keep hand buckets in (36 MB per flop and table size) |
| `--threads` | all cores | worker threads (every `sgs` command takes this) |
| `--float` | off | write the 32-bit file instead of the packed 8-bit one (`--bytes`: 8-bit, not packed) |

Solve files store each probability in 8 bits (rows are rounded to steps of 1/255 and still sum to one) and
each row's "how often seen" weight in 16 bits on a log scale, and leave out rows that were never seen in
training (they read back as "every action equally often", which is all they ever said). Since 2026-12-30 that
content is also packed: an adaptive range coder (`src/rangecoder.h`, no outside library) predicts each number
from the ones around it, for example a row's probabilities from the row of the next-weaker hand group. The
packed file carries its own length and a checksum, so a damaged file is refused instead of misread. Sizes of
the same K♠ 8♦ 3♣ solves, unpacked and packed:

| Solve | 8-bit file | Packed (default) | gzip -9 of the 8-bit file, for comparison |
|---|---|---|---|
| PLO4, 3 players, 20M deals | 300,143 | 108,210 | 154,576 |
| PLO + blackjack, 3 players, 20M deals | 913,988 | 279,120 | 410,669 |
| PLO4, 6 players, 40M deals | 1,488,539 | 354,305 | 537,930 |
| PLO + blackjack, 6 players, 40M deals | 3,199,820 | 570,339 | 865,256 |

Rounding to 8 bits was checked on 2026-12-29: a three-handed PLO4 solve was 300,143 bytes that way instead of
919,208 in 32 bits, and the same 4M-deal solve of K♠ 8♦ 3♣ stored both ways and simulated for 40 million deals
gave seat results within 0.003 antes of each other. Packing changes nothing further: it is lossless.

`sgs repack --solve old.bin --out new.bin` rewrites any older file and refuses unless the strategy reads back
identical; `--bytes` on `solve` or `repack` writes the unpacked 8-bit file and `--float` on `solve` the 32-bit
one. All of them load. The 34 solves in `library/solves/` were repacked this way (41,673,443 bytes down to
9,430,740), and the viewer data and five `sgs query` answers per solve were dumped before and after: no
difference in any of the 34. Re-running the stored command for K♠ 8♦ 3♣ three-handed PLO4 (20M deals, one
thread, seed 1) with today's build wrote the repacked library file byte for byte.

Speed on a 2-core machine: about 220,000 deals per second 3-handed, 160,000 4-handed, 100,000 6-handed with
two bet sizes; six-handed with the default single bet size, 10 million deals took 43 to 44 seconds (about
230,000 deals per second). Training, the best-response check and the equity calculator all run on every core
by default. Two threads were 1.3 to 1.7 times as fast as one in the 2026-12-29 timings (`BENCHMARKS.md`), less
than the doubling measured the day before on the same kind of machine; more than 2 cores has not been measured. Threads share the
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
./sgs check --solve library/solves/plo4-3p-Ks8d3c.bin --on-flop Kd7s2h     # the K83 strategy played on K72
```

`--on-flop` keeps the stored strategy and rebuilds the hand groups for another flop: the measurement behind
"Flops that are not in the library" above.

Since 2026-12-31 the seat that re-learns its play starts from the strategy being checked instead of from nothing
(its first strategy is the checked one, and a row moves away only as evidence against it builds up). The old
responder had to re-learn the whole strategy before it could beat it; on a four-handed tree or in a short check
it did not get that far, and "no gain found" then said nothing about the strategy. Measured on the same
strategies with the same deals (`BENCHMARKS.md`, 2026-12-31): the four-handed split-game solve of T♥ 9♥ 2♣
checked with 2M deals per seat went from −0.018 to −0.028 in every seat (the responder doing worse than the
strategy it was meant to beat) to −0.004 to +0.002; a deliberately short 1M-deal four-handed solve went from gains
of 0.027 to 0.049 to gains of 0.071 to 0.092; three-handed library solves at 20M deals per seat were unchanged
within the measurement error. It was not worse in any of the seven comparisons. `--from-scratch` runs the old
check. Either way the number is what one fixed, measured strategy for the seat gained, so it is still a lower
bound on what a perfect opponent could gain.

Library entries say which check measured them: `"check": "best-response check starting from the solved
strategy, ..."` for the new one. `python3 tools/build_library.py --recheck --only <text>` re-measures stored solves
with the current check without rebuilding them.

## Reference library

`library/` holds precomputed answers and a `manifest.json` that records, for every entry: what it is, the
rules version, the algorithm version, the exact command that built it, its parameters, how accurate it is,
the date and the code commit.

```
./sgs library --verbose              # list entries, their accuracy and anything stale
python3 tools/build_library.py       # build whatever is missing or stale
python3 tools/verify_library.py      # independent check of the hit/stand tables (about two minutes)
```

| Entries | What | How it was checked |
|---|---|---|
| `bj-ev-2p` to `bj-ev-6p` | Value of standing and of hitting for every fresh two-card hand, every seat and situation, 20 million deals per table size | A second implementation of the game in Python (`tools/verify_library.py`: own evaluator, own card split, own dealing and payouts) agrees on all 131 situations it sampled enough to compare at 2 and 3 players, largest difference 2.07 standard errors. `make test` re-measures 205 three-player situations with another seed: largest difference 3.3 standard errors. |
| `bj-ev-hit-2p` to `bj-ev-hit-6p` | Value of standing and of taking another card for a hand that has already taken one, two, or three or more cards, every seat and situation, 40 million deals per table size | The Python implementation agrees on all 151 situations it sampled enough to compare at 2, 3 and 4 players (largest difference 3.20 standard errors; see `sgs bj-ev` above for the follow-up on the first comparison). `make test` re-measures 247 three-player situations with another seed: largest difference 2.8 standard errors. The chart plays the better action in 5886 of 5889 decided situations; the 3 exceptions are near-even mixes (the chart hits 47%, 52% and 66% where standing or hitting is better by 0.2% to 7% of the half), and `sgs advise` answers from the measured values, not the chart. |
| `bj-showdown-3p`, `bj-showdown-4p`, `bj-showdown-5p`, `bj-showdown-6p` | Value of standing and of hitting at the showdowns the stored split-game solves reach, by whether anyone bet and how many players are left; 20 million deals per solve, on the twelve flops solved three-, five- and six-handed. Each table has a `.report.txt` beside it listing where the chart plays the worse action | `tools/verify_library.py` has the solver write out showdowns (who is in, their cards, the board, the hit cards) and replays them in its own Python implementation: its own hit/stand order, card split, chart play and payouts. 96,985 three-handed, 124,115 five-handed and 284,901 six-handed showdowns replayed: 22, 27 and 77 situations with at least 2,000 samples, largest difference 1.61, 1.74 and 3.24 standard errors (3.24 is on the high side for 77 comparisons, so the six-handed replay was repeated: with another seed the largest of 78 was 2.04, and with 854,040 showdowns the 196 situations differ by −0.07 standard errors on average with a spread of 1.07, where pure chance gives 1.0, largest 2.66). `make test` checks that all 7,804 rows show exactly what the hit/stand policy does for their key The three-handed table was rebuilt over twelve flops on 2026-12-30 and replayed again: 298,070 showdowns, 59 situations, largest difference 3.23 standard errors; a second replay with another seed and twice the deals: 596,545 showdowns, 90 situations, largest 2.87. The five-handed table was rebuilt over twelve flops the same day: 384,166 showdowns replayed, 71 situations, largest difference 2.92. |
| `bj-showdown-policy-3p` to `-6p` | Hit/stand charts re-solved on the showdowns the stored split-game solves reach: one chart for pots nobody bet into and one for pots with a bet, by players left; 20 million deals per solve, one thread, seed 1 (added 2026-12-31) | Best-response check on the same showdowns with responders that start from the charts, 4 million deals per solve per responder (table under "Hit or stand, re-solved for real showdowns"; the full output is in `library/bj_showdown_policy_*.check.txt`). `make test` loads every file through its checksum |
| `bj-showdown-solved-3p` to `-6p` | Value of standing and of hitting at those showdowns with every player on the re-solved charts, 20 million deals per solve; read first by `sgs advise --bj --table N --pot ...` | `tools/verify_library.py` reads the charts from the policy file with its own reader and replays showdowns the solver writes out, in its independent Python implementation: 298,377 three-handed, 167,609 four-handed, 384,195 five-handed and 427,585 six-handed showdowns; 60, 27, 71 and 77 situations compared, largest difference 2.52, 2.29, 2.85 and 2.13 standard errors. `make test` checks that all 9,257 rows show exactly what the policy file does for their line and key |
| `bj-showdown-solved-hit-3p` to `-6p` | The same for a hand that has already taken one, two, or three or more cards, 40 million deals per solve; read by `sgs advise --bj --drawn N --table N --pot ...` | The same replay in Python, one decision at a time after the first card: 298,456 three-handed and 428,002 six-handed showdowns, 38 and 45 situations compared, largest difference 2.00 and 2.24 standard errors. `make test` checks all 18,330 rows against the policy file for their line, key and cards taken |
| `bj-check-2p` to `bj-check-6p` | Best-response check of the hit/stand chart itself: per seat, what the chart wins and what a player re-trained against it wins, 8 million deals per training run and simulation (added 2026-12-31) | `make test` re-simulates the chart's share in all 20 seats from the shipped policy (largest difference 2.1 standard errors) and checks each manifest headline against its file; the gains themselves (0.013 to 0.040% of the half) are at the check's noise (0.035%) |
| `plo4-4p-<flop>` for K♠8♦3♣, A♠7♦4♦, 9♠8♦6♣, Q♥7♥7♣, J♥8♥4♥ and `plojack-4p-<flop>` for those and T♥9♥2♣ | Four-handed betting strategy, half-pot and pot bets and one raise per street, 60 million deals each, one thread, seed 1 (added 2026-12-31, 01:09 sprint run) | Best-response check starting from the solved strategy, 20 million deals per seat: the most a seat gains by deviating is 0.012 to 0.027 antes per hand in PLO4 and 0.001 to 0.006 in the split game. `bj-showdown-4p`, measured on the six split-game solves, was replayed by the independent Python implementation (167,136 showdowns, 27 situations compared, largest difference 2.03 standard errors) |
| `plo4-3p-Th9h2c`, `plo4-4p-Th9h2c`, `plojack-3p-Th9h2c` | The three solves in `out/` | Best-response check, 40 million deals per seat (the logs in `out/`) |
| `plo4-3p-<flop>`, `plojack-3p-<flop>` for K♠8♦3♣ (rainbow, dry), A♠7♦4♦ (two-tone, ace high), 9♠8♦6♣ (rainbow, connected), Q♥7♥7♣ (paired), J♥8♥4♥ (monotone) | Three-handed betting strategy, 20 million deals each, one thread, seed 1 | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.019 to 0.028 antes per hand in PLO4 and 0.005 to 0.014 in the split game. Re-running the K♠8♦3♣ PLO4 command gave the same file byte for byte. |
| `plo4-3p-<flop>`, `plojack-3p-<flop>` for A♠K♦6♣, K♥Q♥5♣, 7♠5♦2♣, Q♠J♦T♣, 6♥5♥4♣, 8♠8♦3♣ | The same three-handed tree and deal count, added 2026-12-30 (10:09 sprint run) | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.014 to 0.020 antes per hand in PLO4 (6 solves) and 0.005 to 0.010 in the split game (6 solves). Re-running the 7♠5♦2♣ split-game command with this branch's build gave the same file byte for byte. |
| `plo4-5p-<flop>`, `plojack-5p-<flop>` for T♥9♥2♣, K♠8♦3♣, A♠7♦4♦, 9♠8♦6♣, Q♥7♥7♣, J♥8♥4♥ | Five-handed betting strategy, one pot-sized bet and one raise per street, 20 million deals each, one thread, seed 1 | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.010 to 0.017 antes per hand in PLO4 (6 solves) and 0.004 to 0.017 in the split game (6 solves). Re-running the K♠8♦3♣ split-game command gave the same file byte for byte. |
| `plo4-5p-<flop>`, `plojack-5p-<flop>` for A♠K♦6♣, K♥Q♥5♣, 7♠5♦2♣, Q♠J♦T♣, 6♥5♥4♣, 8♠8♦3♣ | The same five-handed tree and deal count, added 2026-12-30 (10:09 sprint run) | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.005 to 0.016 antes per hand in PLO4 (6 solves) and 0.002 to 0.004 in the split game (6 solves). Re-running the Q♠J♦T♣ PLO4 command with this branch's build gave the same file byte for byte. |
| `plo4-6p-<flop>`, `plojack-6p-<flop>` for T♥9♥2♣, K♠8♦3♣, A♠7♦4♦, 9♠8♦6♣, Q♥7♥7♣, J♥8♥4♥ | Six-handed betting strategy, one pot-sized bet and one raise per street, 40 million deals each, one thread, seed 1 | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.007 to 0.016 antes per hand in PLO4 (6 solves) and 0.003 to 0.011 in the split game (6 solves). Re-running the K♠8♦3♣ PLO4 command gave the same file byte for byte. |
| `plo4-6p-<flop>`, `plojack-6p-<flop>` for A♠K♦6♣ (rainbow, ace-king high), K♥Q♥5♣ (two-tone, two broadway cards), 7♠5♦2♣ (rainbow, low), Q♠J♦T♣ (three to a straight), 6♥5♥4♣ (two-tone, low and connected), 8♠8♦3♣ (paired, rainbow) | The same six-handed tree and deal count, added 2026-12-30 | Best-response check, 20 million deals per seat: the most a seat gains by deviating is 0.008 to 0.015 antes per hand in PLO4 (6 solves) and 0.003 to 0.013 in the split game (6 solves). Re-running the Q♠J♦T♣ PLO4 command with the final build of this branch gave the same file byte for byte. |
| `rank-plo4-3p`, `rank-plo4-6p`, `rank-plojack-3p`, `rank-plojack-6p` | All 16,432 distinct starting hands ranked by pot share against random hands, 20,000 samples per hand | The Python implementation re-sampled 6 hands per table (best, quartiles, worst, one at random), 20,000 deals each: all 24 within 1.98 standard errors |

The split-game checks find less than the PLO4 checks partly because that game has four times the river groups
and the responder learns more slowly in the same 20 million deals; every "most a seat gains" figure is a lower
bound on what a perfect opponent could gain.

What the starting-hand tables say about the split game: the best hands hold a pair of kings or queens for
PLO next to an ace and a ten-card for blackjack. Three-handed, J♣K♣K♦A♦ wins 65.8% of the pot (51.5% of the
PLO half, 80.1% of the blackjack half); six-handed, T♣K♣K♦A♦ wins 43.3%. Four sevens are the worst hand at
both table sizes (12.8% and 3.8%).

An entry is used only if all of these hold; otherwise it is reported as stale and the answer is computed live:

- its rules version equals `RULES_VERSION` in `src/library.h` (bump it when a house rule changes),
- its algorithm version equals the current one for its kind (`ALGO_SOLVE`, `ALGO_BJ_EV`, `ALGO_BJ_CHECK` and so on),
- its file has the recorded hash,
- every file it was built from (the hit/stand policy, for the split game) still has the hash it had then.

`make test` fails if any shipped entry is stale, so a rules or policy change cannot quietly leave old answers
in place. "Byte for byte" holds for the same compiler, flags and CPU family: the default build uses
`-march=native`, and the same solve from a build without it (the CI flags) came out with different bytes on
2026-12-29, though statistically the same strategy. Builds are repeatable: every entry comes from one command with a fixed seed and thread count, and
betting solves are trained on one thread (two threads share tables without locks and do not repeat exactly).
The three older solves in `out/` were trained on two threads and are marked `"reproducible": false`.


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
- **One flop per solve.** The library covers twelve flops three-, five- and six-handed and six four-handed (and
  every suit-renamed version); any other spot is solved live and given a quick check, alongside the
  nearest stored solves played on that flop (see "Flops that are not in the library").
- **Five- and six-handed solves use a coarser betting tree:** one pot-sized bet and one raise per street. Half-pot bets
  do not exist in those answers.
  There is no preflop (bomb pots have none).
- **Bucketed hands.** 24 groups on the flop and turn and 15 on the river. Blockers are invisible to the
  strategy, and two hands in the same group always play the same.
- **Blackjack and betting are solved separately.** The betting solves play the random-hands hit/stand chart at
  showdown, although players at a real showdown bet their way there. Since 2026-12-31 the hit/stand phase is also
  solved on those showdowns, and playing the stored betting strategies with the re-solved charts moved no seat's
  result by more than 0.001 antes a hand on the three flops measured, so this limit is known to be small; the two are
  still not solved in one piece. Flop and turn buckets in the split game also ignore the blackjack hand, because it is
  not fixed until the river.
- **Few bet sizes.** Two bet sizes and one raise per street by default (one bet size for 5 and 6 players).
- **No double-board betting solver.** Two boards have equity support only.
- **Pineapple and dramaha: the discard and the draw are fixed rules**, not solved with the betting, and in dramaha
  the betting ignores how many cards the others drew (see the two "as implemented" sections). Their hand groups
  are rebuilt on every run (about a second for pineapple, four for dramaha on 2 cores); there is no disk cache
  and no library entry for either game yet, so every `advise` for them is a live solve.
- **Hold'em: preflop and postflop are not solved together.** `sgs preflop` has no play after the flop, and the flop
  solver's ranges are "top X%" guesses, not the preflop solver's output. Joining them (preflop ranges fed into flop
  solves, and flop values fed back into preflop) is the next step toward a full-hand answer.
- **Nit and squid games: the rest of the round is a simple model** (later pots go to a random player). No library
  entries: a side game always means a live solve.
- **Equal stacks.** Uneven stacks and side pots are not modelled.

## Layout

```
src/eval.*          hand evaluator
src/equity.*        equity calculator
src/bj.*            blackjack rules and hit/stand solver
src/abstraction.*   hand buckets for one flop
src/tree.*          pot-limit betting tree
src/solver.*        MCCFR, simulation, files, reports
src/rangecoder.h    adaptive range coder behind the packed solve files
src/variants.*      pineapple and dramaha: discard rule, draw rule, hand groups
src/variant_cmd.cpp draw / discard / side commands
src/side.h          nit game and squid game: what a round is worth
src/preflop.cpp     no-limit hold'em before the flop
tools/sweep.py      the nit-game sweeps behind results/
src/solve_cmd.cpp   solve / query / check commands
src/handrank.*      starting-hand classes and rankings
src/library.*       reference library: manifest, staleness, suit-relabelled lookup
src/advise_cmd.cpp  advise / library commands
src/json.*          small JSON reader for the manifest
src/selftest*.cpp   built-in checks (selftest_toy.cpp: small games with exact answers)
tools/build_web.py  turns solver output into viewer data
tools/bench.py      fixed speed benchmark; history in BENCHMARKS.md
tools/build_library.py   builds library/ and its manifest
tools/verify_library.py  independent Python check of the hit/stand tables, showdown tables and rankings
library/            reference library
web/                viewer; solver-worker.js and coi-sw.js run the WebAssembly build that `make wasm` writes to web/sgs/
data/, out/         trained hit/stand strategy and example solves
```

To rebuild everything shipped here from scratch: `make solves` (about 15 minutes on 2 cores), then
`python3 tools/build_web.py`.
