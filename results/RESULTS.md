# Nit game sweeps

Made by `python3 tools/summarize.py` from the CSV files in this folder, which `python3 tools/sweep.py all` fills (2 cores, x86-64). One line per solve in the CSVs, with the setup in the columns. Nit-game values assume every later pot of the round goes to a random player (README, "Nit game and squid game, as implemented").

## No-limit hold'em before the flop

50 solves. 100 big blinds each, open to 2.5, limping allowed, payouts in big blinds. **Hands that see a flop are dealt to showdown with no more betting**, so these are a model's frequencies: compare rows, do not use them as charts. "Plays" is the share of hands a seat puts chips in with by choice. In the check that follows every solve, the most any seat gained by re-learning its play was 0.030 big blinds per hand (median over solves 0.000).

### Six-handed, fresh round: hands played by seat as the nit payout grows

| Nit payout | UTG plays | HJ plays | CO plays | BTN plays | SB plays | BB plays | Table average | Hands ending before the flop | Average pot |
|---|---|---|---|---|---|---|---|---|---|
| 0 | 13% | 15% | 20% | 24% | 45% | 60% | 29% | 16% | 10.2 |
| 1 | 21% | 25% | 29% | 29% | 59% | 56% | 36% | 4% | 13.6 |
| 2 | 27% | 30% | 34% | 33% | 64% | 49% | 40% | 2% | 16.9 |
| 3 | 33% | 38% | 37% | 39% | 64% | 43% | 42% | 2% | 20.3 |
| 5 | 44% | 45% | 42% | 47% | 64% | 43% | 48% | 2% | 27.7 |
| 10 | 63% | 55% | 52% | 51% | 64% | 46% | 55% | 2% | 45.0 |

### Six-handed, fresh round: first in (everyone before folded), limp and raise

| Nit payout | UTG limp / raise | HJ limp / raise | CO limp / raise | BTN limp / raise | SB limp / raise |
|---|---|---|---|---|---|
| 0 | 6% / 8% | 4% / 11% | 5% / 18% | 7% / 26% | 42% / 38% |
| 1 | 9% / 12% | 11% / 16% | 18% / 22% | 25% / 28% | 70% / 28% |
| 2 | 13% / 14% | 19% / 17% | 35% / 19% | 42% / 28% | 57% / 43% |
| 3 | 21% / 12% | 33% / 15% | 47% / 18% | 54% / 29% | 64% / 36% |
| 5 | 30% / 14% | 47% / 15% | 59% / 19% | 64% / 30% | 64% / 36% |
| 10 | 46% / 16% | 59% / 18% | 66% / 24% | 66% / 31% | 59% / 41% |

### Every table size, fresh round: average share of hands played

| Table | payout 0 | payout 1 | payout 2 | payout 3 | payout 5 | payout 10 |
|---|---|---|---|---|---|---|
| 2 players | 69% | 79% | 79% | 79% | 78% | 79% |
| 3 players | 54% | 69% | 78% | 84% | 90% | 92% |
| 4 players | 43% | 54% | 62% | 68% | 78% | 89% |
| 5 players | 35% | 44% | 48% | 53% | 60% | 73% |
| 6 players | 29% | 36% | 40% | 42% | 48% | 55% |

### Six-handed, by who still holds a chip

Seats marked * have already cleared their chip. Cells are the share of hands played.

