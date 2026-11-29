/**
 * @file hexreclaim_solve.c
 * @brief Implementation of the exhaustive solver.
 *
 * The solver has its own compact form of the rules, as a board of radius 2 or
 * less fits into one 32-bit word per cell set. A position is seen from the
 * player to move: the claimed cells, whoever holds them, the pieces of the
 * mover and the pieces of the opponent.
 *
 * The value of such a position is what the player to move will own minus what
 * the opponent will own, at the end of the game, of all cells not claimed yet:
 * the empty cells and those holding a piece. It does not depend on how the
 * claimed cells are divided, which only adds a constant to the final score. The
 * search is a negamax alpha-beta search for this value. It never visits a
 * position twice in one line, because every move advances at least one cell
 * from empty to piece or from piece to claimed.
 */
#include "hexreclaim_solve.h"

#include <string.h>

/** @brief Number of action codes on the largest board. */
#define ACTIONS (HR_SOLVER_CELLS * HR_ACTIONS_PER_CELL)

/** @brief Marks the absence of a best move in the table. */
#define NO_ACTION 255

/** @brief Slots examined for one position. */
#define BUCKET 4

/** @brief Bits of a table entry that identify the position. */
#define KEY_BITS (2 * HR_SOLVER_CELLS)
/** @brief Mask of these bits. */
#define KEY_MASK (((uint64_t)1 << KEY_BITS) - 1)

/** @brief Added to values stored in the table, which makes them positive. */
#define BIAS 32

/**
 * @brief Symmetric positions are looked for while at least this many cells are
 * empty. Close to the end they are too rare to pay for the effort.
 */
#define SYMMETRY_EMPTY 8

/**
 * @brief Before searching any move, the table is asked whether one of the moves
 * is already known to suffice, while at least this many cells are empty.
 */
#define LOOKAHEAD_EMPTY 3

/**
 * @brief Added to the rank of a sweep that takes cells besides its origin. It
 * exceeds the rank of every placement, which is at most the number of cells.
 */
#define SWEEPS_FIRST 100

/**
 * @brief One move during the search.
 *
 * Moves are tried by decreasing rank: first the move the table remembers, then
 * sweeps that take cells besides their origin, longer ones first, then
 * placements, those from which more cells could be swept first, and last the
 * sweeps that take their origin only.
 */
typedef struct {
    uint32_t cells;  /**< Cell placed on, or cells claimed by the sweep. */
    uint32_t order;  /**< Moves with larger numbers are tried first. */
    uint8_t action;  /**< The move as an ::hr_action. */
    uint8_t gain;    /**< Number of cells claimed; 0 for a placement. */
} solver_move;

/** @brief A position as seen by the player to move. */
typedef struct {
    uint32_t claimed; /**< Cells claimed by either player. */
    uint32_t mine;    /**< Pieces of the player to move. */
    uint32_t theirs;  /**< Pieces of the opponent. */
} view;

/** @brief Where a position is stored in the table. */
typedef struct {
    uint64_t key; /**< Identifies the position, up to symmetry. */
    int symmetry; /**< Symmetry that turns the position into the stored one. */
} address;

/* ============================================================== Bit helpers */

/**
 * @brief Counts the set bits of a word.
 *
 * @param x The word.
 * @return The number of set bits.
 */
static inline int count_bits(uint32_t x)
{
#if defined(__GNUC__) && !defined(HR_NO_BUILTINS) && \
    (defined(__POPCNT__) || defined(__aarch64__))
    return __builtin_popcount(x);
#else
    x -= (x >> 1) & 0x55555555u;
    x = (x & 0x33333333u) + ((x >> 2) & 0x33333333u);
    x = (x + (x >> 4)) & 0x0F0F0F0Fu;
    return (int)((x * 0x01010101u) >> 24);
#endif
}

/**
 * @brief Gets the position of the lowest set bit.
 *
 * @param x A non-zero word.
 * @return The bit position.
 */
static inline int first_bit(uint32_t x)
{
#if defined(__GNUC__) && !defined(HR_NO_BUILTINS)
    return __builtin_ctz(x);
#else
    return count_bits((x & (0u - x)) - 1);
#endif
}

