# Research notes: how people solve these games

What is published on the games this solver covers, how other people attack them, and what that says
about this solver's own choices. Gathered on 2026-12-31 from one pass of web searching. It is a
reading list with conclusions, not a complete survey: anything behind a paywall, in a private
Discord or in a training site's members area is not here.

Short version:

- **Nobody has published a solver for pineapple, dramaha, or PLO/blackjack bomb pots.** What exists
  is rules pages, magazine strategy columns and equity calculators.
- **The nit game and the squid game do have solver work behind them** (one group, a neural solver for
  six-max hold'em), and a simple formula for what a pot is worth that this solver reproduces.
- **The method everybody uses for multiway poker is the one used here**: counterfactual regret
  minimization on a simplified game, with no guarantee of an equilibrium once there are three or
  more players, checked by measuring how much a deviating player can gain.

## 1. Solving multiway poker in general

| Source | What it is | What matters here |
|---|---|---|
| Zinkevich, Johanson, Bowling, Piccione, [Regret Minimization in Games with Incomplete Information](https://era.library.ualberta.ca/files/vh53wx015/TR07-14.pdf) (2007) | The paper that introduced counterfactual regret minimization (CFR) | The algorithm this solver runs. Its guarantee (self-play converges to an equilibrium) only covers two-player zero-sum games. |
| Abou Risk, [Using CFR to Create a Competitive Multiplayer Poker Agent](https://poker.cs.ualberta.ca/publications/abourisk.msc.pdf) (MSc thesis) | Three-player limit hold'em agents built with CFR | States the problem plainly: with more than two players the guarantees are gone, and the thesis is that CFR agents may do well anyway. |
| Gibson, [Regret Minimization in Games and the Development of Champion Multiplayer Computer Poker-Playing Agents](https://www.cs.ualberta.ca/~games/poker/publications/gibson.phd.pdf) (PhD thesis), and [arXiv:1305.0034](https://arxiv.org/pdf/1305.0034) | Theory for CFR outside two-player zero-sum games | Proves CFR still removes strictly dominated plays in multiplayer games. Notes that results in an abstracted game carry no guarantee in the real one. |
| Brown and Sandholm, [Superhuman AI for multiplayer poker](https://par.nsf.gov/servlets/purl/10119653) (Science, 2019) | Pluribus: beat professionals at six-player no-limit hold'em | Monte Carlo CFR to build a "blueprint" on an abstracted game, then search during play. Plays one fixed strategy and does not adapt to opponents. The closest published relative of what this solver does per flop. |
| Brown, [Equilibrium Finding for Large Adversarial Imperfect-Information Games](https://www.csd.cmu.edu/sites/default/files/phd-thesis/CMU-CS-20-132.pdf) (PhD thesis, 2020) | Discounted CFR, pruning, warm starts, Deep CFR, depth-limited search | A menu of speed-ups. Discounting and warm starts are the two that would drop into this solver most easily. |
| [A Survey on Game Theory Optimal Poker](https://arxiv.org/pdf/2401.06168) (2024) | Overview of abstraction, betting models, Tartanian and Pluribus | Good map of the field. Makes the point that multiway bots have to give up on exact equilibria. |
| [Real-Time Parallel CFR](https://arxiv.org/html/2605.19928v1) (2026), [Deep (Predictive) Discounted CFR](https://arxiv.org/pdf/2511.08174v1) (2025) | Recent work on making CFR faster in a fixed time budget, and on neural versions | Relevant to the roadmap item "more than two cores" and to live solves in the browser. |
| [MonkerSolver](https://www.vip-grinders.com/poker-tools/monkersolver-review/) (commercial, since 2017) | Desktop solver for PLO and multiway spots | The tool PLO players actually use for multiway pots. Closed source; works on abstracted hands, as this solver does. |
| [GTO Wizard multiway preflop solver](https://www.pokernews.com/news/2026/02/gto-wizard-launches-multiway-preflop-solver-50550.htm) (February 2026) | On-demand multiway preflop solutions for up to nine players | Shows the commercial direction: a trained model answers instantly instead of solving each spot. |

What this means for the solver:

- External-sampling Monte Carlo CFR over hand groups is the standard approach, not a shortcut.
- There is no proof any multiway answer is an equilibrium, here or in any of the tools above. The
  honest measure is the one `sgs check` reports: how much one seat gains by re-learning its play
  against the others.
- Results from a simplified game are statements about the simplified game. The README says so next
  to every number.

## 2. Bomb pots

- [There's A Lot To Consider In Double Board Bomb Pot PLO](https://www.cardplayer.com/poker-news/29598-poker-strategy-there-s-a-lot-to-consider-in-double-board-bomb-pot-pot-limit-omaha) (Card Player):
  a hand walk-through. Its main reminder is that every hand sees the flop, so ranges are the whole deck.
- [What is a double board PLO bomb pot](https://techsaas.notion.site/Double-Board-PLO-Bomb-Pot-2ccd92c2f38a812c9365d0527514d4cc) (The Lodge): house rules, antes, how the bomb pot button moves.
- [Zero Tilt double board PLO bomb pot calculator](https://www.producthunt.com/@zerotiltpoker/activity): an equity calculator that handles two boards from one deck (scoops, splits, outs). Equity only, no betting.

No public betting solver for bomb pots turned up, single or double board. `sgs equity` already does
two-board equity; a two-board betting solver is still on the roadmap.

## 3. Pineapple

- Rules and the variants by when the third card goes: [DeucesCracked](https://www.deucescracked.com/learn/pineapple),
  [PokerTube](https://www.pokertube.com/article/pineapple-poker-rules), [SiGMA](https://sigma.world/play/poker/rules/pineapple-crazy-pineapple/),
  [PokerNews glossary](https://www.pokernews.com/pokerterms/pineapple-holdem.htm). Plain pineapple throws before the flop, crazy pineapple
  after the flop betting, lazy pineapple never (at most two cards play).
- Strategy advice is all prose: pick the two cards against the flop you see, expect stronger hands at
  showdown than in hold'em, bluff less. [Poker Skill](https://www.pokerskill.com/blog/crazy-pineapple-poker/) and
  [PokerNews on extra-hole-card games](https://www.pokernews.com/strategy/home-game-heroes-strategy-extra-hole-cards-flop-games-22385.htm) are typical.
- Jerrod Ankenman's old newsgroup post [Crazy Pineapple for Advanced Players](https://groups.google.com/g/rec.gambling.poker/c/s1AgbETSmSA)
  is about the hi-lo casino version and is half satire, but it is the only long-form treatment found.

No solver output and no research paper on any pineapple variant turned up.

How this solver treats it: the discard is a fixed rule (keep the pair most likely to beat the table
by the river), betting is solved around it, and `sgs discard` deals the three choices out so the rule
can be checked hand by hand. The rule cannot throw a card to mislead anyone, which is fine in
pineapple: the discard is face down and nobody learns anything from it.

## 4. Dramaha

Kevin Haney's Card Player series (2019) is the main body of strategy writing:

- [Some Dramaha Math](https://www.cardplayer.com/cardplayer-poker-magazines/66416-hossein-ensan-wins-wsop-main-event-32-17/articles/23764-some-dramaha-math):
  the "Golden Rule" that a strong draw hand matters most, and why small two pair is worth much less than it looks while a pair of aces holds up.
- [Navigating The Flop And Beyond In Dramaha](https://www.cardplayer.com/cardplayer-poker-magazines/66420-cppt-returns-to-live-casino-hotel-this-fall-32-21/articles/23814-navigating-the-flop-and-beyond-in-dramaha):
  discard decisions and deception. A pair drawing three improves 28.7% of the time, drawing two 25.9%, drawing one 17.0%, so keeping one
  kicker costs little and keeping two costs a lot. The number of cards you draw tells the table what you hold, and good players disguise it.
- [Fundamentals Of Limit Deuce To Seven Dramaha](https://www.cardplayer.com/?p=1038731) and
  [a 2-7 hand breakdown](https://www.cardplayer.com/poker-news/28987-poker-strategy-a-guaranteed-win-for-a-maniac): the low-draw variant, where standing pat as a bluff is a real play.

No solver and no research paper on dramaha turned up.

How this solver treats it, and where the writing above says it falls short:

- The draw is a fixed rule that maximises the chance of winning each half. `sgs draw` shows it and
  deals the options out. On the five hands in the self-test its choice is within 1.5% of the pot of
  the best option dealt out.
- **The betting does not use how many cards anyone drew.** Haney's whole second column is about that
  signal. This is the largest known gap: a player who stands pat and a player who draws three are
  the same to the solver on the turn.
- Nobody draws to mislead. The rule never stands pat on a weak hand or breaks a made hand.
- High draw only. The 2-7 variant is not implemented.

## 5. Nit game, stand-up game, squid game

They are one family. Everyone starts "standing" (or holding a nit chip, or without a squid); winning a
pot gets you out; the last one left pays the table.

| Source | What it says |
|---|---|
| [Poker Now: the Nit Game](https://www.pokernow.com/blog/nit-game-poker-now) | The rules as Poker Now runs them: a chip is cleared only by scooping the whole pot; the round ends when one chip is left; that player pays every participant a payout set in big blinds. |
| [QuintAce: Squid Classic](https://quintace-internals.pages.dev/squid-classic) | Solver study of the one-squid game in six-max hold'em, from a trained neural model at payouts of 1, 2, 3, 5 and 10 big blinds. Ten named effects, among them: every position opens wider, limping becomes normal, and a player's range depends on how many opponents are already safe. |
| [QuintAce: the invisible ante](https://quintace-internals.pages.dev/articles/uri-squid-invisible-ante/) | A formula for what a squid is worth: 6 × payout / (players still without one − 1), so 3.6 big blinds in a fresh six-handed game at a payout of 3 and 18 with two players left. Frames the game as a sit-and-go in reverse: the loser pays everyone. Button limping goes from 0.3% in a cash game to 30% at a payout of 3. |
| [Squid Solutions](https://squidsolutions.pages.dev/learn.html) | Rules of "progressive" squid: players can hold several, each squid can be worth more than the last, and some tables multiply the settlement by the number of players with none. Describes an app that computes a "perceived ante" per seat. |
| [WorldPokerDeals on GGPoker / ClubGG Squid](https://worldpokerdeals.com/blog/squid-poker-rules-and-where-to-play) | Online rules: at least four players dealt in, stacks of at least 35 big blinds, the last player without a win pays 2 big blinds per opponent. Says no developed strategy exists yet. |
| [Chasing Poker Greatness #122](https://chartable.com/podcasts/chasing-poker-greatness/episodes/139445150-122-tactical-tuesday-is-this-the-first-poker-standup-game-strategy-guide-ever) (2023) | Podcast episode on stand-up game strategy, built around being heads-up against the last player standing. |
| Bounty-tournament writing, e.g. [PokerStrategy on mystery bounties](https://www.pokerstrategy.com/news/content/122279/) | The standard trick for any bounty: turn it into chips and treat it as dead money in the pot. |

How this solver treats it:

- `--nit X` is the one-chip game (Poker Now's rules; QuintAce's "Squid Classic" is the same game).
  `--squid X` is the version where every scooped pot earns another squid and the loser pays per squid.
- The value of a round is computed per seat and added at the end of every hand, so it is not one
  number in the pot: each seat gets its own gain if it scoops and its own loss if someone else does.
  `sgs side` prints the table.
- For the nit game that table gives QuintAce's formula exactly (self-test 41 checks the 3.6).
- **The assumption behind the value**: later pots in the round go to a random player, all equally
  likely. QuintAce's solver shows why that is only a first step: the last player standing plays
  almost every hand, so the desperate win more pots than the safe. Fixing it means solving the round
  as a whole rather than one pot at a time.
- Progressive scoring and the "multiply by the number of losers" setting are not implemented.

## 6. What the research says to build next

In the order the sources make the case for them:

1. **Dramaha: put the number of cards drawn into the betting.** Published strategy treats it as the
   central signal. It means a draw step in the betting tree with a few public outcomes (pat, one,
   two, three or more), and a tree several times larger.
2. **Solve the draw and the discard with the betting** instead of fixing them by rule, so standing
   pat as a bluff and breaking a hand for the Omaha half become possible.
3. **Side games: model the rest of the round.** Replace "a random player wins the next pot" with win
   rates that depend on who is still standing, fitted from this solver's own solves of each state.
4. **Progressive squid scoring**, since that is what many live games now play.
5. **Two-board bomb pots**, which have plenty of players and no public solver.
6. **2-7 dramaha.**