| State | Payout | UTG | HJ | CO | BTN | SB | BB | Chip-holders, average | Safe seats, average |
|---|---|---|---|---|---|---|---|---|---|
| utg safe | 3 | 13%* | 52% | 46% | 46% | 66% | 46% | 51% | 13% |
| btn safe | 3 | 40% | 43% | 40% | 16%* | 70% | 44% | 48% | 16% |
| bb safe | 3 | 39% | 43% | 39% | 42% | 62% | 34%* | 45% | 34% |
| early three safe | 3 | 13%* | 13%* | 15%* | 79% | 90% | 64% | 78% | 14% |
| late three safe | 3 | 78% | 56% | 47% | 17%* | 27%* | 37%* | 60% | 27% |
| only btn bb hold | 3 | 13%* | 14%* | 18%* | 92% | 41%* | 69% | 81% | 22% |
| only sb bb hold | 3 | 13%* | 13%* | 16%* | 19%* | 95% | 70% | 83% | 16% |
| only utg bb hold | 3 | 98% | 15%* | 16%* | 18%* | 40%* | 66% | 82% | 22% |
| only co btn hold | 3 | 14%* | 15%* | 85% | 86% | 37%* | 43%* | 85% | 27% |
| utg safe | 10 | 15%* | 82% | 70% | 67% | 75% | 53% | 69% | 15% |
| btn safe | 10 | 78% | 62% | 57% | 18%* | 73% | 50% | 64% | 18% |
| bb safe | 10 | 76% | 62% | 54% | 52% | 67% | 31%* | 62% | 31% |
| early three safe | 10 | 15%* | 16%* | 17%* | 96% | 93% | 68% | 86% | 16% |
| late three safe | 10 | 98% | 92% | 84% | 20%* | 25%* | 39%* | 91% | 28% |
| only btn bb hold | 10 | 15%* | 15%* | 18%* | 98% | 39%* | 76% | 87% | 21% |
| only sb bb hold | 10 | 13%* | 14%* | 16%* | 20%* | 97% | 77% | 87% | 16% |
| only utg bb hold | 10 | 100% | 14%* | 15%* | 17%* | 40%* | 81% | 90% | 21% |
| only co btn hold | 10 | 18%* | 19%* | 97% | 95% | 31%* | 43%* | 96% | 28% |

### Six-handed squid game, fresh round

| Payout per squid | UTG plays | HJ plays | CO plays | BTN plays | SB plays | BB plays |
|---|---|---|---|---|---|---|
| 1 | 29% | 33% | 34% | 35% | 64% | 48% |
| 3 | 53% | 49% | 48% | 47% | 63% | 43% |

## Heads-up hold'em pots from the flop

96 solves. A 2.5 open called by the big blind at a six-handed table: 5.5 big blinds in the pot, 97.5 behind, bets of half pot or pot and one pot-sized raise per street. The big blind acts first with the top 55% of hands, the opener has the top 40%; **the ranges are the same in every row**, so only the side game changes. In the quick check after each solve the most a seat gained by deviating was 0.243 big blinds (median 0.088); those checks are short (1.5M deals a seat).

### Fresh round: how often the opener bets when checked to

| Flop | payout 0 | payout 1 | payout 2 | payout 3 | payout 5 | payout 10 |
|---|---|---|---|---|---|---|
| Ks7d2c | 45% | 50% | 54% | 58% | 63% | 68% |
| As8d3c | 42% | 47% | 57% | 63% | 64% | 66% |
| 7s3d2c | 61% | 61% | 63% | 63% | 64% | 63% |
| Th9h8c | 45% | 51% | 55% | 54% | 62% | 65% |
| 6s5d4c | 53% | 53% | 54% | 57% | 61% | 59% |
| QsQd5c | 47% | 55% | 63% | 68% | 70% | 69% |
| Jh8h4h | 51% | 58% | 60% | 60% | 61% | 76% |
| AhKhQc | 61% | 65% | 66% | 66% | 72% | 72% |
| average | 51% | 55% | 59% | 61% | 65% | 67% |

### Fresh round: how often that bet is pot-sized rather than half pot (share of all hands)

| Flop | payout 0 | payout 1 | payout 2 | payout 3 | payout 5 | payout 10 |
|---|---|---|---|---|---|---|
| Ks7d2c | 5% | 7% | 13% | 18% | 28% | 58% |
| As8d3c | 6% | 8% | 11% | 16% | 29% | 55% |
| 7s3d2c | 22% | 36% | 43% | 53% | 59% | 61% |
| Th9h8c | 17% | 20% | 24% | 38% | 40% | 62% |
| 6s5d4c | 28% | 35% | 44% | 51% | 59% | 58% |
| QsQd5c | 1% | 2% | 4% | 8% | 22% | 61% |
| Jh8h4h | 10% | 13% | 17% | 24% | 41% | 54% |
| AhKhQc | 26% | 29% | 45% | 47% | 56% | 69% |
| average | 14% | 19% | 25% | 32% | 42% | 60% |

### Fresh round: how often the big blind leads into the opener

| Flop | payout 0 | payout 1 | payout 2 | payout 3 | payout 5 | payout 10 |
|---|---|---|---|---|---|---|
| Ks7d2c | 11% | 15% | 17% | 18% | 19% | 27% |
| As8d3c | 4% | 5% | 4% | 6% | 7% | 6% |
| 7s3d2c | 21% | 20% | 23% | 21% | 23% | 23% |
| Th9h8c | 18% | 18% | 24% | 26% | 26% | 28% |
| 6s5d4c | 19% | 18% | 17% | 19% | 18% | 22% |
| QsQd5c | 28% | 34% | 40% | 42% | 47% | 52% |
| Jh8h4h | 9% | 11% | 14% | 16% | 18% | 31% |
| AhKhQc | 4% | 6% | 6% | 7% | 8% | 9% |
| average | 14% | 16% | 18% | 19% | 21% | 25% |