/**
 * @brief Finds the cells a sweep covers beyond its origin.
 *
 * Cells are numbered row by row, so the numbers along a ray either all increase
 * or all decrease. The first obstacle is therefore the lowest or the highest
 * occupied cell of the ray.
 *
 * @param ray      Cells of the ray on an empty board.
 * @param occupied Cells that are not empty.
 * @param dir      Direction of the ray.
 * @return The cells of the ray before the first occupied one.
 */
static inline uint32_t reach(uint32_t ray, uint32_t occupied, int dir)
{
    uint32_t blockers = ray & occupied;

    if (blockers == 0)
        return ray;
    if (dir == HR_E || dir == HR_SW || dir == HR_SE) /* increasing */
        return ray & ((blockers & (0u - blockers)) - 1);
    blockers |= blockers >> 1;
    blockers |= blockers >> 2;
    blockers |= blockers >> 4;
    blockers |= blockers >> 8;
    blockers |= blockers >> 16; /* all bits up to the highest blocker */
    return ray & ~blockers;
}

/* =================================================================== Table */

/**
 * @brief Gets the image of a cell set under a symmetry.
 *
 * @param s        The solver.
 * @param symmetry The symmetry.
 * @param set      The set.
 * @return The image.
 */
static inline uint32_t image_of(const hr_solver *s, int symmetry, uint32_t set)
{
    return s->image[symmetry][0][set & 127] |
           s->image[symmetry][1][(set >> 7) & 127] |
           s->image[symmetry][2][set >> 14];
}

/**
 * @brief Determines where a position is stored.
 *
 * Each cell takes one bit in two words, which encode empty, claimed, mine and
 * theirs. Of the symmetric images of a position the one with the smallest key
 * represents all of them.
 *
 * @param s     The solver.
 * @param v     The position.
 * @param empty Number of empty cells.
 * @return The address.
 */
static inline address locate(const hr_solver *s, view v, int empty)
{
    uint32_t low = v.claimed | v.theirs;
    uint32_t high = v.mine | v.theirs;
    address a = {low | (uint64_t)high << HR_SOLVER_CELLS, 0};

    if (empty < SYMMETRY_EMPTY)
        return a;
    for (int i = 1; i < HR_SOLVER_SYMMETRIES; i++) {
        uint64_t key = image_of(s, i, low) |
                       (uint64_t)image_of(s, i, high) << HR_SOLVER_CELLS;
        if (key < a.key) {
            a.key = key;
            a.symmetry = i;
        }
    }
    return a;
}

/**
 * @brief Gets the group of slots of a position.
 *
 * @param s   The solver.
 * @param key Key of the position.
 * @return The first of ::BUCKET slots.
 */
static inline hr_solver_entry *bucket_of(const hr_solver *s, uint64_t key)
{
    uint64_t h = (key ^ (key >> 29)) * 0x9E3779B97F4A7C15ULL;
    size_t i = (size_t)(((h >> 32) * s->buckets) >> 32);
    return &s->table[i * BUCKET];
}

/**
 * @brief Looks a position up.
 *
 * @param s   The solver.
 * @param key Key of the position.
 * @return The entry, or 0 if the position is not stored.
 */
static inline uint64_t lookup(const hr_solver *s, uint64_t key)
{
    const hr_solver_entry *slot = bucket_of(s, key);

    for (int i = 0; i < BUCKET; i++) {
        if (slot[i].data != 0 && (slot[i].data & KEY_MASK) == key)
            return slot[i].data;
    }
    return 0;
}

/** @brief Gets the lower bound of an entry. */
static inline int entry_low(uint64_t data)
{
    return (int)((data >> KEY_BITS) & 63) - BIAS;
}

/** @brief Gets the upper bound of an entry. */
static inline int entry_high(uint64_t data)
{
    return (int)((data >> (KEY_BITS + 6)) & 63) - BIAS;
}

/** @brief Gets the move of an entry, as stored. */
static inline unsigned entry_action(uint64_t data)
{
    return (unsigned)(data >> (KEY_BITS + 12)) & 255;
}

