/**
 * @file hexreclaim_mcts.h
 * @brief Monte Carlo tree search for hex_reclaim.
 *
 * UCT search. Positions are judged by random playouts that favor long sweeps,
 * see hr_pos_sweeping_playout(), or by playouts of the caller's choice. A
 * position whose winner is certain is marked as proven, and proofs are
 * propagated towards the root (MCTS-Solver): a position is won if one move is
 * proven to win, and lost if all moves are proven to lose. Given enough
 * iterations and nodes, small boards and endgames are therefore solved exactly.
 *
 * Like the rest of the library this module performs no dynamic memory
 * allocation, has no mutable global state and does no I/O: the caller provides
 * the memory of the search tree. Unlike the core it needs the C math library
 * (`-lm`).
 *
 * A search is an ::hr_mcts object plus an array of ::hr_mcts_node and,
 * optionally, a transposition table, see hr_mcts_set_table(). Searches are
 * independent of each other, so every thread can run its own with its own seed.
 * Several threads can also work on one search and grow one tree together, see
 * hr_mcts_run_shared(). hexreclaim_parallel.h does both; this module starts no
 * threads itself.
 *
 * After a move, hr_mcts_advance() turns a search into a search of the new
 * position and keeps what it already knows about it.
 */
#ifndef HEXRECLAIM_MCTS_H
#define HEXRECLAIM_MCTS_H

#include "hexreclaim.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Default exploration constant of a search.
 *
 * Chosen by playing searches with different constants against each other on
 * boards of radius 2 to 5.
 */
#define HR_MCTS_EXPLORATION 0.35

/** @brief A node array of at least this size is accepted for every position. */
#define HR_MCTS_MIN_NODES (HR_MAX_MOVES + 1)

/**
 * @brief One node of a search tree.
 *
 * Public only so that callers can allocate nodes; the fields are for internal
 * use by the library.
 */
typedef struct {
    uint32_t visits;      /**< Iterations that passed through the node. */
    uint32_t wins;        /**< Those won by the player who moved into it. */
    uint32_t first_child; /**< Index of the first child. */
    uint32_t info;        /**< The rest, in the parts listed below. */
#if HR_MAX_RADIUS != 8
    uint32_t action;      /**< Action leading to the node. */
#endif
} hr_mcts_node;

/**
 * @name Parts of hr_mcts_node::info
 *
 * For internal use, like the members of a node. They share one word so that
 * threads of a shared search can read and change them as one. If
 * ::HR_MAX_RADIUS is larger than 8, the counts and actions are too wide for
 * that: the action then has a member of its own, which makes a node 20 bytes
 * instead of 16.
 * @{
 */
#if HR_MAX_RADIUS == 8
/** @brief Bits 0 to 10: number of children; 0 if not expanded. */
#define HR_MCTS_INFO_CHILDREN 0x000007FFu
/** @brief Bits 11 and 12: 0, or 1 + the player proven to win. */
#define HR_MCTS_INFO_PROVEN_SHIFT 11
/** @brief Bit 13: a thread is giving the node its children. */
#define HR_MCTS_INFO_BUSY 0x00002000u
/** @brief Bits 16 to 26: action leading to the node. */
#define HR_MCTS_INFO_ACTION_SHIFT 16
/** @brief The bits that hold the action. */
#define HR_MCTS_INFO_ACTION (0x7FFu << HR_MCTS_INFO_ACTION_SHIFT)
#else
/** @brief Bits 0 to 15: number of children; 0 if not expanded. */
#define HR_MCTS_INFO_CHILDREN 0x0000FFFFu
/** @brief Bits 16 and 17: 0, or 1 + the player proven to win. */
#define HR_MCTS_INFO_PROVEN_SHIFT 16
/** @brief Bit 18: a thread is giving the node its children. */
#define HR_MCTS_INFO_BUSY 0x00040000u
/** @brief No bits hold the action: it is hr_mcts_node::action. */
#define HR_MCTS_INFO_ACTION 0u
#endif
/** @brief Bits 28 to 31: used by hr_mcts_advance(); else 0. */
#define HR_MCTS_INFO_MARKS 0xF0000000u

