/**
 * @file hexreclaim_parallel.h
 * @brief Random games and tree searches on several threads.
 *
 * This module is optional: it is the only one that starts threads. It needs
 * those of Windows (Vista or later) or of a POSIX system, where it is compiled
 * and linked with `-pthread`. The rest of the library remains plain C99. The
 * tree search needs the math library too (`-lm` with GCC and Clang).
 *
 * Like the rest of the library it has no mutable global state and does no I/O.
 * It allocates no memory itself; the system allocates the threads. Each
 * function starts its threads and waits for them before it returns, and the
 * calling thread does a share of the work. If the system refuses to start a
 * thread, the calling thread does its work instead.
 *
 * The tree search can be parallelized in two ways:
 *
 * - **Tree parallelization**, hr_parallel_tree_run(): the threads work on one
 *   search and grow one tree, using one node array and table. It needs atomic
 *   operations, see hr_mcts_shared_supported().
 * - **Root parallelization**, hr_parallel_run(): independent searches of one
 *   position, each with its own seed, node array and table, run side by side,
 *   and their statistics of the root moves are added up. It needs memory for
 *   every search, but its results can be repeated.
 */
#ifndef HEXRECLAIM_PARALLEL_H
#define HEXRECLAIM_PARALLEL_H

#include "hexreclaim_mcts.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Largest number of threads, and of searches run side by side. */
#define HR_PARALLEL_MAX_THREADS 256

/**
 * @brief Plays many uniformly random games from a position and counts the wins.
 *
 * The games are played as by hr_pos_playout() with ::HR_PLAY_TO_DECIDED. They
 * are dealt out in groups, each with a generator seeded from @p seed and the
 * number of the group, so the result depends on the position, @p count and
 * @p seed only, not on the number of threads or on their timing.
 *
 * @param[in]  board   The board.
 * @param[in]  pos     Starting position.
 * @param[in]  count   Number of games; may be 0.
 * @param[in]  threads Number of threads to use, including the calling one, from
 *                     1 to ::HR_PARALLEL_MAX_THREADS.
 * @param[in]  seed    Seed of the random games.
 * @param[out] wins    Receives the games won by P0 and by P1.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG A pointer is NULL, board and position have different radii
 *                    or @p threads is out of range; @p wins is left unmodified.
 */
hr_status hr_parallel_playouts(const hr_board *board, const hr_pos *pos,
                               uint64_t count, unsigned threads, uint64_t seed,
                               uint64_t wins[2]);

/**
 * @brief Runs one search on several threads, which grow one tree together.
 *
 * The iterations are dealt out to the threads in small groups, which call
 * hr_mcts_run_shared() with generators seeded from that of the search. Before
 * and after the call the search is used like any other, hr_mcts_advance()
 * included. The playout function is called by all the threads at once.
 *
 * With one thread, or if hr_mcts_shared_supported() is `false`, this is
 * hr_mcts_run() on the calling thread. With more, the result depends on the
 * timing of the threads. Stops early once the root is proven.
 *
 * The threads are started anew by every call, which takes tens to hundreds of
 * microseconds, so a call should have thousands of iterations to do. A program
 * that searches in short steps, for instance until a deadline, can instead
 * start its own threads once and call hr_mcts_run_shared() from them.
 *
 * @param search     The search.
 * @param threads    Number of threads to use, including the calling one, from 1
 *                   to ::HR_PARALLEL_MAX_THREADS.
 * @param iterations Number of iterations, of all threads together.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG @p search is NULL or @p threads is out of range; nothing
 *                    is run.
 */
hr_status hr_parallel_tree_run(hr_mcts *search, unsigned threads,
                               uint32_t iterations);

/**
 * @brief Runs several searches of one position, one thread each.
 *
 * Set up every search with hr_mcts_init() and, if wanted, hr_mcts_set_table(),
 * each with its own node array, table and seed. This function then runs
 * hr_mcts_run() on all of them side by side. It can be called repeatedly, and
 * hr_mcts_advance() may be applied to every search between calls.
 *
 * Once one search has proven the position, the others stop soon, since nothing
 * is left to learn. Until that happens each search does the same as it would
 * alone; afterwards the number of iterations of the others depends on timing.
 *
 * @param searches   Array of @p count searches of the same position.
 * @param count      Number of searches, from 1 to ::HR_PARALLEL_MAX_THREADS.
 * @param iterations Number of iterations for each search.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG @p searches is NULL, @p count is out of range, the
 *                    searches are not of the same position or two of them share
 *                    a node array or a table; nothing is run.
 */
hr_status hr_parallel_run(hr_mcts *searches, size_t count,
                          uint32_t iterations);

/**
 * @brief Adds up what several searches know about the moves of their position.
 *
 * The visits and wins of a move are summed, up to `UINT32_MAX`. A move is
 * proven if any search has proven it. The moves are listed by increasing
 * action.
 *
 * @param[in]  searches Searches of the same position, as for hr_parallel_run().
 * @param[in]  count    Number of searches, at least 1.
 * @param[out] out      Buffer for the moves; may be NULL to only count them.
 * @param[in]  cap      Maximum number of moves to write to @p out.
 * @return The total number of moves, which may exceed @p cap.
 */
size_t hr_parallel_moves(const hr_mcts *searches, size_t count,
                         hr_mcts_move *out, size_t cap);

/**
 * @brief Gets the move that several searches recommend together.
 *
 * Chooses among the moves of hr_parallel_moves() as hr_mcts_best() does: a
 * proven win if there is one, otherwise the most visited move among those not
 * proven to lose.
 *
 * @param searches Searches of the same position.
 * @param count    Number of searches, at least 1.
 * @return The recommended move.
 */
hr_mcts_move hr_parallel_best(const hr_mcts *searches, size_t count);

/**
 * @brief Gets the proven winner of the position, if any search knows it.
 *
 * @param searches Searches of the same position.
 * @param count    Number of searches, at least 1.
 * @return The player who wins with best play, or ::HR_NOBODY if not proven.
 */
hr_player hr_parallel_proven(const hr_mcts *searches, size_t count);

#ifdef __cplusplus
}
#endif

#endif /* HEXRECLAIM_PARALLEL_H */