/** @brief Gets the measure of the work an entry stands for. */
static inline unsigned entry_work(uint64_t data)
{
    return (unsigned)(data >> (KEY_BITS + 20));
}

/**
 * @brief Stores what is known about a position.
 *
 * Replaces the entry of the same position, else a free slot, else the entry of
 * the group that took the least work to compute.
 *
 * @param s      The solver.
 * @param key    Key of the position.
 * @param low    Lower bound of its value.
 * @param high   Upper bound of its value.
 * @param action Best move, as stored, or ::NO_ACTION.
 * @param spent  Positions searched to learn this.
 */
static void store(hr_solver *s, uint64_t key, int low, int high,
                  unsigned action, uint64_t spent)
{
    hr_solver_entry *slot = bucket_of(s, key);
    unsigned work = 0;
    int target = 0;

    while (spent != 0) { /* the number of binary digits */
        spent >>= 1;
        work++;
    }
    if (work > 63)
        work = 63;

    for (int i = 0; i < BUCKET; i++) {
        uint64_t data = slot[i].data;
        if (data != 0 && (data & KEY_MASK) == key) {
            target = i;
            if (entry_work(data) > work)
                work = entry_work(data);
            if (action == NO_ACTION)
                action = entry_action(data);
            break;
        }
        if (slot[target].data != 0 &&
            (data == 0 || entry_work(data) < entry_work(slot[target].data)))
            target = i;
    }
    slot[target].data = key | (uint64_t)(low + BIAS) << KEY_BITS |
                        (uint64_t)(high + BIAS) << (KEY_BITS + 6) |
                        (uint64_t)action << (KEY_BITS + 12) |
                        (uint64_t)work << (KEY_BITS + 20);
}

/* =================================================================== Search */

/**
 * @brief Lists the distinct moves of a position.
 *
 * Like hr_pos_actions(), it lists only the first of the directions in which a
 * piece is blocked at the very first cell.
 *
 * @param      s     The solver.
 * @param      v     The position.
 * @param      first Move to try first, or ::NO_ACTION.
 * @param[out] out   Receives the moves.
 * @return The number of moves.
 */
static int list_moves(const hr_solver *s, view v, unsigned first,
                      solver_move *out)
{
    uint32_t occupied = v.claimed | v.mine | v.theirs;
    uint32_t empty = ((1u << s->board.cells) - 1) & ~occupied;
    int count = 0;

    if (count_bits(v.mine) < s->pieces) {
        for (uint32_t rest = empty; rest != 0; rest &= rest - 1) {
            int cell = first_bit(rest);
            solver_move *m = &out[count++];
            int open = 0; /* cells the piece could sweep right now */

            for (int d = 0; d < HR_DIR_COUNT; d++)
                open += count_bits(reach(s->ray[cell][d], occupied, d));
            m->cells = 1u << cell;
            m->action = (uint8_t)hr_action_place(cell);
            m->gain = 0;
            m->order = (uint32_t)open;
        }
    }
    for (uint32_t rest = v.mine; rest != 0; rest &= rest - 1) {
        int cell = first_bit(rest);
        bool blocked = false;

        for (int d = 0; d < HR_DIR_COUNT; d++) {
            uint32_t swept = reach(s->ray[cell][d], occupied, d);
            if (swept == 0) {
                if (blocked)
                    continue;
                blocked = true;
            }
            solver_move *m = &out[count++];
            m->cells = swept | 1u << cell;
            m->action = (uint8_t)hr_action_sweep(cell, (hr_dir)d);
            m->gain = (uint8_t)count_bits(m->cells);
            m->order = swept == 0 ? 0 : SWEEPS_FIRST + m->gain;
        }
    }
    for (int i = 0; i < count; i++) {
        if (out[i].action == first)
            out[i].order = UINT32_MAX;
    }
    return count;
}

/**
 * @brief Brings the most promising of the remaining moves to a place.
 *
 * @param moves The moves.
 * @param from  Index of the place.
 * @param count Number of moves.
 */