/** @brief Gets the number of children from hr_mcts_node::info. */
static inline unsigned hr_mcts_info_children(uint32_t info)
{
    return info & HR_MCTS_INFO_CHILDREN;
}

/** @brief Gets 0, or 1 + the proven winner, from hr_mcts_node::info. */
static inline unsigned hr_mcts_info_proven(uint32_t info)
{
    return (info >> HR_MCTS_INFO_PROVEN_SHIFT) & 3u;
}

#if HR_MAX_RADIUS == 8
/** @brief Gets the action from hr_mcts_node::info. */
static inline hr_action hr_mcts_info_action(uint32_t info)
{
    return (hr_action)((info & HR_MCTS_INFO_ACTION) >>
                       HR_MCTS_INFO_ACTION_SHIFT);
}
#endif

/** @brief Gets the action that leads to a node. */
static inline hr_action hr_mcts_node_action(const hr_mcts_node *node)
{
#if HR_MAX_RADIUS == 8
    return hr_mcts_info_action(node->info);
#else
    return (hr_action)node->action;
#endif
}
/** @} */

/**
 * @brief One slot of a transposition table.
 *
 * Public only so that callers can allocate tables; the fields are for internal
 * use by the library.
 */
typedef struct {
    uint64_t key;         /**< Hash of an expanded position. */
    uint32_t first_child; /**< Index of its first child; 0 for a free slot. */
    uint32_t children;    /**< Number of its children. */
} hr_mcts_entry;

/**
 * @brief State of one search.
 *
 * Initialize it with hr_mcts_init(). Apart from @ref exploration and
 * @ref playout, the fields are for internal use only.
 */
typedef struct {
    hr_board board;      /**< Copy of the board. */
    hr_pos root;         /**< Position being searched. */
    hr_mcts_node *nodes; /**< Node array of the caller; node 0 is the root. */
    uint32_t capacity;   /**< Size of the node array. */
    uint32_t used;       /**< Number of nodes in use. */
    hr_mcts_entry *table; /**< Transposition table of the caller, or NULL. */
    uint32_t table_size;  /**< Size of the table; 0 without one. */
    hr_rng rng;          /**< Generator for expansion and playouts. */
    /**
     * Weight of the exploration term of UCB1, at least 0. Larger values
     * spread the iterations over more moves. May be changed between runs.
     */
    double exploration;
    /**
     * Plays out the games by which positions are judged. hr_mcts_init() sets
     * hr_pos_sweeping_playout(); it may be changed between runs, to
     * hr_pos_playout() or to a function of your own. The search calls it with
     * ::HR_PLAY_TO_DECIDED on a copy of a position whose winner is open, with
     * its own generator, and needs ::HR_P0 or ::HR_P1 back. Searches that run
     * in different threads call it from those threads, and the threads of a
     * shared search call it at the same time.
     */
    hr_playout_fn playout;
} hr_mcts;

/** @brief What a search knows about one move of the root position. */
typedef struct {
    hr_action action; /**< The move. */
    uint32_t visits;  /**< Iterations that started with it. */
    uint32_t wins;    /**< Those won by the player to move at the root. */
    hr_player proven; /**< Proven winner after the move, or ::HR_NOBODY. */
} hr_mcts_move;

