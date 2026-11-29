# Results

What the programs of this library have shown about hex_reclaim so far. The measurements were made from 2026-11-27 to 2026-11-29, with GCC `-O2` on a 2-core cloud Xeon, one thread per search or solve except under [Parallel search](#parallel-search).

`n` is the radius of the board and `m` the number of pieces per player. P0 moves first. There are two kinds of results:

- **Proven:** the exhaustive solver or the tree search established the outcome with best play.
- **Measured:** how often a side won games played by programs. This does not show who wins with best play.

## Summary

- Radius 1 and 2 are solved for every `m`: from the empty board P0 wins with best play, by exactly one cell.
- On radius 2 with `m` of 2 or more, P0 wins after every first move. With `m` = 1, P0 must not start in the center or in a corner.
- Nothing is proven from the empty board of any larger board.
- P0 won more than half of the games in every setting measured, but how often depends strongly on how well the sides play.
- At equal time, a search with sweeping playouts beats one with uniformly random playouts on radius 4 and more: in about 9 games of 10 or better from radius 5 on.
- With 10 ms per move, 2 threads won 58% of the games against 1, whether they shared a tree or searched separately; the shared tree won 54% against the separate ones.
- The results do not show which `n` and `m` to choose, or what compensation P1 should get on the larger boards.

## Solved boards

`hexreclaim_solve.h` searches the whole game; `examples/solve.c` prints these results. Every first move is a placement, and the four listed for radius 2 stand for all 19 cells by symmetry.

| Board | First move of P0 | Winner with best play, and margin in cells |
|---|---|---|
| n=1, every m | either: center or edge | P0 by 1 |
| n=2, m=1 | center (0, 0) | P1 by 1 |
| n=2, m=1 | next to the center (1, 0) | P0 by 1 |
| n=2, m=1 | corner (2, 0) | P1 by 1 |
| n=2, m=1 | middle of an edge (1, 1) | P0 by 1 |
| n=2, m=2 and more | any | P0 by 1 |

- **Every `m` is covered.** A player can never have more than 5 pieces on the board of radius 1, or more than 13 on that of radius 2, because the other player must keep filling cells to make moves. Larger `m` therefore give the same game. Solved: `m` = 1 to 5 and 7 on radius 1; `m` = 1 to 13, 19 and 255 on radius 2.
- **Effort.** With a table of 2^24 entries, the empty board and each first move took at most 1.5 s each.
- **Checks.** `tests/test_solve.c` compares the solver with a plain search of every line on 7989 positions of radius 1 and 960 endgames of radius 2, and with proofs of the tree search; they all agree. The results also agree with a separate exhaustive search, which is not part of this repository.

## Proofs by the tree search

The tree search found these before the solver existed, with uniformly random playouts (`playout` set to `hr_pos_playout`). All agree with the table above.

| Board | Position searched | Winner with best play |
|---|---|---|
| n=1, m=1 to 7 | empty board | P0 |
| n=2, m=1 | empty board | P0 |
| n=2, m=1 | after P0 places in the center or in a corner | P1 |
| n=2, m=1 | after P0 places next to the center or in the middle of an edge | P0 |
| n=2, m=2 | empty board | P0; placing at (1, 0), next to the center, wins |

`tests/test_mcts.c` compares proofs with its own exhaustive solver on 2107 positions of radius 1 and 300 endgames of radius 2, and they all agree.

### Effort on radius 2

| Position | Without transposition table | With transposition table |
|---|---|---|
| m=1, empty board | 3.80 million iterations, 4 s | 1.49 million, 2 s |
| m=1, after center | 0.27 million, 0.2 s | 0.17 million, 0.2 s |
| m=1, after next to center | 9.44 million, 11 s | 3.34 million, 5 s |
| m=1, after corner | 0.20 million, 0.2 s | 0.09 million, 0.1 s |
| m=1, after edge middle | 3.68 million, 3 s | 1.50 million, 2 s |
| m=2, empty board | not proven: node array full after 118 million, 239 s | 35.6 million (67.4 million nodes), 86 s |

### Effort with sweeping playouts

With sweeping playouts, which are the default now, the same proofs took fewer iterations. One seed each:

| Position | Uniform, with table | Sweeping, with table | Uniform, without | Sweeping, without |
|---|---|---|---|---|
| m=1, empty board | 1.49 million | 1.29 million | 3.80 million | 3.07 million |
| m=1, after center | 0.17 million | 0.11 million | 0.27 million | 0.22 million |
| m=1, after next to center | 3.34 million | 2.46 million | 9.44 million | 6.79 million |
| m=1, after corner | 0.09 million | 0.06 million | 0.20 million | 0.15 million |
| m=1, after edge middle | 1.50 million | 1.35 million | 3.68 million | 2.97 million |
| m=2, empty board | 35.6 million, 86 s | 13.2 million, 28 s | – | – |

### Attempts without a proof

All with uniform playouts and from the empty board of radius 2, which the solver settles in about a second:

- `m` = 3 with a table: node array of 2^28 nodes full after 131 million iterations (394 s).
- `m` = 3 and `m` = 4 without a table: not proven in 110 s with up to 2^27 nodes.
- `m` = 4 with a table, and `m` of 5 or more, were not tried, nor was any of these with sweeping playouts.

## Playouts

The search judges a position by playing it out. Uniformly random playouts (`hr_pos_playout`) make every legal move equally likely. Sweeping playouts (`hr_pos_sweeping_playout`) direct every sweep along the longest line of its piece, and in 1 move of 5 sweep a random piece at once if that claims anything.

### Sweeping against uniform at equal time

Share of the games won by the search with sweeping playouts, with 95% intervals. Both searches had the same CPU time for each move.

| Board | 5 ms per move | 25 ms per move | Games per entry |
|---|---|---|---|
| n=2, m=3 | 49 ± 8% | 51 ± 8% | 160 |
| n=3, m=3 | 54 ± 8% | 55 ± 8% | 160 |
| n=3, m=6 | 55 ± 8% | 54 ± 8% | 160 |
| n=4, m=6 | 78 ± 6% | 62 ± 8% | 160 |
| n=5, m=12 | 94 ± 4% | 89 ± 5% | 160 |
| n=6, m=20 | 95 ± 4% | 97 ± 3% | 100 |
| n=8, m=20 | 100% | 100% | 60 |

- **From radius 4 on, sweeping playouts win clearly**, and almost always on large boards.
- **On radius 2 and 3 no difference shows** beyond chance. On n=2, m=3 these games cannot show one: P0 won 316 of the 320, whichever side it used.
- **The gain does not come from speed.** Alone, sweeping playouts run at 86 to 89% of the speed of uniform ones up to radius 4, at about the same speed on radius 5 and 6, and 14% faster on radius 8, where they end sooner.
- Per move, 5 ms gave about 2,000 to 5,900 iterations and 25 ms about 10,000 to 24,000, fewer on larger boards. Longer times were not tested.

### Other rules tried

These were compared in shorter series at 5 ms per move on radius 3 to 6, with 100 to 300 games per setting, which only shows large effects.

- Taking the longest sweep of all pieces, with some chance, whenever it claims 2 cells or more, won about 84% against uniform playouts on radius 5. Looking at one random piece only was cheaper and stronger.
- Directing every sweep along the longest line, with nothing else changed, was stronger again. Adding the random piece in 1 move of 5 was the strongest rule tried: it won 55 to 61% against the former on radius 4 to 6.
- Against uniform playouts, taking the larger of two random moves and learning move averages during the search (MAST) gained little or nothing. Placing less often, and avoiding sweeps that claim nothing, helped somewhat on radius 5 (61% and 65%).
- Weaker than uniform playouts were choosing between placements by the open lines around them, either way (28 to 44%), and winning at once when possible, which costs time (36 to 50%).
- With sweeps along the longest line, an exploration constant of 0.6 was weaker than the default 0.35, and 0.2 about as good.

## Parallel search

Two threads on 2 cores, used in two ways: one search shared by both (tree parallelization, `hr_mcts_run_shared`), or one search for each (root parallelization), whose statistics are added up. Without a transposition table unless stated. More than 2 threads were not measured.

### Iterations

Iterations per second, as a multiple of those of one thread with `hr_mcts_run`.

| Board | One thread alone, iterations per second | `hr_mcts_run_shared`, 1 thread | Shared tree, 2 threads | Separate trees, 2 threads |
|---|---|---|---|---|
| n=3, m=6 | 417,000 | 0.96 | 1.67 | 1.90 |
| n=4, m=6 | 272,000 | 0.93 | 1.68 | 1.80 |
| n=5, m=12 | 188,000 | 0.96 | 1.70 | 1.78 |
| n=6, m=20 | 142,000 | 0.99 | 1.86 | 1.92 |

- These are searches of the empty board for 100 ms, medians of 7. With 10 ms (31 runs) or with a transposition table (7 runs), the shared tree reached 1.54 to 1.77 times, separate trees 1.77 to 1.94 times.
- **Later in the game the shared tree gains less.** Over 40 positions of each board reached by random moves, with 10 ms each and leaving out positions proven in that time, it reached 1.38 to 1.57 times, separate trees 1.79 to 2.01 times.
- **Sharing costs one thread little:** 0 to 7% of its speed. With one thread it grows exactly the tree that `hr_mcts_run` grows.

### Strength at equal time

Share of the games won by the side named first, with 95% intervals. Every side had the same wall-clock time for each move.

| Board | Games | Shared tree against 1 thread | Separate trees against 1 thread | Shared tree against separate trees |
|---|---|---|---|---|
| n=3, m=6 | 320 | 51 ± 5% | 51 ± 5% | 52 ± 5% |
| n=4, m=6 | 320 | 54 ± 5% | 55 ± 5% | 54 ± 5% |
| n=5, m=12 | 240 | 58 ± 6% | 62 ± 6% | 54 ± 6% |
| n=6, m=20 | 200 | 76 ± 6% | 71 ± 6% | 59 ± 7% |
| All | 1080 | 58 ± 3% | 58 ± 3% | 54 ± 3% |

These had 10 ms per move. With 40 ms, the shared tree won 53 ± 4% of 540 games against separate trees: 53%, 51%, 52% and 55% from radius 3 to 6, on half as many games each.

- **Both ways help, little on radius 3 and much on radius 6.**
- **Against one thread they come out the same.** In total both won 627 of 1080 games.
- **Against each other, the shared tree is slightly ahead at 10 ms,** although it runs fewer iterations. With 40 ms its lead could be chance.
- An earlier series called `hr_parallel_run` in batches of 512 iterations, starting new threads for every batch: the two searches then reached 1.7 to 1.8 times the iterations of one and won 298 of 540 games, or 55 ± 4%.

## Win rate of the first player

Share of the games won by P0, with 95% intervals, with uniformly random playouts in every search.

| Board | Uniformly random moves | Search, 2,000 iterations per move | Search, 20,000, run A | Search, 20,000, run B |
|---|---|---|---|---|
| n=2, m=3 | 60.1% | 62 ± 3% | 99 ± 1% | 98.5 ± 1% |
| n=3, m=3 | – | 77 ± 3% | 74 ± 6% | 71 ± 4% |
| n=3, m=6 | – | 75 ± 3% | 76 ± 6% | 77 ± 4% |
| n=4, m=6 | – | 72 ± 3% | 73 ± 6% | 69 ± 5% |
| Games per entry | 20 million | 1,000 | 200 | 400 |

A dash means that no figure was recorded. In run A both sides used the same search. In run B and in the games with 2,000 iterations, one side used a transposition table and the other did not; no difference in strength between the two was found (see below).

- **P0 is ahead in every setting.**
- **The rate depends on playing strength.** P0 wins n=2, m=3 with best play, yet random moves and 2,000 iterations give only about 60%. The rates for radius 3 and 4 therefore do not tell how large the advantage of P0 is with best play, and they may change with larger budgets.
- **No clear effect of `m`.** On radius 3 the differences between `m` = 3 and `m` = 6 are small and do not point the same way in all runs.

## Open questions

- **Choice of `n` and `m`.** No conclusion yet.
- **Compensation for P1.** On radius 2 with `m` of 2 or more, P0 wins after every first move by exactly one cell: a compensation of one cell would make the game a draw, and two cells would make P1 win. For larger boards there is no data, as the tree search only learns who wins, not by how many cells.

## Strength of the search

All searches here used uniformly random playouts. Flat Monte Carlo, used for comparison, divides the same number of random playouts evenly among the moves of the current position and picks the move with the highest win rate. The table gives the win rate of the side named first.

| Match | Games | n=2, m=3 | n=3, m=6 | n=4, m=6 |
|---|---|---|---|---|
| Search 2,000 against flat Monte Carlo 2,000 | 400 | 86% | 89% | 82% |
| Search 20,000 against flat Monte Carlo 20,000 | 200 | 99.5% | 99% | 100% |
| Search 20,000 against search 2,000 | 200 | 86% | 91.5% | 97.5% |

- Against uniformly random moves, 2,000 iterations per move won every game: 200 games on n=3, m=6 and 100 on n=5, m=12.
- Strength still rises clearly from 2,000 to 20,000 iterations.
- **Exploration constant.** The default 0.35 was chosen from matches between values from 0.05 to 2.0. At 2,000 iterations, 0.2 was about as good (48 to 57% against 0.35) and the other values were weaker. At 20,000 iterations, 0.35 beat 0.1, 0.2, 0.6 and 1.0, except on n=2, m=3, where 0.2 and 0.6 were about level with it. The range from 0.2 to 0.6 was not examined more finely, and boards of radius 6 or more and larger budgets were not tested.
- **Transposition table.** At equal numbers of iterations (2,000 and 20,000) a search with a table scored 47 to 51% against one without, and its iterations mostly ran 1 to 19% slower. It does make proofs cheaper: over sets of radius-2 positions, the total iterations fell by factors of up to 3.7 and the total time by factors of up to 2.9.

## Method

- **Playout and parallel matches.** Each opening of two random moves was played twice with the sides swapped. Each move started a new search without a table, with an array of 2^22 nodes, which ran in batches of 32 iterations until its time was used up. A game ended once a side had locked in more than half of the cells.
- **Threads in the parallel matches.** Each side with 2 threads started them once for every move, one array of 2^22 nodes for a shared tree and two for separate ones. Separate searches stopped as soon as one of them had proven the position. The matches of one board used the same openings for all three pairings.
- **Other matches.** The sides take turns moving first. Every move starts a new search from the current position, with an array of 2^22 nodes and, for a side using a table, 2^20 entries. The move played is the one `hr_mcts_best` returns. A game ends once a side has locked in more than half of the cells. The exploration constant is 0.35 unless stated otherwise.
- **Intervals** are binomial, treating the games as independent.
- **Proofs on radius 2.** Node arrays of 2^27 nodes for `m` = 1 and 2^28 for the two `m` = 2 runs; tables of 2^25 entries; seed 99 for `m` = 1 and 12345 otherwise. With the same seed and playouts, and arrays that do not fill up, the iteration counts repeat exactly. The proofs with sweeping playouts used arrays of 2^26 and 2^27 nodes.
- **Repeated.** All the successful proofs with uniform playouts reported above, and the 20 million random games, were run again on 2026-11-28 with the source of that day. The proofs with `m` = 1 and the one with `m` = 2 and a table gave the same iteration counts again on 2026-11-29.
- The programs that played the matches and timed the proofs are not part of this repository.