static inline void pick(solver_move *moves, int from, int count)
{
    int best = from;

    for (int i = from + 1; i < count; i++) {
        if (moves[i].order > moves[best].order)
            best = i;
    }
    if (best != from) {
        solver_move swap = moves[from];
        moves[from] = moves[best];
        moves[best] = swap;
    }
}

/**
 * @brief Makes a move.
 *
 * @param v The position.
 * @param m One of its moves.
 * @return The position after the move, seen by the other player.
 */
static inline view after(view v, const solver_move *m)
{
    view next;

    if (m->gain == 0) {
        next.claimed = v.claimed;
        next.theirs = v.mine | m->cells;
    } else {
        next.claimed = v.claimed | m->cells;
        next.theirs = v.mine & ~m->cells;
    }
    next.mine = v.theirs;
    return next;
}

/**
 * @brief Searches the value of a position.
 *
 * The result is exact if it lies between @p alpha and @p beta; otherwise it is
 * a bound beyond the one it passed. Once the solver is stopped, results mean
 * nothing.
 *
 * @param s     The solver.
 * @param v     The position.
 * @param alpha Lower end of the window.
 * @param beta  Upper end of the window, greater than @p alpha.
 * @return The value, or a bound of it.
 */
static int search(hr_solver *s, view v, int alpha, int beta)
{
    int empty = s->board.cells - count_bits(v.claimed | v.mine | v.theirs);
    int locked = count_bits(v.mine) - count_bits(v.theirs);

    if (empty == 0)
        return locked;
    /* Each empty cell ends up with one of the players. */
    if (locked + empty <= alpha)
        return locked + empty;
    if (locked - empty >= beta)
        return locked - empty;

    address at = locate(s, v, empty);
    uint64_t data = lookup(s, at.key);
    int low = locked - empty, high = locked + empty;
    unsigned first = NO_ACTION;

    if (data != 0) {
        low = entry_low(data);
        high = entry_high(data);
        if (low >= beta || low == high)
            return low;
        if (high <= alpha)
            return high;
        if (low > alpha)
            alpha = low;
        if (high < beta)
            beta = high;
        if (entry_action(data) != NO_ACTION)
            first = s->unturned[at.symmetry][entry_action(data)];
    }
    if (s->limit != 0 && s->positions >= s->limit) {
        s->stopped = 1;
        return alpha;
    }
    uint64_t before = s->positions++;

    solver_move moves[ACTIONS];
    int count = list_moves(s, v, first, moves);

    /*
     * A move locks in the cells it takes. Even if the opponent got all other
     * empty cells, that already may be enough.
     */
    for (int i = 0; i < count; i++) {
        int taken = moves[i].gain == 0 ? 1 : moves[i].gain - 1;
        int sure = locked - empty + 2 * taken;
        if (sure >= beta) {
            store(s, at.key, sure > low ? sure : low, high,
                  s->turned[at.symmetry][moves[i].action], 1);
            return sure;
        }
    }

    if (empty >= LOOKAHEAD_EMPTY) {
        for (int i = 0; i < count; i++) {
            view next = after(v, &moves[i]);
            int left = s->board.cells -
                       count_bits(next.claimed | next.mine | next.theirs);
            if (left == 0)
                continue;
            uint64_t known = lookup(s, locate(s, next, left).key);
            if (known != 0 && moves[i].gain - entry_high(known) >= beta) {
                int sure = moves[i].gain - entry_high(known);
                store(s, at.key, sure > low ? sure : low, high,
                      s->turned[at.symmetry][moves[i].action], 1);
                return sure;
            }
        }
    }

    int best = -HR_SOLVER_CELLS - 1;
    unsigned chosen = NO_ACTION;
    int floor = alpha;

    for (int i = 0; i < count; i++) {
        pick(moves, i, count);
        int gain = moves[i].gain;
        int value =
            gain - search(s, after(v, &moves[i]), gain - beta, gain - floor);

        if (s->stopped)
            return alpha;
        if (value > best) {
            best = value;
            if (value > floor) {
                floor = value;
                chosen = moves[i].action;
                if (value >= beta)
                    break;
            }
        }
    }

    if (best > alpha && best > low)
        low = best; /* at least this much */
    if (best < beta && best < high)
        high = best; /* at most this much */
    store(s, at.key, low, high,
          chosen == NO_ACTION ? NO_ACTION : s->turned[at.symmetry][chosen],
          s->positions - before);
    return best;
}