/**
 * @brief Starts a search of a position.
 *
 * The board and the position are copied; the node array is used by reference
 * and must stay valid as long as the search is. Searching the same position
 * with the same seed, capacity, exploration constant, playout function and
 * number of iterations gives the same result.
 *
 * Expanding a node adds one node for each distinct action of its position, so
 * on average the tree grows by a few to some tens of nodes per iteration. When
 * the array is full, the search goes on without growing the tree further.
 *
 * @param[out] search   Object to initialize.
 * @param[in]  board    The board.
 * @param[in]  pos      Position to search, with a game in progress.
 * @param[in]  nodes    Node array; its contents are overwritten.
 * @param[in]  capacity Number of nodes in the array; at least one more than the
 *                      number of distinct actions of @p pos, which
 *                      ::HR_MCTS_MIN_NODES always satisfies.
 * @param[in]  seed     Seed of the random generator.
 * @retval HR_OK            Success.
 * @retval HR_ERR_ARG       A pointer is NULL, board and position have different
 *                          radii, or the array is too small; @p *search is left
 *                          unmodified.
 * @retval HR_ERR_GAME_OVER The game has already ended; @p *search is left
 *                          unmodified.
 */
hr_status hr_mcts_init(hr_mcts *search, const hr_board *board,
                       const hr_pos *pos, hr_mcts_node *nodes, size_t capacity,
                       uint64_t seed);

/**
 * @brief Gives a search a transposition table.
 *
 * Different move orders often lead to the same position. Without a table, the
 * search treats each occurrence separately. With one, it recognizes the
 * position by hr_pos_hash() and lets all occurrences share their children: what
 * is learned about the moves from a position, including proofs, serves every
 * way of reaching it, and the subtree is stored only once. The statistics of
 * the moves that lead to the position remain separate.
 *
 * Call this after hr_mcts_init() and before the first iteration. The table is
 * cleared and then used by reference, like the node array. Each expanded
 * position takes one entry, so one entry for every four nodes is plenty. A
 * position that finds no free slot is searched without being shared.
 *
 * Two positions with the same hash would be taken for one, which is very
 * unlikely, see hr_pos_hash(). It could distort the results but cannot make the
 * search access memory out of bounds.
 *
 * @param search   The search.
 * @param table    Table of @p capacity entries; its contents are overwritten.
 * @param capacity Number of entries, at least 1. Any number works.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG A pointer is NULL, @p capacity is 0 or iterations have
 *                    already been run; the search and the table are left
 *                    unmodified.
 */
hr_status hr_mcts_set_table(hr_mcts *search, hr_mcts_entry *table,
                            size_t capacity);

/**
 * @brief Makes a move in the searched position and keeps what is known of it.
 *
 * The position after the move becomes the position searched. The part of the
 * tree below it, with its statistics and proofs, is moved to the front of the
 * node array; the rest is discarded, which frees its nodes for further growth.
 * Call this for every move of a game, those of the opponent too, instead of
 * initializing a new search.
 *
 * The new position keeps the iterations that passed through it, so
 * hr_mcts_iterations() does not start from 0 again; there are none if no
 * iteration reached it. Its winner may already be proven.
 *
 * The call takes time in proportion to the number of nodes in use and, with a
 * transposition table, to the size of the table, which is rebuilt. It needs up
 * to about 100 KB of stack, or about 300 KB if ::HR_MAX_RADIUS is larger than
 * 8. Positions deeper in the tree than that stack allows, which only large
 * boards have, are not entered into the table again. The exploration constant
 * and the random generator are not changed.
 *
 * @param search The search.
 * @param action A move of the player to move in the searched position.
 * @retval HR_OK            Success.
 * @retval HR_ERR_ARG       @p search is NULL, or the node array is too small
 *                          for the new position, which ::HR_MCTS_MIN_NODES
 *                          rules out.
 * @retval HR_ERR_GAME_OVER The move ends the game.
 * @return Otherwise the error of hr_pos_apply() for an illegal move. After any
 *         error the search is unchanged.
 */
hr_status hr_mcts_advance(hr_mcts *search, hr_action action);

/**
 * @brief Runs iterations of a search.
 *
 * Stops early once the root is proven, because nothing more can be learned. Can
 * be called repeatedly, for example in small batches while watching a clock.
 *
 * @param search     The search.
 * @param iterations Number of iterations to run.
 * @return The number of iterations run.
 */
