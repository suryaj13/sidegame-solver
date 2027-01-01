# What the nit game and the squid game do to poker strategy

**Solver results for no-limit hold'em and four bomb-pot games**

Surya Jagarlamudi · December 31, 2026 · code and data: [github.com/suryaj13/sidegame-solver](https://github.com/suryaj13/sidegame-solver)

## Abstract

The nit game (also called the stand-up game) and the squid game are side bets that run on top of a poker game: every player who wins a pot is safe, and the last player who has not won one pays the table. They move no chips during a hand, yet they change what every pot is worth. This report measures how much strategy should change. A counterfactual-regret solver was run on 270 configurations: no-limit hold'em before the flop at five table sizes, heads-up raised pots on eight flops, and three-handed bomb pots in PLO4, PLO with a blackjack split, pineapple and dramaha, each with and without a side game, at several payouts and at several points in a round.

Five results stand out.

1. **The side game loosens everyone, and mostly through limping.** Six-handed, the share of hands played rises from 29% to 42% at a payout of 3 big blinds and to 55% at 10. The button's first-in limp goes from 7% to 54%; its raising frequency barely moves.
2. **Hands stop ending before the flop.** 16% of six-handed hands end preflop without a side game, 2% with one at any payout from 2 up.
3. **Who is safe matters more than the size of the payout.** A player who has already won a pot plays about as tight as in a normal game. When only two players are still at risk, those two play 66% to 98% of their hands.
4. **After the flop, bets get bigger before they get more frequent.** The opener's pot-sized bets rise from 14% of hands to 60% as the payout goes from 0 to 10, while total betting frequency rises only from 51% to 67%. Folding to a pot-sized bet falls from 45% to 15%.
5. **The same pattern holds in every bomb-pot game tested.** In PLO4, PLO with a blackjack split, pineapple and dramaha, folding to a pot-sized bet falls from about 72% to about 58% at a payout of 3 antes and about 42% at 10, and a player who is already safe stops betting and makes money from the two who are not.

The solver, every configuration and every result are public. The main limits are stated in section 6: the preflop solver has no play after the flop, the flop solves use stand-in ranges, and the value of the side game is computed with a simple model of the rest of the round.

## 1. The games

**Nit game.** Every player starts with a nit chip. Winning a pot outright clears yours. When one player still holds a chip the round ends, and that player pays every other player a fixed amount X.

**Squid game.** Every pot won outright earns a squid, and a player can hold several. When one player has none the round ends, and that player pays every other player X for each squid that player holds.

In both, only a pot won outright counts: a folded-out pot does, a tie does not, and in a split-pot game a player must win both halves.

**The poker underneath.** No-limit hold'em, and four games dealt as bomb pots (everyone antes, no betting before the flop): PLO4; PLO4 with a blackjack split, where two of the four hole cards make the Omaha hand and the other two a blackjack hand for half the pot; pineapple, with three hole cards and one thrown away after the flop betting; and dramaha, with five hole cards, one draw after the flop betting, and the pot split between the best Omaha hand and the best five cards in hand.

## 2. What a pot is worth

A side game adds no chips to the pot. It adds a change in each player's prospects for the round. The solver needs that change as a number per seat, for every seat that might win.

**Assumption.** Every later pot of the round is won outright by one of the players at random, all equally likely.

**Nit game.** With n players and N still holding a chip, each chip-holder is equally likely to be the one who pays, so a chip-holder's round is worth X(N − n)/N and a safe player's is worth X. If a chip-holder wins this pot, its value rises to X. If a different chip-holder wins it, its value falls to X(N − 1 − n)/(N − 1). The gap between those two outcomes is

> swing = nX / (N − 1)

In a fresh six-handed round at X = 3 that is 3.6 big blinds, the figure published by the one other solver study of this game (section 7). With three chip-holders left it is 9, and with two it is 18: the loser of that race pays the whole table.

**Squid game.** Safe players keep collecting. While m players have no squid, a player who has one wins 1/m more on average before the next first-time winner, so H(N) = 1/2 + … + 1/N more by the end of the round. A player holding k squids is worth X(k + H(N)); the values of the players with none follow from the game being zero-sum.

Both formulas were checked by playing 400,000 rounds out per state under the assumption; they agree to within 0.03 at X = 2.

**How it enters a solve.** At the end of every hand, each seat's result is its chips plus the change in its round value given who won the pot. This is not the same as adding dead money to the pot: the winner gains, every other player still at risk loses a little, and safe players are unaffected (nit) or gain only by winning (squid).

## 3. Method

- **Solver.** External-sampling Monte Carlo counterfactual regret minimization, the standard method for multiway poker. With more than two players it carries no guarantee of reaching an equilibrium, so every solve is followed by a check: each seat in turn re-learns its play against the others, and the gain is reported.
- **Hold'em before the flop.** 2 to 6 players, 100 big blinds, all 169 starting hands solved separately. Actions: fold, call or limp, open to 2.5, re-raise to 3 times, then 2.3 times, with the last raise all-in. 10 to 20 million deals per solve. **When the preflop betting closes, the hand is dealt to showdown with no more betting.**
- **Hold'em from the flop.** A heads-up pot after a 2.5 open and a big-blind call at a six-handed table: 5.5 big blinds in the pot, 97.5 behind, bets of half pot or pot, one pot-sized raise per street. The big blind holds the top 55% of hands and the opener the top 40% in every run. 6 million deals per solve, hands in 24 groups on the flop and turn and 15 on the river.
- **Bomb pots.** Three players, one ante each, 20 behind, the same bet sizes, 6 million deals per solve, five flops. In pineapple the discard and in dramaha the draw follow a fixed rule and are not solved with the betting.
- **How good those rules are.** Each was measured by dealing random hands out to showdown for every choice (`sgs discard --study`, `sgs draw --study`; picking the best choice and measuring it use separate deals). The pineapple discard rule picks the best discard 95 to 97% of the time and gives up 0.01% of the pot or less on average on three flops, after a fix this measurement led to: the first version compared kept pairs with random two-card hands, and gave up 0.06 to 0.16%. The dramaha draw rule picks the best play 78 to 83% of the time and gives up 0.03 to 0.09% of the pot on two flops. Both are showdown measurements with no betting.
- **What was varied.** The payout (0, 1, 2, 3, 5, 10), who has already won a pot, the table size, and the flop.
- **Hardware.** Two x86-64 cores. A six-handed preflop solve with its check takes about a minute; a flop solve about 15 seconds.

## 4. Results: no-limit hold'em

### 4.1 Before the flop, fresh round

Share of hands each seat plays by choice, six-handed:

| Nit payout (bb) | UTG | HJ | CO | BTN | SB | BB | Table average | Hands ending before the flop | Average pot (bb) |
|---|---|---|---|---|---|---|---|---|---|
| 0 | 13% | 15% | 20% | 24% | 45% | 60% | 29% | 16% | 10.2 |
| 1 | 21% | 25% | 29% | 29% | 59% | 56% | 36% | 4% | 13.6 |
| 2 | 27% | 30% | 34% | 33% | 64% | 49% | 40% | 2% | 16.9 |
| 3 | 33% | 38% | 37% | 39% | 64% | 43% | 42% | 2% | 20.3 |
| 5 | 44% | 45% | 42% | 47% | 64% | 43% | 48% | 2% | 27.7 |
| 10 | 63% | 55% | 52% | 51% | 64% | 46% | 55% | 2% | 45.0 |

- **Early position loosens the most.** Under the gun goes from the tightest seat (13%) to the loosest non-blind seat (63%) at a payout of 10. One reading: when the prize is the pot itself, being in the hand matters more than being in position, and the earliest seats have the most players left to beat to a pot.
- **The big blind plays fewer hands, not more.** It already sees most flops for free or cheaply; with a side game it faces more raises behind more limpers and folds more of its worst hands.
- **The extra hands come in as limps.** First in, limp / raise:

| Nit payout (bb) | UTG | HJ | CO | BTN | SB |
|---|---|---|---|---|---|
| 0 | 6% / 8% | 4% / 11% | 5% / 18% | 7% / 26% | 42% / 38% |
| 3 | 21% / 12% | 33% / 15% | 47% / 18% | 54% / 29% | 64% / 36% |
| 10 | 46% / 16% | 59% / 18% | 66% / 24% | 66% / 31% | 59% / 41% |

Raising ranges grow by a few points; limping ranges grow by forty. A raise wins the blinds, and the blinds are now the small part of what is at stake. Nobody folds a hand that can win the pot at showdown, so raising buys less.

### 4.2 Table size

Average share of hands played, fresh round:

| Table | payout 0 | 1 | 2 | 3 | 5 | 10 |
|---|---|---|---|---|---|---|
| Heads-up | 69% | 79% | 79% | 79% | 78% | 79% |
| 3 players | 54% | 69% | 78% | 84% | 90% | 92% |
| 4 players | 43% | 54% | 62% | 68% | 78% | 89% |
| 5 players | 35% | 44% | 48% | 53% | 60% | 73% |
| 6 players | 29% | 36% | 40% | 42% | 48% | 55% |

Smaller tables loosen faster: the swing nX/(N − 1) is spread over fewer rivals, and each pot is more likely to be the one that decides the round. Heads-up is the exception and saturates at once, because the first pot won outright ends the round whatever the payout.

### 4.3 Round state

Six-handed, nit payout of 3. A star marks a seat that has already cleared its chip.

| Who is safe | UTG | HJ | CO | BTN | SB | BB | Chip-holders | Safe seats |
|---|---|---|---|---|---|---|---|---|
| nobody | 33% | 38% | 37% | 39% | 64% | 43% | 42% | |
| UTG | 13%* | 52% | 46% | 46% | 66% | 46% | 51% | 13% |
| BTN | 40% | 43% | 40% | 16%* | 70% | 44% | 48% | 16% |
| UTG, HJ, CO | 13%* | 13%* | 15%* | 79% | 90% | 64% | 78% | 14% |
| BTN, SB, BB | 78% | 56% | 47% | 17%* | 27%* | 37%* | 60% | 27% |
| all but BTN and BB | 13%* | 14%* | 18%* | 92% | 41%* | 69% | 81% | 22% |
| all but UTG and BB | 98% | 15%* | 16%* | 18%* | 40%* | 66% | 82% | 22% |

- **A safe player goes back to normal, or tighter.** A safe under-the-gun player plays 13% of hands, the same as with no side game; a safe button plays 16% against 24%, because the players behind are now calling and raising wider.
- **The last two at risk play almost everything.** With only under the gun and the big blind still holding chips, under the gun plays 98% of hands. At a payout of 10 it plays 100%.
- **The effect is larger than any payout change.** Going from a fresh round to the last two chip-holders at a payout of 3 moves the at-risk seats from 42% to about 82%; raising the payout from 3 to 10 in a fresh round moves the table from 42% to 55%.

### 4.4 The squid game before the flop

| Payout per squid (bb) | UTG | HJ | CO | BTN | SB | BB |
|---|---|---|---|---|---|---|
| 1 | 29% | 33% | 34% | 35% | 64% | 48% |
| 3 | 53% | 49% | 48% | 47% | 63% | 43% |

A squid game at a payout of 1 plays like a nit game at 2 to 3, and at 3 like a nit game at 5 to 10: the player who ends with none pays per squid, so the amount at stake grows with every pot the round lasts.

### 4.5 On the flop

Averages over eight flops, fresh round:

| Nit payout (bb) | Big blind leads | Opener bets when checked to | Opener bets pot (share of hands) | Opener folds to a pot-sized lead |
|---|---|---|---|---|
| 0 | 14% | 51% | 14% | 45% |
| 1 | 16% | 55% | 19% | 39% |
| 2 | 18% | 59% | 25% | 35% |
| 3 | 19% | 61% | 32% | 31% |
| 5 | 21% | 65% | 42% | 24% |
| 10 | 25% | 67% | 60% | 15% |

- **Size moves more than frequency.** The opener's betting frequency rises 16 points; the pot-sized share rises 46. With more riding on who wins the pot, a bet has to buy more folds to be worth making, and the caller has more reason not to give them.
- **Folding falls steadily.** Facing a pot-sized bet, the fold rate drops by roughly a third at a payout of 3 and by two thirds at 10.
- **Texture changes the size of the effect, not its direction.** On dry boards the pot-sized share starts near zero and climbs the most (Q♠Q♦5♣: 1% to 61%; K♠7♦2♣: 5% to 58%). On boards where big bets were already common it climbs less (6♠5♦4♣: 28% to 58%; 7♠3♦2♣: 22% to 61%).

By round state, averages over the same flops:

| State | Payout | Big blind leads | Opener bets when checked to | Opener bets pot | Opener folds to a pot-sized lead |
|---|---|---|---|---|---|
| fresh | 3 | 19% | 61% | 32% | 31% |
| these two are the last chip-holders | 3 | 26% | 69% | 66% | 10% |
| these two are the last chip-holders | 10 | 31% | 70% | 70% | 0% |
| the big blind is safe | 3 | 2% | 72% | 33% | 41% |
| the big blind is safe | 10 | 0% | 90% | 72% | 36% |
| the opener is safe | 3 | 45% | 45% | 22% | 35% |
| the opener is safe | 10 | 77% | 33% | 22% | 30% |

- **When both players are the last at risk, folding nearly stops**, and at a payout of 10 it stops entirely: the pot is worth so much more than any bet that every hand continues.
- **A safe player is attacked.** The player still at risk bets far more (the opener bets 90% when the big blind is safe at a payout of 10; the big blind leads 77% when the opener is safe), and the safe player stops leading. The safe player has no reason to fight for a pot that is worth only its chips against someone for whom it is worth much more.

## 5. Results: bomb pots

Three players, one ante each, 20 behind, payouts in antes, averages over five flops (T♥9♥2♣, K♠8♦3♣, 9♠8♦6♣, Q♥7♥7♣, J♥8♥4♥). 156 solves; the quick check after each found at most 0.067 antes of possible gain (median 0.016). The pineapple rows were solved again on 2026-12-31 after the discard rule was improved (section 3); they moved by one or two points.

### 5.1 Fresh round

How often the button bets when checked to, and how much of that is a pot-sized bet (share of hands):

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | progressive squid 3 |
|---|---|---|---|---|---|---|
| PLO4 | 37% (2% pot) | 44% (5%) | 50% (14%) | 55% (38%) | 52% (21%) | 54% (30%) |
| PLO + blackjack | 37% (1%) | 44% (5%) | 52% (15%) | 68% (46%) | 52% (22%) | 59% (33%) |
| Pineapple | 36% (4%) | 42% (7%) | 50% (14%) | 57% (31%) | 52% (17%) | 55% (25%) |
| Dramaha | 46% (10%) | 49% (27%) | 54% (50%) | 55% (55%) | 56% (55%) | 56% (56%) |

How often the next player folds to a pot-sized bet from the first player:

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | progressive squid 3 |
|---|---|---|---|---|---|---|
| PLO4 | 73% | 65% | 56% | 40% | 52% | 47% |
| PLO + blackjack | 73% | 67% | 60% | 43% | 54% | 50% |
| Pineapple | 72% | 66% | 57% | 41% | 52% | 46% |
| Dramaha | 72% | 66% | 60% | 43% | 55% | 51% |

- **The response is nearly the same in all four games.** Folding to a pot-sized bet falls from 72 to 73% with no side game to 56 to 60% at a payout of 3 and 40 to 43% at 10, whatever the cards are doing. The side game acts on the price of the pot, and the price is the same in every game.
- **Bets get bigger here too.** Pot-sized bets from the button go from almost none to between 14% and 50% of hands at a payout of 3. Dramaha moves first and furthest.
- **A squid game at 3 sits between a nit game at 3 and one at 10** on every measure, as it did before the flop.

### 5.2 What position is worth

The button's result per hand in antes, chips plus the change in its side-game prospects:

| Game | no side game | nit 1 | nit 3 | nit 10 |
|---|---|---|---|---|
| PLO4 | +0.12 | +0.18 | +0.26 | +0.36 |
| Pineapple | +0.12 | +0.17 | +0.25 | +0.34 |
| Dramaha | +0.11 | +0.15 | +0.19 | +0.13 |
| PLO + blackjack | +0.09 | +0.10 | +0.07 | −0.02 |

- **In the single-pot games the side game triples the value of the button** (+0.12 to about +0.35 at a payout of 10), and the first player loses the same amount more.
- **In the split-pot games it does not.** A pot only counts when it is won outright, and in dramaha and the blackjack game half the pot is decided by cards the betting cannot move. In the blackjack game the button, which acts last in the betting but first when hitting or standing, ends up slightly behind at a payout of 10.

### 5.3 When one player is already safe

Nit game at 3 antes, averages of two flops:

| Game | Who is safe | First to act bets | Button bets when checked to | Result: first / middle / button (antes) |
|---|---|---|---|---|
| PLO4 | first to act | 0% | 61% | +0.12 / −0.25 / +0.13 |
| PLO4 | button | 27% | 11% | −0.35 / +0.02 / +0.33 |
| Pineapple | first to act | 0% | 63% | +0.10 / −0.27 / +0.17 |
| Pineapple | button | 25% | 11% | −0.35 / +0.03 / +0.32 |
| PLO + blackjack | first to act | 0% | 67% | +0.20 / −0.01 / −0.18 |
| PLO + blackjack | button | 47% | 21% | −0.24 / −0.06 / +0.29 |
| Dramaha | first to act | 0% | 52% | +0.19 / −0.07 / −0.12 |
| Dramaha | button | 32% | 47% | −0.21 / −0.13 / +0.34 |

- **A safe player stops betting.** Safe and first to act, the lead rate is 0% in all four games. A safe button in PLO4 or pineapple bets 11% when checked to, against 36 to 37% in a normal game.
- **Being safe is worth chips.** For a safe player the result is chips alone, and it is positive from the worst seat at the table: +0.10 to +0.20 antes per hand from first position, where the same seat loses about 0.10 in a normal game. The two players still at risk are paying too much to each other to win the pot, and the safe player collects when it holds a real hand.

### 5.4 Progressive squid, and holding squids

In a progressive squid game each squid in a stack is worth one more than the last, so stacks of 1, 2, 3, 4 are worth 1, 3, 6, 10 payouts (`--squid-scoring rising`). Under the random-winner model of section 2 the first scoop of a fresh three-handed round is worth, on top of the chips:

| | nit 3 | squid 3 | progressive squid 3 | nit 10 |
|---|---|---|---|---|
| Worth of the first scoop to its winner (antes) | 3.0 | 4.5 | 6.75 | 10.0 |
| Folds to a pot-sized bet, average of the four games | 58% | 53% | 48% | 42% |

- **Strategy follows the price.** The progressive column in the 5.1 tables sits between the flat squid game and the nit game at 10 in the same order as the worth of a scoop, in every game (dramaha's button is already betting pot with every hand it bets, so it has nowhere left to move).
- **Nobody is safe in a squid game.** A nit-game player who has won a pot gains nothing more from the side game. A squid-game player gains one more payout for every further pot, from the same loser. Squid game at 3 antes on T♥9♥2♣, one solve per row:

| Game | State | First to act bets | Button bets when checked to | Next seat folds to a pot bet |
|---|---|---|---|---|
| PLO4 | nobody has one | 18% | 45% | 52% |
| PLO4 | first to act has 1 | 1% | 49% | 49% |
| PLO4 | button has 1 | 19% | 39% | 45% |
| PLO4 | button has 3 | 27% | 36% | 30% |
| Pineapple | nobody has one | 23% | 51% | 52% |
| Pineapple | first to act has 1 | 5% | 50% | 49% |
| Pineapple | button has 1 | 17% | 41% | 44% |
| Pineapple | button has 3 | 27% | 36% | 38% |

- **A button holding a squid keeps betting**: 39 to 41% when checked to, against 11% for a safe button in the nit game (5.3). Its bets still carry 3 antes of side-game value, where the nit-game button's carry none.
- **The more squids one player holds, the less the others fold.** With three squids on the button, each of the other two is facing a bill of 9 antes and rising, and folding to a pot-sized bet drops to 30 to 38%. Out of position, a holder still stops leading (1 to 5%), as in the nit game.
- These are single solves on one flop, so read the direction and not the last digit. The other two games are in `results/RESULTS.md`.

## 6. Limits

1. **The preflop solver has no play after the flop.** Hands that see a flop are dealt to showdown. Calling and limping are therefore worth more than at a real table, and postflop position is worth nothing. The direction and rough size of each effect should carry over; the ranges themselves should not be used as charts.
2. **The flop solves use stand-in ranges** ("the top X% of hands") that are held fixed across payouts. Real ranges differ in shape, and they widen when a side game is on. Section 4.5 isolates the postflop effect; it does not describe a full hand.
3. **The value of the round assumes later pots go to a random player.** In these very results, players still at risk play two to four times as many hands as safe ones, so they win more pots than the model assumes. A pot is worth somewhat less to a chip-holder and the round somewhat more to a safe player than computed here, most of all late in a round.
4. **Short solves.** The flop and bomb-pot solves use 6 million deals. Their quick checks found a median of 0.09 big blinds of possible gain in a 5.5 big blind pot for hold'em and 0.016 antes in a 3 ante pot for the bomb pots. Trends across dozens of solves are the finding; single cells are rough.
5. **Simplified games.** Two bet sizes and one raise per street; hands grouped into 24 to 60 classes; equal stacks; no rake. In pineapple the discard and in dramaha the draw are fixed rules, and dramaha's betting ignores how many cards the others drew, which published strategy treats as the main signal.
6. **Multiway solves are not proven equilibria**, here or in any other tool. The check after each solve is a lower bound on what a deviating player could gain.

## 7. Related work

- Counterfactual regret minimization: Zinkevich, Johanson, Bowling and Piccione (2007). Its multiplayer use without guarantees: Abou Risk's and Gibson's theses at the University of Alberta, and Pluribus (Brown and Sandholm, Science, 2019), which beat professionals at six-player hold'em with Monte Carlo CFR on an abstracted game.
- The one published solver study of this side game is QuintAce's "Squid Classic" (2026), from a neural solver for six-max hold'em. It reports the same formula for the value of a squid, wider ranges in every position, limping becoming a normal way to enter a pot, and ranges that depend on how many opponents are already safe. Its fresh-game figure of 42.9% of hands played at a payout of 3 is close to the 42% table average found here with a much simpler model.
- Rules: Poker Now's Nit Game, and the progressive-scoring squid variants now common in live games, which are not covered here.
- No published solver work was found for pineapple, dramaha or split-pot bomb pots. Links for all of the above are in [RESEARCH.md](RESEARCH.md).

## 8. Reproducing this

```
make
python3 tools/sweep.py all        # about three hours on two cores; skips what is already done
python3 tools/summarize.py        # rewrites results/RESULTS.md from the CSV files
```

`results/nit_preflop.csv`, `results/nit_flops.csv` and `results/side_bombpots.csv` hold one line per solve with the setup in the columns. `./sgs side --nit 3 --players 6` prints the pot-worth table of section 2, and `./sgs selftest` runs the checks behind the solver, including the ones for the side-game values.