/**
 * @brief Tests whether some move achieves more than a threshold.
 *
 * @param      s         The solver.
 * @param      v         A position with an empty cell.
 * @param      threshold The threshold.
 * @param      first     Move to try first, or ::NO_ACTION.
 * @param[out] action    Receives the move found, or else some move.
 * @return A value above the threshold that the move found achieves, or an upper
 *         bound of the value of the position, at most the threshold.
 */
static int probe(hr_solver *s, view v, int threshold, unsigned first,
                 unsigned *action)
{
    solver_move moves[ACTIONS];
    int count = list_moves(s, v, first, moves);
    int best = -HR_SOLVER_CELLS - 1;

    for (int i = 0; i < count; i++) {
        pick(moves, i, count);
        int gain = moves[i].gain;
        int value = gain - search(s, after(v, &moves[i]),
                                  gain - threshold - 1, gain - threshold);

        if (s->stopped)
            break;
        if (value > best) {
            best = value;
            *action = moves[i].action;
            if (value > threshold)
                break;
        }
    }
    return best;
}

/* =============================================================== Interface */

/**
 * @brief Turns a position of the library into one of the solver.
 *
 * Clears the table if it holds results for another number of pieces.
 *
 * @param      s       The solver.
 * @param      pos     The position.
 * @param[out] out     Receives the position as seen by the player to move.
 * @param[out] claimed Receives the claimed cells of the player to move minus
 *                     those of the opponent.
 */
static void enter(hr_solver *s, const hr_pos *pos, view *out, int *claimed)
{
    int me = pos->turn;

    out->claimed =
        (uint32_t)(pos->claimed[0][0] | pos->claimed[1][0]);
    out->mine = (uint32_t)pos->piece[me][0];
    out->theirs = (uint32_t)pos->piece[me ^ 1][0];
    *claimed = count_bits((uint32_t)pos->claimed[me][0]) -
               count_bits((uint32_t)pos->claimed[me ^ 1][0]);

    if (s->pieces != pos->pieces) {
        memset(s->table, 0,
               (size_t)s->buckets * BUCKET * sizeof *s->table);
        s->pieces = pos->pieces;
    }
    s->positions = 0;
    s->stopped = 0;
}

hr_status hr_solver_init(hr_solver *solver, const hr_board *board,
                         hr_solver_entry *table, size_t capacity)
{
    if (solver == NULL || board == NULL || table == NULL ||
        board->radius > HR_SOLVER_MAX_RADIUS ||
        capacity < HR_SOLVER_MIN_ENTRIES)
        return HR_ERR_ARG;

    memset(solver, 0, sizeof *solver);
    solver->board = *board;
    solver->table = table;
    size_t buckets = capacity / BUCKET;
    solver->buckets =
        buckets > UINT32_MAX ? UINT32_MAX : (uint32_t)buckets;
    memset(table, 0, (size_t)solver->buckets * BUCKET * sizeof *table);

    for (int c = 0; c < board->cells; c++) {
        for (int d = 0; d < HR_DIR_COUNT; d++) {
            for (int i = board->neighbor[c][d]; i != HR_NO_CELL;
                 i = board->neighbor[i][d])
                solver->ray[c][d] |= 1u << i;
        }
    }

    /*
     * Six rotations, each with and without a reflection. A rotation by 60
     * degrees takes (q, r) to (-r, q + r) and the reflection takes it to
     * (r, q).
     */
    for (int s = 0; s < HR_SOLVER_SYMMETRIES; s++) {
        uint8_t cell[HR_SOLVER_CELLS], dir[HR_DIR_COUNT];

        for (int c = 0; c < board->cells + HR_DIR_COUNT; c++) {
            bool is_cell = c < board->cells;
            hr_coord at = {0, 0};
            if (is_cell) {
                at.q = board->q[c];
                at.r = board->r[c];
            } else { /* the step of a direction is turned like a cell */
                at = hr_step(at, (hr_dir)(c - board->cells));
            }
            if (s >= HR_DIR_COUNT) {
                int q = at.q;
                at.q = at.r;
                at.r = q;
            }
            for (int turn = 0; turn < s % HR_DIR_COUNT; turn++) {
                int q = at.q;
                at.q = -at.r;
                at.r += q;
            }
            if (is_cell) {
                cell[c] = (uint8_t)hr_board_index(board, at);
                continue;
            }
            for (int d = 0; d < HR_DIR_COUNT; d++) {
                hr_coord zero = {0, 0};
                hr_coord step = hr_step(zero, (hr_dir)d);
                if (step.q == at.q && step.r == at.r)
                    dir[c - board->cells] = (uint8_t)d;
            }
        }

        for (int c = 0; c < board->cells; c++) {
            for (int low = 0; low < 128; low++) {
                if (low & (1 << (c % 7)))
                    solver->image[s][c / 7][low] |= 1u << cell[c];
            }
            for (int k = 0; k < HR_ACTIONS_PER_CELL; k++) {
                int from = c * HR_ACTIONS_PER_CELL + k;
                int to = cell[c] * HR_ACTIONS_PER_CELL +
                         (k == 0 ? 0 : 1 + dir[k - 1]);
                solver->turned[s][from] = (uint8_t)to;
                solver->unturned[s][to] = (uint8_t)from;
            }
        }
    }
    return HR_OK;
}