uint32_t hr_mcts_run(hr_mcts *search, uint32_t iterations);

/**
 * @brief Tells whether threads can share a search on this build.
 *
 * This needs atomic operations, which C99 does not have. The library uses those
 * of GCC, Clang and compilers compatible with them, or the intrinsics of
 * Microsoft's compiler on x86 and x64, unless it is built with
 * `HR_NO_BUILTINS`.
 *
 * @return `true` if hr_mcts_run_shared() runs iterations.
 */
bool hr_mcts_shared_supported(void);

/**
 * @brief Runs iterations of a search that other threads run at the same time.
 *
 * Several threads may call this function on one search at once; they grow one
 * tree and use what the others find. Each thread needs a generator of its own,
 * which is used instead of that of the search. While any of these calls is
 * running, no other function of the library may use the search; when all have
 * returned, the search is as usable as after hr_mcts_run(). The playout
 * function is called by all the threads.
 *
 * An iteration counts as a visit as soon as it enters a node, before its result
 * is known. To the other threads it looks like a loss until then (a virtual
 * loss), which steers them to other moves. The threads only wait for each other
 * in the atomic operations themselves: a thread that reaches a node which
 * another is just expanding plays out its game from there.
 *
 * Stops early once the root is proven. With one thread the result is that of
 * hr_mcts_run() with the same generator; with several it depends on their
 * timing.
 *
 * hr_parallel_tree_run() of hexreclaim_parallel.h calls this function from a
 * number of threads. Call it directly to use threads of your own, for instance
 * ones that search until a deadline.
 *
 * @param search     The search.
 * @param rng        Generator of the calling thread.
 * @param iterations Number of iterations for the calling thread to run.
 * @return The number of iterations the call ran; always 0 if
 *         hr_mcts_shared_supported() is `false`.
 */
uint32_t hr_mcts_run_shared(hr_mcts *search, hr_rng *rng,
                            uint32_t iterations);

/**
 * @brief Gets the move the search recommends.
 *
 * A proven win if there is one; otherwise the most visited move among those not
 * proven to lose. If every move is proven to lose, the most visited one.
 *
 * If the winner of the root position is already certain (see hr_pos_decided()),
 * no iterations are run and an arbitrary legal move is returned. The same holds
 * before the first iteration.
 *
 * @param search The search.
 * @return The recommended move.
 */
hr_mcts_move hr_mcts_best(const hr_mcts *search);

/**
 * @brief Gets the statistics of all moves of the root position.
 *
 * These are the distinct actions of hr_pos_actions(), in no particular order.
 *
 * @param[in]  search The search.
 * @param[out] out    Buffer for the moves; may be NULL to only count them.
 * @param[in]  cap    Maximum number of moves to write to @p out.
 * @return The total number of moves, which may exceed @p cap.
 */
size_t hr_mcts_moves(const hr_mcts *search, hr_mcts_move *out, size_t cap);

/**
 * @brief Gets the statistics of one move of the root position.
 *
 * Reads the moves of hr_mcts_moves(), in the same order, one at a time, without
 * a buffer for all of them.
 *
 * @param search The search.
 * @param index  Which move; less than the number that hr_mcts_moves() returns.
 *               It is not checked.
 * @return The statistics of the move.
 */
hr_mcts_move hr_mcts_move_at(const hr_mcts *search, size_t index);

/**
 * @brief Gets the number of iterations that went through the searched position.
 *
 * Without hr_mcts_advance() these are the iterations run so far.
 *
 * @param search The search.
 * @return The number of iterations.
 */
uint32_t hr_mcts_iterations(const hr_mcts *search);

/**
 * @brief Gets the proven winner of the root position.
 *
 * @param search The search.
 * @return The player who wins with best play, or ::HR_NOBODY if not proven.
 */
hr_player hr_mcts_proven(const hr_mcts *search);

#ifdef __cplusplus
}
#endif

#endif /* HEXRECLAIM_MCTS_H */
