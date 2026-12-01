/**
 * @file hexreclaim_solve.h
 * @brief Exhaustive solver for boards of radius 1 and 2.
 *
 * Determines the winner of a position, or its final score, with best play on
 * both sides. The solver is an alpha-beta search of the whole game tree with a
 * transposition table; positions that are rotations or reflections of each
 * other, or that differ only in who holds which claimed cells or in the names
 * of the players, share their results. Unlike the tree search of
 * hexreclaim_mcts.h it stores the exact position in its table, so its results
 * do not depend on hashes being free of collisions.
 *
 * Like the rest of the library this module performs no dynamic memory
 * allocation, has no mutable global state and does no I/O: the caller provides
 * the table. A solver is used by one thread at a time.
 */
#ifndef HEXRECLAIM_SOLVE_H
#define HEXRECLAIM_SOLVE_H

#include "hexreclaim.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief Largest board radius the solver handles. */
#define HR_SOLVER_MAX_RADIUS 2

/** @brief Number of cells of a board of radius ::HR_SOLVER_MAX_RADIUS. */
#define HR_SOLVER_CELLS 19

/** @brief Smallest table the solver accepts. */
#define HR_SOLVER_MIN_ENTRIES 4

/** @brief Number of rotations and reflections of a board. */
#define HR_SOLVER_SYMMETRIES 12

/**
 * @brief One slot of a solver's table.
 *
 * Public only so that callers can allocate tables; the contents are for
 * internal use by the library.
 */
typedef struct {
    uint64_t data; /**< Position, bounds of its value and best move; 0 if
                        free. */
} hr_solver_entry;

/**
 * @brief State of a solver.
 *
 * Initialize it with hr_solver_init(). Apart from @ref limit, which may be set,
 * and @ref positions, which may be read, the fields are for internal use only.
 * The object takes about 24 KB.
 */
typedef struct {
    /**
     * Largest number of positions one call may search, or 0 for no limit. A
     * call that reaches it returns ::HR_ERR_LIMIT; what it has learned stays in
     * the table, so that a later call can go on from there.
     */
    uint64_t limit;
    uint64_t positions; /**< Positions searched by the last call. */
    hr_board board;     /**< Copy of the board. */
    hr_solver_entry *table; /**< Table of the caller. */
    uint32_t buckets;       /**< Number of groups of four slots in use. */
    hr_count pieces; /**< Pieces per player of the stored results; 0 if none. */
    uint8_t stopped; /**< Non-zero once the limit has been reached. */
    /** Cells passed by a sweep over an empty board, per cell and direction. */
    uint32_t ray[HR_SOLVER_CELLS][HR_DIR_COUNT];
    /** Images of the cell sets of seven cells under each symmetry. */
    uint32_t image[HR_SOLVER_SYMMETRIES][3][128];
    /** Image of each action under each symmetry. */
    uint8_t turned[HR_SOLVER_SYMMETRIES]
                  [HR_SOLVER_CELLS * HR_ACTIONS_PER_CELL];
    /** Inverse of @ref turned. */
    uint8_t unturned[HR_SOLVER_SYMMETRIES]
                    [HR_SOLVER_CELLS * HR_ACTIONS_PER_CELL];
} hr_solver;

/**
 * @brief Sets up a solver.
 *
 * The board is copied; the table is cleared and then used by reference, and
 * must stay valid as long as the solver is. The larger the table, the less work
 * is repeated. Positions with few pieces per player are solved with any size;
 * the empty board of radius 2 with several pieces wants millions of entries.
 *
 * @param[out] solver   Object to initialize.
 * @param[in]  board    A board of radius at most ::HR_SOLVER_MAX_RADIUS.
 * @param[in]  table    Table of @p capacity entries; its contents are
 *                      overwritten.
 * @param[in]  capacity Number of entries, at least ::HR_SOLVER_MIN_ENTRIES.
 *                      Entries are used in groups of four.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG A pointer is NULL, the board is too large or the table too
 *                    small; @p *solver and the table are left unmodified.
 */
hr_status hr_solver_init(hr_solver *solver, const hr_board *board,
                         hr_solver_entry *table, size_t capacity);

/**
 * @brief Determines who wins a position with best play.
 *
 * Results stay in the table and speed up later calls. A call for a position
 * with another number of pieces per player than the previous one clears the
 * table.
 *
 * @param[in,out] solver The solver.
 * @param[in]     pos    The position.
 * @param[out]    winner Receives the winner.
 * @param[out]    best   If not NULL, receives a move of the player to move: one
 *                       that wins if that player wins, otherwise some legal
 *                       move. Receives ::HR_ACTION_LIMIT if the game is over.
 * @retval HR_OK        Success.
 * @retval HR_ERR_ARG   A pointer is NULL, or board and position have different
 *                      radii.
 * @retval HR_ERR_LIMIT The limit was reached; @p *winner and @p *best are left
 *                      unmodified.
 */
hr_status hr_solver_winner(hr_solver *solver, const hr_pos *pos,
                           hr_player *winner, hr_action *best);

/**
 * @brief Determines the final score of a position with best play.
 *
 * Both players maximize the difference between their own cells and those of the
 * opponent at the end of the game. This takes longer than hr_solver_winner().
 *
 * @param[in,out] solver     The solver.
 * @param[in]     pos        The position.
 * @param[out]    difference Receives the final score of P0 minus that of P1, an
 *                           odd number which is positive if P0 wins.
 * @param[out]    best       If not NULL, receives a move of the player to move
 *                           that achieves this result, or ::HR_ACTION_LIMIT if
 *                           the game is over.
 * @retval HR_OK        Success.
 * @retval HR_ERR_ARG   A pointer is NULL, or board and position have different
 *                      radii.
 * @retval HR_ERR_LIMIT The limit was reached; @p *difference and @p *best are
 *                      left unmodified.
 */
hr_status hr_solver_score(hr_solver *solver, const hr_pos *pos,
                          int *difference, hr_action *best);

#ifdef __cplusplus
}
#endif

#endif /* HEXRECLAIM_SOLVE_H */