hr_status hr_solver_winner(hr_solver *solver, const hr_pos *pos,
                           hr_player *winner, hr_action *best)
{
    if (solver == NULL || pos == NULL || winner == NULL ||
        pos->radius != solver->board.radius)
        return HR_ERR_ARG;
    if (hr_pos_is_over(pos)) {
        *winner = hr_pos_decided(pos);
        if (best != NULL)
            *best = HR_ACTION_LIMIT;
        return HR_OK;
    }

    view v;
    int claimed;
    unsigned action = NO_ACTION;

    enter(solver, pos, &v, &claimed);
    /* The mover wins if the value makes up for the claims so far. */
    int value = probe(solver, v, -claimed, NO_ACTION, &action);
    if (solver->stopped)
        return HR_ERR_LIMIT;

    *winner = (hr_player)(value > -claimed ? pos->turn : pos->turn ^ 1);
    if (best != NULL)
        *best = (hr_action)action;
    return HR_OK;
}

hr_status hr_solver_score(hr_solver *solver, const hr_pos *pos,
                          int *difference, hr_action *best)
{
    if (solver == NULL || pos == NULL || difference == NULL ||
        pos->radius != solver->board.radius)
        return HR_ERR_ARG;
    if (hr_pos_is_over(pos)) {
        *difference = pos->score[HR_P0] - pos->score[HR_P1];
        if (best != NULL)
            *best = HR_ACTION_LIMIT;
        return HR_OK;
    }

    view v;
    int claimed;

    enter(solver, pos, &v, &claimed);
    int empty = pos->empty_count;
    int locked = count_bits(v.mine) - count_bits(v.theirs);
    int low = locked - empty, high = locked + empty;
    unsigned winning = NO_ACTION; /* a move that achieves the lower bound */
    /* Start at the boundary between winning and losing, then close in. */
    int guess = -claimed;

    while (low < high) {
        int threshold = guess < low ? low : guess >= high ? high - 1 : guess;
        unsigned action = NO_ACTION;
        int value = probe(solver, v, threshold, winning, &action);

        if (solver->stopped)
            return HR_ERR_LIMIT;
        if (value > threshold) {
            low = value;
            winning = action;
            guess = value;
        } else {
            high = value;
            guess = value - 1;
        }
    }
    if (winning == NO_ACTION) { /* every move achieves the lowest value */
        solver_move moves[ACTIONS];
        list_moves(solver, v, NO_ACTION, moves);
        winning = moves[0].action;
    }

    int mine = claimed + low;
    *difference = pos->turn == HR_P0 ? mine : -mine;
    if (best != NULL)
        *best = (hr_action)winning;
    return HR_OK;
}