### Fresh round: how often the opener folds to a pot-sized lead

| Flop | payout 0 | payout 1 | payout 2 | payout 3 | payout 5 | payout 10 |
|---|---|---|---|---|---|---|
| Ks7d2c | 47% | 40% | 36% | 32% | 24% | 14% |
| As8d3c | 47% | 42% | 36% | 31% | 25% | 16% |
| 7s3d2c | 39% | 33% | 28% | 26% | 19% | 11% |
| Th9h8c | 47% | 41% | 36% | 32% | 24% | 17% |
| 6s5d4c | 45% | 39% | 36% | 31% | 22% | 18% |
| QsQd5c | 46% | 40% | 35% | 30% | 25% | 15% |
| Jh8h4h | 50% | 42% | 39% | 35% | 30% | 18% |
| AhKhQc | 43% | 36% | 32% | 29% | 21% | 11% |
| average | 45% | 39% | 35% | 31% | 24% | 15% |

### By who still holds a chip (averages over the 8 flops)

"Only these two hold": the four players who folded are already safe, so whoever loses this pot pays the table.

| State | Payout | Flops | Big blind leads | Opener bets when checked to | of which pot-sized (share of hands) | Opener folds to a pot lead |
|---|---|---|---|---|---|---|
| fresh | 1 | 8 | 16% | 55% | 19% | 39% |
| fresh | 2 | 8 | 18% | 59% | 25% | 35% |
| fresh | 3 | 8 | 19% | 61% | 32% | 31% |
| fresh | 5 | 8 | 21% | 65% | 42% | 24% |
| fresh | 10 | 8 | 25% | 67% | 60% | 15% |
| only these two hold | 3 | 8 | 26% | 69% | 66% | 10% |
| only these two hold | 10 | 8 | 31% | 70% | 70% | 0% |
| caller safe | 3 | 8 | 2% | 72% | 33% | 41% |
| caller safe | 10 | 8 | 0% | 90% | 72% | 36% |
| opener safe | 3 | 8 | 45% | 45% | 22% | 35% |
| opener safe | 10 | 8 | 77% | 33% | 22% | 30% |

## Three-handed bomb pots, all four games

156 solves, 6M deals each. One ante each, 20 behind, bets of half pot or pot and one pot-sized raise per street; payouts in antes. In the quick check after each solve the most a seat gained by deviating was 0.067 antes (median 0.016).

### Fresh round: how often first to act bets (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | 12% | 13% | 17% | 26% | 20% | 25% |
| PLO + blackjack | 10% | 14% | 25% | 42% | 29% | 35% |
| Dramaha | 17% | 17% | 22% | 36% | 24% | 29% |
| Pineapple | 10% | 13% | 18% | 23% | 21% | 23% |

### Fresh round: how often the button bets when checked to (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | 37% | 44% | 50% | 55% | 52% | 54% |
| PLO + blackjack | 37% | 44% | 52% | 68% | 52% | 59% |
| Dramaha | 46% | 49% | 54% | 55% | 56% | 56% |
| Pineapple | 36% | 42% | 50% | 57% | 52% | 55% |

### Fresh round: the button's pot-sized bets when checked to (share of hands) (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | 2% | 5% | 14% | 38% | 21% | 30% |
| PLO + blackjack | 1% | 5% | 15% | 46% | 22% | 33% |
| Dramaha | 10% | 27% | 50% | 55% | 55% | 56% |
| Pineapple | 4% | 7% | 14% | 31% | 17% | 25% |

### Fresh round: how often the next seat folds to a pot-sized bet from first to act (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | 73% | 65% | 56% | 40% | 52% | 47% |
| PLO + blackjack | 73% | 67% | 60% | 43% | 54% | 50% |
| Dramaha | 72% | 66% | 60% | 43% | 55% | 51% |
| Pineapple | 72% | 66% | 57% | 41% | 52% | 46% |

### Fresh round: what the button earns per hand, antes (chips plus side-game prospects) (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | +0.12 | +0.18 | +0.26 | +0.36 | +0.29 | +0.34 |
| PLO + blackjack | +0.09 | +0.10 | +0.07 | -0.02 | +0.05 | +0.01 |
| Dramaha | +0.11 | +0.15 | +0.19 | +0.13 | +0.19 | +0.16 |
| Pineapple | +0.12 | +0.17 | +0.25 | +0.34 | +0.27 | +0.33 |

