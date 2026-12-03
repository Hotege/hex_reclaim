# hexreclaim

A C99 library that maintains the state of hex_reclaim games, simulates them, searches for moves and solves the smallest boards. It depends only on the standard library (the tree search also needs the math library, `-lm`), performs no dynamic memory allocation, has no mutable global state and does no I/O. Only the optional parallel module starts threads; it runs on POSIX systems and on Windows.

## Building

```sh
make            # build/libhexreclaim.a, the example programs and the test programs
make test       # run the tests
./build/play 2 3         # command-line game: radius 2, 3 pieces per player; "a" = computer moves
./build/mc 2 3 20000     # Monte Carlo ranking of the first moves, with playout speed
./build/solve 2 3        # winner and score of radius 2 with best play, per first move
```

You can also drop `include/hexreclaim.h` and `src/hexreclaim.c` straight into your own project, and add from the other modules what you need:

| Module | Files (`include/*.h`, `src/*.c`) | Needs |
|---|---|---|
| [Tree search](#tree-search) | `hexreclaim_mcts` | `-lm` |
| [Exhaustive solver](#exhaustive-solver) | `hexreclaim_solve` | – |
| [Parallel search](#parallel-search) | `hexreclaim_parallel`, and the tree search | POSIX threads (`-pthread`) or Windows; `-lm` |

The Makefile builds all of them, so outside Windows it expects POSIX threads.

### Windows

On Windows the parallel module uses the threads of the system (Vista or later), and no thread library is needed.

- **MinGW-w64.** Run `make` as above, in a shell that has the Unix tools it calls, such as that of MSYS2. To build on another system, name the compiler and the archiver, and for the tests a command that runs Windows programs:

  ```sh
  make test CC=x86_64-w64-mingw32-gcc AR=x86_64-w64-mingw32-ar RUN=wine
  ```

- **Microsoft's compiler.** The Makefile is not meant for it. Add the sources you need to your project, or name them in a developer command prompt:

  ```bat
  cl /O2 /Iinclude examples\play.c src\hexreclaim.c src\hexreclaim_mcts.c
  ```

  Threads can share a search on x86 and x64. On ARM, `hr_parallel_tree_run` uses one thread; the other parallel functions use as many as asked.

The Windows code was tested in 64-bit and 32-bit programs built with MinGW-w64 GCC 13 and run under Wine, not on Windows itself. The library has not been built with Microsoft's compiler yet.

### Desktop program

`gui/` holds `hexreclaim_gui`, a Windows program that plays the game in a window. It uses the Win32 API only, so it needs nothing besides the compiler and the system's own libraries (Windows Vista or later). The text of its window is in Chinese.

- **Modes.** A person against the computer, who may move first, second or by chance, or two people at one screen. A new game, with its board radius `n` and pieces `m`, is started from the dialog of the *游戏 → 新对局* menu (Ctrl+N); it also sets how long the computer thinks about a move, from half a second to 30 seconds. The program starts with a game on radius 3 with 4 pieces each.
- **Computer.** The tree search of this library (UCT, random playouts that favor long sweeps, proofs of won and lost positions), with its threads sharing one tree, on a thread of its own so that the window stays responsive. With one processor fewer than the machine has, from three on. It shows what it found out after its move: a win rate, or that it has proven a win or a loss.
- **Moves.** Click an empty cell to place a piece. Click a piece of yours to choose it: its six rays are drawn, each ending in a circle with the number of cells that the sweep would claim. Click a cell of a ray, or its circle, to sweep. A direction that is blocked at the first cell has its circle inside the piece's own cell. A right click or Esc lets go of the piece. Ctrl+Z takes back a move; against the computer, a move and its answer. The cells that the last move changed have a gold outline.

Build it with MinGW-w64 and the Makefile, which makes `build/hexreclaim_gui.exe` when the compiler targets Windows (`make gui`, or as part of `make`), or with CMake, which does so on Windows unless `-DHEXRECLAIM_BUILD_GUI=OFF`:

```sh
make gui CC=x86_64-w64-mingw32-gcc AR=x86_64-w64-mingw32-ar     # cross build
cmake -S . -B build/cmake && cmake --build build/cmake --config Release   # on Windows
```

The manifest `gui/hexreclaim_gui.manifest` turns on visual styles and sharp drawing on high-dpi screens. With MinGW-w64, `windres` embeds it through `gui/hexreclaim_gui.rc`. With Microsoft's toolchain the linker makes a manifest of its own, so the resource file must not be used (it would give error CVT1100, duplicate resource): CMake gives the manifest file to the linker, which merges it, and in a Visual Studio project of your own you add `hexreclaim_gui.manifest` to the inputs of the manifest tool. The source must be read as UTF-8, which the CMake file asks Microsoft's compiler for with `/utf-8`; in a project of your own, add that option. Without the manifest the program still runs: it asks the system for high-dpi awareness itself.

What the program does besides drawing and handling events is in `gui/hrgui_core.c`, which does not depend on Windows: the geometry of the board on the screen, the translation of clicks into moves, the rules of undo, and the cells that a move changed. `tests/test_gui_core.c` tests it on every system. The window itself has been compiled with MinGW-w64 GCC 13 without warnings under `-Wall -Wextra -Wpedantic` and linked, but not run: neither Windows nor a working Wine was available. With Microsoft's compiler (Visual Studio, x64) its code compiles; the build was first reported to stop at the manifest, which is fixed as described above, and has not been run.

### Larger boards

As built above, the library handles boards of radius up to 8 and up to 255 pieces per player. The limit is the macro `HR_MAX_RADIUS`, which may be set to any integer from 8 to 55 when the library is compiled; with more than 8, a player may have up to 65535 pieces.

```sh
make MAX_RADIUS=20                  # everything goes to build/r20
./build/r20/play 20 300             # radius 20, 300 pieces per player
cmake -S . -B build/cmake -DHEXRECLAIM_MAX_RADIUS=20
```

With Microsoft's compiler, add `/DHR_MAX_RADIUS=20`.

- **One value everywhere.** Compile the library and every file that includes its headers with the same value, as the Makefile and CMake do. If they differ, a program that initializes a board or a game fails to link.
- **Size.** Every object is as large as the largest board needs, whatever radius is in use, so pick the smallest value that will do:

  | `HR_MAX_RADIUS` | 8 (default) | 20 | 55 |
  |---|---|---|---|
  | Cells of the largest board | 217 | 1261 | 9241 |
  | `hr_pos` | 168 bytes | 816 bytes | 5.8 KB |
  | `hr_board` | 1.8 KB | 18 KB | 130 KB |
  | `hr_game` | 3.2 KB | 26 KB | 191 KB |
  | Node of a search tree | 16 bytes | 20 bytes | 20 bytes |

- **Speed.** On small boards, a build for larger ones does the same, move for move, at about the same speed: on radius 2, 5 and 8 on a 2-core cloud machine, random games and searches with limits of 20 and 55 differed from the default build by less than its timings vary, except that searches on radius 2 were up to about 25% slower.
- **Stack.** With a larger value, running a search takes about 200 KB of stack and `hr_mcts_advance` about 300 KB.
- **Search.** A large board has many moves, 1261 at the start with radius 20, and each random game on it is long. The same number of iterations, or the same time, therefore achieves far less than on a small board.
- The exhaustive solver is limited to radius 2 either way.

## Two layers

| Type | What it is | Use it for |
|---|---|---|
| `hr_game` | Board, position and move history (about 3 KB) | Playing, recording, replaying, undoing |
| `hr_board` + `hr_pos` | Fixed geometry of one radius, and a 168-byte position without history | Simulation and tree search |

`hr_game` is built on the other two, so the rules are implemented once. The sizes here and below are those of a build with the default limit, see [Larger boards](#larger-boards).

## Playing a game

```c
#include <stdio.h>
#include "hexreclaim.h"

int main(void)
{
    hr_game g;
    if (hr_init(&g, 2, 3) != HR_OK)        /* radius n=2, m=3 pieces per player */
        return 1;

    hr_apply(&g, hr_place(-2, 0));         /* P0 places a piece */
    hr_apply(&g, hr_place(1, 0));          /* P1 places a piece */

    hr_status s = hr_apply(&g, hr_sweep(-2, 0, HR_E));  /* P0 sweeps east */
    if (s != HR_OK)
        printf("%s\n", hr_status_str(s));

    printf("P0 has claimed %d cells\n", hr_claimed(&g, HR_P0));   /* 3 */
    hr_undo(&g);                            /* undo the sweep */
    return 0;
}
```

## Simulation

```c
#include <stdio.h>
#include "hexreclaim.h"

int main(void)
{
    hr_game g;
    if (hr_init(&g, 3, 3) != HR_OK)
        return 1;

    const hr_board *board = hr_game_board(&g); /* only read: shareable */
    hr_pos root = *hr_game_position(&g);       /* a plain value */
    hr_rng rng;
    hr_rng_seed(&rng, 1);                      /* one generator per thread */

    int wins = 0;
    for (int i = 0; i < 10000; i++) {
        hr_pos p = root;                       /* copying starts a new playout */
        wins += hr_pos_playout(board, &p, &rng, HR_PLAY_TO_DECIDED) == HR_P0;
    }
    printf("P0 wins %d of 10000 random games\n", wins);

    /* Expand a search node, then play one of the actions in the real game. */
    hr_action actions[HR_MAX_MOVES];
    size_t count = hr_pos_actions(board, &root, actions, HR_MAX_MOVES);
    if (count > 0)
        hr_apply(&g, hr_action_decode(board, actions[0]));
    return 0;
}
```

Without a game, set up the two objects directly with `hr_board_init` and `hr_pos_init`.

- **Cells and actions.** Cells are numbered by increasing `r`, then `q`. An `hr_action` is a `uint16_t` holding `cell * 7 + k` (`k` = 0 places, `1 + dir` sweeps); every action is below `HR_ACTION_LIMIT`. `hr_action_encode` and `hr_action_decode` convert to and from `hr_move`.
- **Playout policy.** `hr_pos_random_action` and `hr_pos_playout` make every legal move equally likely. `hr_pos_sweeping_action` and `hr_pos_sweeping_playout` favor long sweeps: every sweep takes the longest direction of its piece, and in 1 move of 5 a random piece is swept at once if that claims anything. The header gives the exact rule. The tree search uses the latter.
- **Waiting moves.** Sweeps of one piece that are blocked at the first cell have the same result. `hr_pos_actions` lists one of them, so a search tree gets no duplicate children, and `hr_pos_random_action` reports that same one.
- **Stopping early.** `HR_PLAY_TO_DECIDED` stops once a player has locked in more than half of the cells. Use `HR_PLAY_TO_END` if the final scores matter.
- **Transpositions.** A position holds no history and no padding, so positions reached by different move orders are equal byte for byte. `hr_pos_hash` computes a 64-bit hash of a position for transposition tables.
- **Custom policies.** Callers may read the fields of `hr_board` and `hr_pos` (`neighbor`, the cell sets, the counters) together with `hr_set_has` and `hr_pos_ray_length`.
- **No undo.** Keep a copy of the position instead.

## Tree search

`hexreclaim_mcts.h` provides a Monte Carlo tree search: UCT with random playouts that favor long sweeps. A position whose winner is certain is marked as proven, and proofs are propagated towards the root (MCTS-Solver), so small boards and endgames can be solved exactly. [RESULTS.md](RESULTS.md) records what has been found out about the game so far.

```c
#include <stdio.h>
#include "hexreclaim_mcts.h"

#define NODES (1u << 20)                       /* 16 MiB */
#define ENTRIES (NODES / 4)                    /* 4 MiB */

int main(void)
{
    static hr_mcts_node nodes[NODES];          /* the tree, owned by the caller */
    static hr_mcts_entry table[ENTRIES];       /* transposition table, optional */
    static hr_mcts search;
    hr_game g;
    if (hr_init(&g, 3, 3) != HR_OK)
        return 1;

    const hr_board *board = hr_game_board(&g);
    if (hr_mcts_init(&search, board, hr_game_position(&g), nodes, NODES,
                     1 /* seed */) != HR_OK ||
        hr_mcts_set_table(&search, table, ENTRIES) != HR_OK)
        return 1;
    hr_mcts_run(&search, 20000);               /* iterations */

    hr_mcts_move best = hr_mcts_best(&search);
    printf("win rate %.2f over %u visits\n",
           (double)best.wins / best.visits, (unsigned)best.visits);
    hr_apply(&g, hr_action_decode(board, best.action));
    return 0;
}
```

- **Memory.** The tree lives in the node array given to `hr_mcts_init`, 16 bytes per node (20 in a build for larger boards). Expanding a node adds one child per distinct action; searching from the start of a game with radius 2 to 5 takes about 3 to 15 nodes per iteration. When the array is full, the search goes on without growing the tree. `HR_MCTS_MIN_NODES` is large enough for any position, but a useful search wants far more.
- **Transposition table.** Different move orders often reach the same position. `hr_mcts_set_table`, called before the first iteration, lets all of them share the position's children, so that what is learned and proven about its moves serves every path to it. One 16-byte entry for every four nodes is plenty, and clearing the table takes time in proportion to its size. See below for what to expect.
- **Time limits.** `hr_mcts_run` may be called repeatedly: run small batches and check the clock in between.
- **Proven results.** `hr_mcts_proven` returns the winner with best play once it is known, and the search then stops. The `proven` field of `hr_mcts_move` says the same about a single move.
- **All moves.** `hr_mcts_moves` reports visits and wins of every distinct move of the searched position, and `hr_mcts_move_at` one of them at a time.
- **Threads.** `hr_mcts_run` uses one thread. [Parallel search](#parallel-search) puts several to work, on one tree or on separate ones.
- **After a move.** `hr_mcts_advance` makes a move in the searched position and keeps the part of the tree below it, with its statistics and proofs; the other nodes become free again. Call it for every move made, of either side. It works within the node array and the table, and uses up to about 100 KB of stack (300 KB in a build for larger boards). Starting over with `hr_mcts_init` is always possible too.
- **Playouts.** The search judges positions with `hr_pos_sweeping_playout`. Set the field `playout` after initialization to use `hr_pos_playout` instead, or a function of your own with the same signature, for example to try another policy.
- **Tuning.** The field `exploration` (default `HR_MCTS_EXPLORATION`, 0.35) may be changed after initialization.

Sweeping playouts are the default because of matches at equal time per move against searches with uniformly random ones: with 25 ms per move they won 62% on radius 4, 89% on radius 5 and 97% on radius 6, and about half on radius 2 and 3. See [RESULTS.md](RESULTS.md#playouts).

What the table brought in measurements with one thread and uniformly random playouts:

- **Proofs get cheaper**, the more so the harder they are. Over sets of radius-2 positions, the total iterations needed to prove them fell by factors of up to 3.7 and the total time by factors of up to 2.9; easy positions gained little or nothing in time.
- **Playing strength** at equal numbers of iterations (2000 and 20000, radius 2 to 4) did not change measurably.
- **Iterations** were up to about 20% slower.

## Parallel search

`hexreclaim_parallel.h` runs random games and tree searches on several threads, those of POSIX or of Windows. Each function starts its threads, takes part with the calling thread and returns when all of them are done.

- **Random games.** `hr_parallel_playouts` plays a number of uniformly random games from a position and counts the wins. The result depends on the position, the number of games and the seed, not on the number of threads.
- **Tree search.** Several threads can all work on one tree, or each on a search of its own. `hr_parallel_tree_run` is told the number of iterations of all threads together, `hr_parallel_run` the number for each search. Both stop early once the position is proven.

| | One tree (tree parallelization) | Separate trees (root parallelization) |
|---|---|---|
| Run with | `hr_parallel_tree_run` on one search | `hr_parallel_run` on several searches |
| Memory | one node array and table | a node array and table for each search |
| Read the result with | `hr_mcts_best`, `hr_mcts_moves` | `hr_parallel_best`, `hr_parallel_moves`, which add up the searches |
| Same result every time | no, it depends on the timing | yes, until a search proves the position |
| Atomic operations | needed, otherwise one thread does the work | not needed |
| Iterations on 2 cores, against 1 thread | 1.4 to 1.9 times | 1.8 to 2.0 times |
| Games won against 1 thread, 10 ms per move | 58% | 58% |
| Games won against the other, 10 ms per move | 54% | 46% |

```c
#include <stdio.h>
#include "hexreclaim_parallel.h"

#define THREADS 4
#define NODES (1u << 22)                       /* 64 MiB, for all threads */

int main(void)
{
    static hr_mcts_node nodes[NODES];
    static hr_mcts search;
    hr_game g;
    if (hr_init(&g, 3, 3) != HR_OK)
        return 1;

    const hr_board *board = hr_game_board(&g);
    if (hr_mcts_init(&search, board, hr_game_position(&g), nodes, NODES,
                     1 /* seed */) != HR_OK ||
        hr_parallel_tree_run(&search, THREADS, 80000 /* in total */) != HR_OK)
        return 1;

    hr_mcts_move best = hr_mcts_best(&search);
    printf("win rate %.2f over %u visits\n",
           (double)best.wins / best.visits, (unsigned)best.visits);
    hr_apply(&g, hr_action_decode(board, best.action));
    return 0;
}
```

- **Sharing a tree.** A search is shared only while it runs: before and after, it is an ordinary one, so a transposition table, `hr_mcts_advance` and a playout function of your own work as usual. The playout function is then called by all the threads at once. Each iteration counts as a lost visit until its result is known (virtual loss), which steers the threads to different moves. With one thread the result is that of `hr_mcts_run`.
- **Threads of your own.** `hr_parallel_tree_run` starts its threads anew at every call, so give it thousands of iterations at a time. To search until a deadline, start your threads once and let each call `hr_mcts_run_shared` in small batches, with a generator of its own, while watching the clock. No other function may use the search meanwhile.
- **Atomic operations.** C99 has none. Sharing a tree uses the builtins of GCC and compatible compilers, or the intrinsics of Microsoft's compiler on x86 and x64; `hr_mcts_shared_supported` tells whether the build has them.
- **Separate trees.** Give each search its own memory and seed. To keep the trees after a move, call `hr_mcts_advance` on every search.

```c
for (int i = 0; i < THREADS; i++)
    hr_mcts_init(&searches[i], board, pos, nodes[i], NODES, 1 + i);
hr_parallel_run(searches, THREADS, 20000 /* each */);
hr_mcts_move best = hr_parallel_best(searches, THREADS);
```

On a machine with 2 cores, 2 threads ran random games about twice as fast as 1. Search iterations gain a little less on one tree, where the threads write to the same nodes. In strength, both ways won 58% of 1080 games against a single thread with 10 ms per move, from about half on radius 3 to 71 to 76% on radius 6. Against each other, the shared tree won 54 ± 3%; with 40 ms per move, 53 ± 4%, which is too close to half to tell (see [RESULTS.md](RESULTS.md#parallel-search)). More than 2 threads were not measured.

## Exhaustive solver

`hexreclaim_solve.h` determines who wins a position of radius 1 or 2 with best play, and by how many cells. It searches the whole game with alpha-beta pruning and a transposition table that stores exact positions, merging those that are rotations or reflections of each other.

```c
#include <stdio.h>
#include "hexreclaim_solve.h"

#define ENTRIES (1u << 22)                     /* 32 MiB */

int main(void)
{
    static hr_solver_entry table[ENTRIES];     /* owned by the caller */
    static hr_solver solver;
    hr_board board;
    hr_pos start;
    if (hr_board_init(&board, 2) != HR_OK ||
        hr_pos_init(&start, &board, 3) != HR_OK ||
        hr_solver_init(&solver, &board, table, ENTRIES) != HR_OK)
        return 1;

    int difference;                     /* cells of P0 minus those of P1 */
    hr_action best;
    if (hr_solver_score(&solver, &start, &difference, &best) != HR_OK)
        return 1;
    printf("with best play: %+d\n", difference);      /* +1 */
    return 0;
}
```

- **Time.** The empty board of radius 2 takes under 2 seconds for any number of pieces on one thread of a 2-core cloud Xeon, with a table of 2^24 entries (128 MiB). Radius 1 is immediate. A smaller table costs time, not correctness.
- **Winner or score.** `hr_solver_winner` only decides who wins, which is faster.
- **Limit.** Set the field `limit` to give up after that many positions: the call returns `HR_ERR_LIMIT`, and a later call goes on from what the table has learned.

## Coordinates and directions

Cells use axial coordinates `(q, r)`, with the center at `(0, 0)`. Cells on the board satisfy `|q|, |r|, |q+r| <= n`.

```
        NW (0,-1)    NE (+1,-1)
     W (-1,0)    (q,r)    E (+1,0)
        SW (-1,+1)   SE (0,+1)
```

Iterating over the whole board:

```c
int n = hr_radius(&g);
for (int r = -n; r <= n; r++)
    for (int q = -n; q <= n; q++) {
        hr_coord c = {q, r};
        if (hr_on_board(&g, c)) {
            hr_cell cell = hr_cell_at(&g, c);
            /* ... */
        }
    }
```

## API overview

| Purpose | Functions |
|---|---|
| New game | `hr_init` |
| Board | `hr_radius` `hr_cell_count` `hr_on_board` `hr_cell_at` `hr_cell_owner` `hr_empty_count` |
| Game status | `hr_to_move` `hr_is_over` `hr_winner` `hr_pieces_per_player` |
| Per-player data | `hr_in_hand` `hr_pieces_on_board` `hr_claimed` `hr_score` |
| Moves | `hr_place` / `hr_sweep` (constructors), `hr_check` `hr_apply` `hr_undo` |
| Analysis | `hr_legal_moves` `hr_ray_length` `hr_step` |
| History | `hr_ply` `hr_history_move` |
| Board and position | `hr_board_init` `hr_pos_init` `hr_game_board` `hr_game_position` `hr_board_index` |
| Position queries | `hr_pos_to_move` `hr_pos_is_over` `hr_pos_score` `hr_pos_decided` `hr_pos_cell` `hr_pos_ray_length` `hr_pos_hash` `hr_set_has` |
| Actions | `hr_action_place` `hr_action_sweep` `hr_action_cell` `hr_action_type` `hr_action_dir` `hr_action_encode` `hr_action_decode` |
| Simulation | `hr_pos_apply` `hr_pos_actions` `hr_pos_random_action` `hr_pos_playout` `hr_pos_sweeping_action` `hr_pos_sweeping_playout` |
| Random numbers | `hr_rng_seed` `hr_rng_next` `hr_rng_below` |
| Tree search | `hr_mcts_init` `hr_mcts_set_table` `hr_mcts_run` `hr_mcts_run_shared` `hr_mcts_shared_supported` `hr_mcts_advance` `hr_mcts_best` `hr_mcts_moves` `hr_mcts_move_at` `hr_mcts_iterations` `hr_mcts_proven` |
| Parallel | `hr_parallel_playouts` `hr_parallel_tree_run` `hr_parallel_run` `hr_parallel_best` `hr_parallel_moves` `hr_parallel_proven` |
| Solver | `hr_solver_init` `hr_solver_winner` `hr_solver_score` |
| Errors | `hr_status_str` |

See the comments in the headers under `include/` for the detailed contracts.

## Implementation conventions

The rules follow the design document (2026-11-26 version). The following are choices made at the library level:

- `n` and `m` have not been decided yet, so both are runtime parameters: `1 <= n <= HR_MAX_RADIUS` and `1 <= m <= HR_MAX_PIECES`, by default 8 and 255 (see [Larger boards](#larger-boards)).
- `HR_P0` always moves first. The caller decides who plays as P0.
- When the game ends, cells holding a piece still read as `HR_PIECE_*`; they count toward the piece owner's score.
- `hr_score` = claimed cells + pieces on the board. During the game it is a lower bound on that player's final score; once the game is over it is the final score.
- Even if one player has locked in more than half of the cells, the game continues until no empty cell remains. Only `HR_PLAY_TO_DECIDED` playouts stop there.
- When one piece is blocked in several directions, each of those directions is a legal move, and `hr_legal_moves` lists them separately.
- Cell sets are bit sets of 64-bit words, four with the default limit. Boards of radius 4 or less (up to 61 cells) use only the first word and simulate fastest.
- GCC and Clang builtins are used where available, and so are the atomic intrinsics of Microsoft's compiler; define `HR_NO_BUILTINS` to build with portable C only. Threads then cannot share a search.

## Thread safety

Separate `hr_game` and `hr_pos` objects are independent of each other, and any number of threads may share one `hr_board`. Give each thread its own positions and its own `hr_rng` with its own seed, each search its own node array and table, and each solver its own table. If multiple threads modify the same object, you must do your own locking; the [parallel module](#parallel-search) does so for what it offers. The one function that several threads may call on the same object is `hr_mcts_run_shared`.

## Tests

- `tests/test_hexreclaim.c` contains test cases for each rule, plus differential testing over 4152 random games with radius 1–8: every move is compared against a separately written naive model, and after each game ends, replay and step-by-step undo are checked. In a build for larger boards, the tests also play and search some of those, checking the largest ones less often than after every move.
- `tests/test_sim.c` tests the simulation layer: the cell sets stay consistent, actions lead to exactly the positions the legal moves lead to, sampled moves of both policies follow the documented distributions, playouts agree with move-by-move play in both stopping modes, and the position hash spreads well and separates the positions of many random games.
- `tests/test_mcts.c` tests the tree search: visit counts, win counts and proofs are consistent throughout the tree; proven results agree with an exhaustive solver on the radius-1 board and on radius-2 endgames; with a transposition table only equal positions share children; searches are reproducible and play out games as told; after a move, exactly the part of the tree below the new position survives; one thread sharing a search grows the same tree as `hr_mcts_run`; and the search beats random play.
- `tests/test_solve.c` tests the exhaustive solver against a plain search of every line, on all of radius 1 and on radius-2 endgames, and checks its results against each other, under symmetry and against the tree search. It runs for about a minute.
- `tests/test_gui_core.c` tests the part of the [desktop program](#desktop-program) that does not depend on Windows: cells fit their rectangle and every pixel inside a cell leads back to it; every legal move of random games on radius 1–8 is made by the clicks that the program draws for it, and no other click makes a move; undo returns to where a person is to move, to the position that the moves lead to; the cells that each move changed are those of a replay; and whole games are played with the computer's side taken from the tree search.
- `tests/test_parallel.c` tests that random games give the same counts with any number of threads, that searches run side by side do what they do alone, that their statistics add up, and that their proofs agree with the solver. Trees that several threads grow are checked for consistency after every run and move, and their proofs against the solver. It is meant to be run under ThreadSanitizer as well.
