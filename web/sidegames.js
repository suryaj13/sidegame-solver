/* What a nit-game or squid-game round is worth to each seat.  The same arithmetic as src/side.h, so the
   page and the solver agree; tools/check_sidegames_js.py compares the two.

   kind     'nit' or 'squid'
   scoring  squid only: 'flat' (every squid worth one), 'rising' (1, 3, 6, 10, ...), 'doubling' (1, 3, 7, 15, ...)
   payout   what the loser pays each other player (nit), or per point of squid worth (squid)
   won      pots each seat has scooped so far this round
   Later pots are taken to go to a player picked at random. */
(function (root) {
  const TOP = 96;

  function squidWorth(scoring, k) {
    if (k <= 0) return 0;
    if (scoring === 'rising') return 0.5 * k * (k + 1);
    if (scoring === 'doubling') return Math.pow(2, k) - 1;
    return k;
  }

  function sideValues(kind, scoring, payout, won) {
    const n = won.length;
    const v = new Array(n).fill(0);
    const N = won.filter((w) => w === 0).length;  // players still at risk
    if (!N || !(payout > 0)) return v;
    if (kind === 'nit') return won.map((w) => (w ? payout : (payout * (N - n)) / N));
    // extra[m][j]: chance a player who already has a squid collects j more from the moment m players have none.
    const extra = [null, new Array(TOP + 1).fill(0)];
    extra[1][0] = 1;
    for (let m = 2; m <= N; m++) {
      const q = 1 / (m + 1), stop = m * q, row = new Array(TOP + 1).fill(0);
      for (let j = 0; j <= TOP; j++) {
        let acc = 0, geo = stop;
        for (let x = 0; x <= j; x++) { acc += geo * extra[m - 1][j - x]; geo *= q; }
        row[j] = acc;
      }
      extra.push(row);
    }
    const worth = (k, m) => { let e = 0; for (let j = 0; j <= TOP; j++) e += extra[m][j] * squidWorth(scoring, k + j); return e; };
    let late = 0, safeTotal = 0;
    for (let m = 2; m <= N; m++) late += worth(1, m - 1);
    for (let i = 0; i < n; i++) if (won[i]) safeTotal += worth(won[i], N);
    for (let i = 0; i < n; i++) v[i] = won[i] ? payout * worth(won[i], N) : (payout * (late - (safeTotal + (N > 1 ? late : 0)))) / N;
    return v;
  }

  /* What seat `winner` scooping the next pot changes for every seat. */
  function sideDelta(kind, scoring, payout, won, winner) {
    const before = sideValues(kind, scoring, payout, won);
    const next = won.slice();
    next[winner]++;
    const after = sideValues(kind, scoring, payout, next);
    return after.map((a, i) => a - before[i]);
  }

  /* True when the round is over: one player left without a pot. */
  function roundOver(won) { return won.filter((w) => w === 0).length <= 1; }

  root.SideGames = { squidWorth, sideValues, sideDelta, roundOver };
})(typeof window !== 'undefined' ? window : globalThis);