### Fresh round: what first to act earns per hand, antes (average over the flops)

| Game | no side game | nit 1 | nit 3 | nit 10 | squid 3 | squid-rising 3 |
|---|---|---|---|---|---|---|
| PLO4 | -0.10 | -0.14 | -0.21 | -0.29 | -0.24 | -0.27 |
| PLO + blackjack | -0.09 | -0.11 | -0.10 | -0.08 | -0.10 | -0.09 |
| Dramaha | -0.09 | -0.12 | -0.15 | -0.08 | -0.16 | -0.13 |
| Pineapple | -0.10 | -0.14 | -0.21 | -0.29 | -0.22 | -0.26 |

### Nit game at 3 antes, by who is already safe (average of two flops)

| Game | State | First to act bets | Button bets when checked to | Next seat folds to a pot bet | Result: first / middle / button |
|---|---|---|---|---|---|
| PLO4 | first safe | 0% | 61% | 62% | +0.12 / -0.25 / +0.13 |
| PLO4 | middle safe | 54% | 66% | 68% | -0.45 / +0.18 / +0.27 |
| PLO4 | button safe | 27% | 11% | 39% | -0.35 / +0.02 / +0.33 |
| PLO + blackjack | first safe | 0% | 67% | 55% | +0.20 / -0.01 / -0.18 |
| PLO + blackjack | middle safe | 69% | 79% | 63% | -0.13 / +0.17 / -0.03 |
| PLO + blackjack | button safe | 47% | 21% | 37% | -0.24 / -0.06 / +0.29 |
| Dramaha | first safe | 0% | 52% | 64% | +0.19 / -0.07 / -0.12 |
| Dramaha | middle safe | 45% | 65% | 71% | -0.47 / +0.21 / +0.25 |
| Dramaha | button safe | 32% | 47% | 20% | -0.21 / -0.13 / +0.34 |
| Pineapple | first safe | 0% | 63% | 63% | +0.10 / -0.27 / +0.17 |
| Pineapple | middle safe | 53% | 71% | 66% | -0.44 / +0.16 / +0.28 |
| Pineapple | button safe | 25% | 11% | 38% | -0.35 / +0.03 / +0.32 |

### Squid game at 3 antes, by who already holds squids (T♥9♥2♣ only)

| Game | State | First to act bets | Button bets when checked to | Next seat folds to a pot bet | Result: first / middle / button |
|---|---|---|---|---|---|
| PLO4 | nobody has one | 18% | 45% | 52% | -0.21 / -0.05 / +0.27 |
| PLO4 | first to act has 1 | 1% | 49% | 49% | -0.13 / -0.09 / +0.22 |
| PLO4 | button has 1 | 19% | 39% | 45% | -0.26 / -0.01 / +0.27 |
| PLO4 | button has 3 | 27% | 36% | 30% | -0.36 / -0.01 / +0.37 |
| PLO + blackjack | nobody has one | 42% | 64% | 45% | -0.07 / +0.09 / -0.01 |
| PLO + blackjack | first to act has 1 | 17% | 66% | 45% | +0.04 / +0.03 / -0.08 |
| PLO + blackjack | button has 1 | 45% | 59% | 40% | -0.13 / +0.04 / +0.10 |
| PLO + blackjack | button has 3 | 48% | 49% | 30% | -0.18 / -0.04 / +0.22 |
| Dramaha | nobody has one | 24% | 53% | 62% | -0.18 / -0.01 / +0.18 |
| Dramaha | first to act has 1 | 1% | 50% | 58% | -0.06 / -0.01 / +0.07 |
| Dramaha | button has 1 | 35% | 54% | 48% | -0.21 / -0.09 / +0.30 |
| Dramaha | button has 3 | 36% | 51% | 11% | -0.20 / -0.23 / +0.43 |
| Pineapple | nobody has one | 23% | 51% | 52% | -0.25 / -0.07 / +0.32 |
| Pineapple | first to act has 1 | 5% | 50% | 49% | -0.15 / -0.13 / +0.28 |
| Pineapple | button has 1 | 17% | 41% | 44% | -0.26 / -0.00 / +0.27 |
| Pineapple | button has 3 | 27% | 36% | 38% | -0.36 / +0.00 / +0.36 |
