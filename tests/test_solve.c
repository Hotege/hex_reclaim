/**
 * @file test_solve.c
 * @brief Tests of the exhaustive solver.
 *
 * The solver is compared with a reference that shares only the rules with it:
 * it tries every action code with hr_pos_apply(), plays each line to the very
 * end of the game and takes the best score, without pruning, symmetry or a
 * notion of positions being alike. Where that is too slow, results are checked
 * against each other and against the tree search.
 */
#include "hexreclaim_mcts.h"
#include "hexreclaim_solve.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/** @brief Number of checks performed. */
static long checks = 0;

/**
 * @brief Counts a check and exits with a message if it fails.
 *
 * @param cond Condition that must hold.
 */
#define CHECK(cond)                                                          \
    do {                                                                     \
        checks++;                                                            \
        if (!(cond)) {                                                       \
            fprintf(stderr, "FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);\
            exit(1);                                                         \
        }                                                                    \
    } while (0)

/** @brief Size of the large table. */
#define ENTRIES (1u << 22)

/** @brief Table of the solver under test. */
static hr_solver_entry table[ENTRIES];
/** @brief Table of a second solver. */
static hr_solver_entry second_table[ENTRIES];

/* ========================================================= Reference solver */

/** @brief Base-2 logarithm of the size of the reference's hash table. */
#define MEMO_BITS 23
/** @brief Size of the reference's hash table. */
#define MEMO_SIZE (1u << MEMO_BITS)

/** @brief Keys of solved positions; 0 marks a free slot. */
static uint64_t memo_key[MEMO_SIZE];
/** @brief Final score differences of solved positions. */
static int8_t memo_score[MEMO_SIZE];
/** @brief Number of solved positions stored. */
static size_t memo_used;

/** @brief Forgets all results; needed when radius or piece count changes. */
static void reference_clear(void)
{
    memset(memo_key, 0, sizeof memo_key);
    memo_used = 0;
}

/**
 * @brief Encodes a position of a board of radius 2 or less.
 *
 * @param b The board.
 * @param p The position.
 * @return A non-zero number identifying cell contents and player to move.
 */
static uint64_t position_key(const hr_board *b, const hr_pos *p)
{
    uint64_t key = 0;
    for (int c = 0; c < b->cells; c++)
        key = key * 5 + (uint64_t)(hr_pos_cell(p, c) - HR_EMPTY);
    return key * 2 + p->turn + 1;
}

/**
 * @brief Finds the slot of a key in the hash table.
 *
 * @param key The key.
 * @return Index of the slot holding the key, or of the free slot for it.
 */
static size_t memo_slot(uint64_t key)
{
    size_t i = (size_t)((key * 0x9E3779B97F4A7C15ULL) >> (64 - MEMO_BITS));
    while (memo_key[i] != 0 && memo_key[i] != key)
        i = (i + 1) % MEMO_SIZE;
    return i;
}

/**
 * @brief Determines the final score with best play by trying everything.
 *
 * @param b A board of radius 2 or less.
 * @param p The position.
 * @return The final score of P0 minus that of P1.
 */
static int reference(const hr_board *b, const hr_pos *p)
{
    if (hr_pos_is_over(p))
        return p->score[0] - p->score[1];

    uint64_t key = position_key(b, p);
    size_t i = memo_slot(key);
    if (memo_key[i] == key)
        return memo_score[i];

    int sign = p->turn == HR_P0 ? 1 : -1;
    int best = -1000;
    for (int a = 0; a < b->cells * HR_ACTIONS_PER_CELL; a++) {
        hr_pos next = *p;
        if (hr_pos_apply(b, &next, (hr_action)a) == HR_OK) {
            int value = sign * reference(b, &next);
            if (value > best)
                best = value;
        }
    }

    CHECK(memo_used < MEMO_SIZE / 4 * 3);
    i = memo_slot(key); /* the recursion filled further slots */
    memo_key[i] = key;
    memo_score[i] = (int8_t)(sign * best);
    memo_used++;
    return sign * best;
}

/* ================================================================== Helpers */

/**
 * @brief Plays random moves from the start.
 *
 * @param b The board.
 * @param p Receives a position of a game in progress.
 * @param pieces Pieces per player.
 * @param empty Number of empty cells at which to stop.
 * @param rng Random generator.
 * @return Non-zero if a position with at most @p empty empty cells was reached
 *         before the game ended.
 */
static int random_position(const hr_board *b, hr_pos *p, int pieces, int empty,
                           hr_rng *rng)
{
    CHECK(hr_pos_init(p, b, pieces) == HR_OK);
    while (p->empty_count > empty) {
        hr_action a;
        CHECK(hr_pos_random_action(b, p, rng, &a));
        CHECK(hr_pos_apply(b, p, a) == HR_OK);
    }
    return !hr_pos_is_over(p);
}

/**
 * @brief Gets the result of the solver, checking winner and score.
 *
 * Both functions are called, and their answers must fit each other.
 *
 * @param s The solver.
 * @param p The position.
 * @return The final score of P0 minus that of P1.
 */
static int solved(hr_solver *s, const hr_pos *p)
{
    hr_player winner;
    int difference;
    CHECK(hr_solver_winner(s, p, &winner, NULL) == HR_OK);
    CHECK(hr_solver_score(s, p, &difference, NULL) == HR_OK);
    CHECK(difference % 2 != 0);
    CHECK(winner == (difference > 0 ? HR_P0 : HR_P1));
    return difference;
}

/**
 * @brief Compares the solver with the reference on a position and its moves.
 *
 * @param s The solver.
 * @param p A position in progress.
 * @param by_score Non-zero to ask for the score before the winner.
 */
static void check_against_reference(hr_solver *s, const hr_pos *p,
                                    int by_score)
{
    const hr_board *b = &s->board;
    int truth = reference(b, p);
    int sign = p->turn == HR_P0 ? 1 : -1;
    hr_player winner;
    int difference;
    hr_action win_move, score_move;

    if (by_score) {
        CHECK(hr_solver_score(s, p, &difference, &score_move) == HR_OK);
        CHECK(hr_solver_winner(s, p, &winner, &win_move) == HR_OK);
    } else {
        CHECK(hr_solver_winner(s, p, &winner, &win_move) == HR_OK);
        CHECK(hr_solver_score(s, p, &difference, &score_move) == HR_OK);
    }
    CHECK(difference == truth);
    CHECK(winner == (truth > 0 ? HR_P0 : HR_P1));

    hr_pos next = *p;
    CHECK(hr_pos_apply(b, &next, score_move) == HR_OK);
    CHECK(reference(b, &next) == truth); /* the move achieves the score */
    next = *p;
    CHECK(hr_pos_apply(b, &next, win_move) == HR_OK);
    if (winner == (hr_player)p->turn) /* the move keeps the win */
        CHECK(sign * reference(b, &next) > 0);
}

/* =============================================================== Test cases */

/** @brief Tests rejected arguments and finished games. */
static void test_arguments(void)
{
    static hr_solver s, before;
    hr_board small, large;
    hr_pos p, other;
    hr_player winner = HR_NOBODY;
    int difference = 100;
    hr_action best = 7;
    hr_rng rng;
    CHECK(hr_board_init(&small, 2) == HR_OK);
    CHECK(hr_board_init(&large, 3) == HR_OK);

    memset(&s, 0xAA, sizeof s);
    memcpy(&before, &s, sizeof s);
    table[0].data = 12345;
    CHECK(hr_solver_init(NULL, &small, table, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_solver_init(&s, NULL, table, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_solver_init(&s, &small, NULL, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_solver_init(&s, &large, table, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_solver_init(&s, &small, table, 0) == HR_ERR_ARG);
    CHECK(hr_solver_init(&s, &small, table, HR_SOLVER_MIN_ENTRIES - 1) ==
          HR_ERR_ARG);
    CHECK(memcmp(&s, &before, sizeof s) == 0);
    CHECK(table[0].data == 12345);

    CHECK(hr_solver_init(&s, &small, table, 7) == HR_OK);
    CHECK(table[0].data == 0);
    CHECK(s.limit == 0);

    CHECK(hr_pos_init(&p, &small, 2) == HR_OK);
    CHECK(hr_pos_init(&other, &large, 2) == HR_OK);
    CHECK(hr_solver_winner(NULL, &p, &winner, &best) == HR_ERR_ARG);
    CHECK(hr_solver_winner(&s, NULL, &winner, &best) == HR_ERR_ARG);
    CHECK(hr_solver_winner(&s, &p, NULL, &best) == HR_ERR_ARG);
    CHECK(hr_solver_winner(&s, &other, &winner, &best) == HR_ERR_ARG);
    CHECK(hr_solver_score(NULL, &p, &difference, &best) == HR_ERR_ARG);
    CHECK(hr_solver_score(&s, NULL, &difference, &best) == HR_ERR_ARG);
    CHECK(hr_solver_score(&s, &p, NULL, &best) == HR_ERR_ARG);
    CHECK(hr_solver_score(&s, &other, &difference, &best) == HR_ERR_ARG);
    CHECK(winner == HR_NOBODY && difference == 100 && best == 7);

    /* A finished game has its result and no move. */
    hr_rng_seed(&rng, 1);
    for (int g = 0; g < 50; g++) {
        CHECK(hr_pos_init(&p, &small, 3) == HR_OK);
        hr_pos_playout(&small, &p, &rng, HR_PLAY_TO_END);
        best = 7;
        CHECK(hr_solver_winner(&s, &p, &winner, &best) == HR_OK);
        CHECK(winner == hr_pos_decided(&p) && best == HR_ACTION_LIMIT);
        best = 7;
        CHECK(hr_solver_score(&s, &p, &difference, &best) == HR_OK);
        CHECK(difference == p.score[0] - p.score[1] &&
              best == HR_ACTION_LIMIT);
    }
}

/** @brief Compares with the reference on the board of radius 1. */
static void test_small_board(void)
{
    static hr_solver s;
    hr_board b;
    hr_rng rng;
    long positions = 0;
    hr_rng_seed(&rng, 2);
    CHECK(hr_board_init(&b, 1) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);

    printf("radius 1, final score with best play:");
    for (int m = 1; m <= 8; m++) {
        hr_pos p;
        reference_clear();
        CHECK(hr_pos_init(&p, &b, m) == HR_OK);
        printf(" m=%d %+d", m, reference(&b, &p));
        check_against_reference(&s, &p, m % 2);
        for (int i = 0; i < 1000; i++) {
            if (!random_position(&b, &p, m, 1 + (int)hr_rng_below(&rng, 7),
                                 &rng))
                continue;
            check_against_reference(&s, &p, i % 2);
            positions++;
        }
    }
    printf("\nradius 1: %ld positions agree\n", positions);
    CHECK(positions > 6000);
}

/**
 * @brief Compares with the reference on endgames of radius 2.
 *
 * Tables of several sizes are used; their size must not change any result.
 */
static void test_endgames(void)
{
    static const size_t capacities[] = {4, 64, 4093, ENTRIES};
    static hr_solver s;
    hr_board b;
    hr_rng rng;
    long positions = 0, won = 0;
    hr_rng_seed(&rng, 3);
    CHECK(hr_board_init(&b, 2) == HR_OK);

    for (int m = 1; m <= 4; m++) {
        reference_clear();
        for (int k = 0; k < 4; k++) {
            CHECK(hr_solver_init(&s, &b, table, capacities[k]) == HR_OK);
            for (int found = 0; found < 60;) {
                hr_pos p;
                int empty = 1 + (int)hr_rng_below(&rng, m < 3 ? 8 : 6);
                if (!random_position(&b, &p, m, empty, &rng))
                    continue;
                if (memo_used > MEMO_SIZE / 4)
                    reference_clear();
                check_against_reference(&s, &p, found % 2);
                won += (reference(&b, &p) > 0) == (p.turn == HR_P0);
                found++;
                positions++;
            }
        }
    }
    printf("radius 2 endgames: %ld positions agree, %ld of them won by the "
           "player to move\n", positions, won);
    CHECK(won > 100 && positions - won > 100);
}

/**
 * @brief Checks positions too large for the reference against their moves.
 *
 * The score of a position must be the best score of the positions its moves
 * lead to, which a second solver determines.
 */
static void test_consistency(void)
{
    static hr_solver s, other;
    hr_board b;
    hr_rng rng;
    long positions = 0;
    hr_rng_seed(&rng, 4);
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);
    CHECK(hr_solver_init(&other, &b, second_table, 1021) == HR_OK);

    for (int m = 1; m <= 5; m++) {
        for (int found = 0; found < 40;) {
            hr_pos p;
            if (!random_position(&b, &p, m, 7 + (int)hr_rng_below(&rng, 6),
                                 &rng))
                continue;
            found++;
            positions++;

            int sign = p.turn == HR_P0 ? 1 : -1;
            int difference = solved(&s, &p), best = -1000;
            hr_action actions[HR_MAX_MOVES];
            size_t count = hr_pos_actions(&b, &p, actions, HR_MAX_MOVES);
            for (size_t i = 0; i < count; i++) {
                hr_pos next = p;
                CHECK(hr_pos_apply(&b, &next, actions[i]) == HR_OK);
                int value = sign * solved(&other, &next);
                if (value > best)
                    best = value;
            }
            CHECK(sign * best == difference);
        }
    }
    printf("radius 2 midgames: %ld positions agree with their moves\n",
           positions);
}

/**
 * @brief Turns a position by a rotation or reflection of the board.
 *
 * @param b The board.
 * @param p The position.
 * @param symmetry Number from 0 to 11.
 * @param[out] out Receives the turned position.
 */
static void turn_position(const hr_board *b, const hr_pos *p, int symmetry,
                          hr_pos *out)
{
    *out = *p;
    memset(out->empty, 0, sizeof out->empty);
    memset(out->piece, 0, sizeof out->piece);
    memset(out->claimed, 0, sizeof out->claimed);
    for (int c = 0; c < b->cells; c++) {
        int q = b->q[c], r = b->r[c], s = -q - r;
        if (symmetry >= 6) { /* mirror */
            int swap = q;
            q = r;
            r = swap;
        }
        for (int i = 0; i < symmetry % 6; i++) { /* rotate cube coordinates */
            int nq = -r, nr = -s, ns = -q;
            q = nq;
            r = nr;
            s = ns;
        }
        hr_coord at = {q, r};
        int to = hr_board_index(b, at);
        CHECK(to >= 0);
        uint64_t bit = (uint64_t)1 << to;
        if (hr_set_has(p->empty, c))
            out->empty[0] |= bit;
        for (int k = 0; k < 2; k++) {
            if (hr_set_has(p->piece[k], c))
                out->piece[k][0] |= bit;
            if (hr_set_has(p->claimed[k], c))
                out->claimed[k][0] |= bit;
        }
    }
}

/**
 * @brief Tests that turned boards and exchanged players have matching results.
 */
static void test_symmetry(void)
{
    static hr_solver s, other;
    hr_board b;
    hr_rng rng;
    hr_rng_seed(&rng, 5);
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);

    for (int m = 1; m <= 4; m++) {
        for (int found = 0; found < 25;) {
            hr_pos p, turned, swapped;
            if (!random_position(&b, &p, m, 6 + (int)hr_rng_below(&rng, 8),
                                 &rng))
                continue;
            found++;
            int difference = solved(&s, &p);

            /* A fresh solver for each image, so that nothing is shared. */
            for (int k = 1; k < 12; k++) {
                turn_position(&b, &p, k, &turned);
                CHECK(hr_solver_init(&other, &b, second_table, 4093) == HR_OK);
                CHECK(solved(&other, &turned) == difference);
            }

            swapped = p;
            for (int k = 0; k < 2; k++) {
                memcpy(swapped.piece[k], p.piece[k ^ 1], sizeof p.piece[k]);
                memcpy(swapped.claimed[k], p.claimed[k ^ 1],
                       sizeof p.claimed[k]);
                swapped.in_hand[k] = p.in_hand[k ^ 1];
                swapped.score[k] = p.score[k ^ 1];
            }
            swapped.turn ^= 1;
            CHECK(hr_solver_init(&other, &b, second_table, 4093) == HR_OK);
            CHECK(solved(&other, &swapped) == -difference);
        }
    }
}

/** @brief Tests the limit on the positions searched. */
static void test_limit(void)
{
    static hr_solver s;
    hr_board b;
    hr_pos p;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);

    for (int by_score = 0; by_score < 2; by_score++) {
        CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);
        s.limit = 1000;
        hr_player winner = HR_NOBODY;
        int difference = 100;
        hr_action best = 7;
        int calls = 0;
        hr_status status;
        do {
            status = by_score
                         ? hr_solver_score(&s, &p, &difference, &best)
                         : hr_solver_winner(&s, &p, &winner, &best);
            CHECK(s.positions <= s.limit);
            if (status == HR_ERR_LIMIT) {
                CHECK(winner == HR_NOBODY && difference == 100 && best == 7);
                /* Each round may go further than the one before. */
                s.limit += s.limit / 4;
            }
            CHECK(++calls < 100);
        } while (status == HR_ERR_LIMIT);
        CHECK(status == HR_OK && calls > 5);
        if (by_score)
            CHECK(difference == 1);
        else
            CHECK(winner == HR_P0);
    }
}

/** @brief Tests that results for different piece counts are kept apart. */
static void test_piece_counts(void)
{
    static hr_solver s, other;
    hr_board b;
    hr_rng rng;
    hr_rng_seed(&rng, 6);
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);

    for (int i = 0; i < 300; i++) {
        hr_pos p;
        if (!random_position(&b, &p, 1 + i % 3, 5 + i % 6, &rng))
            continue;
        CHECK(hr_solver_init(&other, &b, second_table, 4093) == HR_OK);
        CHECK(solved(&s, &p) == solved(&other, &p));

        /* The same cells with one more piece in each hand. */
        p.pieces++;
        p.in_hand[0]++;
        p.in_hand[1]++;
        CHECK(hr_solver_init(&other, &b, second_table, 4093) == HR_OK);
        CHECK(solved(&s, &p) == solved(&other, &p));
    }
#if HR_MAX_PIECES > 255
    /* Counts with the same low 8 bits are kept apart as well. */
    for (int i = 0; i < 300; i++) {
        hr_pos p;
        if (!random_position(&b, &p, 1 + i % 3, 5 + i % 6, &rng))
            continue;
        for (int k = 0; k < 3; k++) { /* m, m + 256 and m again */
            int more = k == 1 ? 256 : 0;
            hr_pos q = p;
            q.pieces = (hr_count)(q.pieces + more);
            q.in_hand[0] = (hr_count)(q.in_hand[0] + more);
            q.in_hand[1] = (hr_count)(q.in_hand[1] + more);
            CHECK(hr_solver_init(&other, &b, second_table, 4093) == HR_OK);
            CHECK(solved(&s, &q) == solved(&other, &q));
        }
    }
#endif
}

/** @brief Compares winners with positions that the tree search proves. */
static void test_against_search(void)
{
    static hr_mcts_node nodes[1u << 21];
    static hr_mcts_entry entries[1u << 19];
    static hr_solver s;
    hr_board b;
    hr_rng rng;
    int proven = 0;
    hr_rng_seed(&rng, 7);
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);

    for (int i = 0; i < 80; i++) {
        hr_pos p;
        hr_mcts search;
        if (!random_position(&b, &p, 1 + i % 4, 9 + i % 5, &rng))
            continue;
        CHECK(hr_mcts_init(&search, &b, &p, nodes, 1u << 21, (uint64_t)i) ==
              HR_OK);
        CHECK(hr_mcts_set_table(&search, entries, 1u << 19) == HR_OK);
        hr_mcts_run(&search, 100000);
        if (hr_mcts_proven(&search) == HR_NOBODY)
            continue;
        proven++;

        hr_player winner;
        CHECK(hr_solver_winner(&s, &p, &winner, NULL) == HR_OK);
        CHECK(winner == hr_mcts_proven(&search));
    }
    printf("radius 2: %d positions proven by the tree search agree\n", proven);
    CHECK(proven > 30);
}

/**
 * @brief Solves the openings of radius 2.
 *
 * The expected winners were also found by a separate exhaustive search that is
 * not part of this repository.
 */
static void test_openings(void)
{
    static const hr_coord first[] = {{0, 0}, {1, 0}, {2, 0}, {1, 1}};
    static const int with_one_piece[] = {-1, 1, -1, 1};
    static hr_solver s;
    hr_board b;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&s, &b, table, ENTRIES) == HR_OK);

    printf("radius 2, final score with best play (empty board, then the four "
           "first moves):\n");
    for (int m = 1; m <= 3; m++) {
        hr_pos start;
        CHECK(hr_pos_init(&start, &b, m) == HR_OK);
        int difference = solved(&s, &start);
        CHECK(difference == 1);
        printf("  m=%d: %+d |", m, difference);
        for (int i = 0; i < 4; i++) {
            hr_pos p = start;
            CHECK(hr_pos_apply(&b, &p,
                               hr_action_place(hr_board_index(&b, first[i]))) ==
                  HR_OK);
            difference = solved(&s, &p);
            CHECK(difference == (m == 1 ? with_one_piece[i] : 1));
            printf(" %+d", difference);
        }
        printf("\n");
    }
}

/**
 * @brief Runs all tests.
 *
 * @return 0 on success; a failed check exits with status 1.
 */
int main(void)
{
    test_arguments();
    test_small_board();
    test_endgames();
    test_consistency();
    test_symmetry();
    test_limit();
    test_piece_counts();
    test_against_search();
    test_openings();
    printf("All solver tests passed (%ld checks), sizeof(hr_solver) = %zu "
           "bytes\n", checks, sizeof(hr_solver));
    return 0;
}
