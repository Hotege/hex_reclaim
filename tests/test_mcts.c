/**
 * @file test_mcts.c
 * @brief Tests of the Monte Carlo tree search.
 *
 * Proven results are compared with an exhaustive solver that shares only the
 * rules with the search: it tries every action code with hr_pos_apply() and
 * plays each line to the very end of the game. Searches are tested with and
 * without a transposition table, and after hr_mcts_advance(). The shared
 * search is tested here with one thread, and with several in test_parallel.c.
 */
#include "hexreclaim_mcts.h"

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

/** @brief Size of the node array shared by the tests. */
#define ARENA (1u << 21)

/** @brief Node array shared by the tests. */
static hr_mcts_node arena[ARENA];

/** @brief Size of the transposition table shared by the tests. */
#define ENTRIES (1u << 20)

/** @brief Transposition table shared by the tests. */
static hr_mcts_entry entries[ENTRIES];

/** @brief Most distinct moves of a position on a board of radius 8 or less. */
#define MOVES_8 (6 * 217)

/**
 * @brief Size of a node array that soon runs full, but holds the moves of any
 *        such position several times over.
 */
#define FEW_NODES (4 * (size_t)MOVES_8 + 1)

/* ============================================================ Exact solver */

/** @brief Base-2 logarithm of the size of the solver's hash table. */
#define MEMO_BITS 22
/** @brief Size of the solver's hash table. */
#define MEMO_SIZE (1u << MEMO_BITS)

/** @brief Keys of solved positions; 0 marks a free slot. */
static uint64_t memo_key[MEMO_SIZE];
/** @brief Winners of solved positions. */
static uint8_t memo_winner[MEMO_SIZE];
/** @brief Number of solved positions stored. */
static size_t memo_used;

/** @brief Forgets all results; needed when radius or piece count changes. */
static void solver_clear(void)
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
 * @brief Determines the winner with best play by trying everything.
 *
 * @param b A board of radius 2 or less.
 * @param p The position.
 * @return The winner, 0 or 1.
 */
static int solve(const hr_board *b, const hr_pos *p)
{
    if (hr_pos_is_over(p))
        return p->score[0] > p->score[1] ? 0 : 1;

    uint64_t key = position_key(b, p);
    size_t i = memo_slot(key);
    if (memo_key[i] == key)
        return memo_winner[i];

    int mover = p->turn, winner = 1 - mover;
    for (int a = 0; a < b->cells * HR_ACTIONS_PER_CELL; a++) {
        hr_pos next = *p;
        if (hr_pos_apply(b, &next, (hr_action)a) == HR_OK &&
            solve(b, &next) == mover) {
            winner = mover;
            break;
        }
    }

    CHECK(memo_used < MEMO_SIZE / 4 * 3);
    i = memo_slot(key); /* the recursion filled further slots */
    memo_key[i] = key;
    memo_winner[i] = (uint8_t)winner;
    memo_used++;
    return winner;
}

#include "tree_check.h"

/**
 * @brief Plays random moves from the start.
 *
 * @param b The board.
 * @param p Receives the position reached.
 * @param pieces Pieces per player.
 * @param plies Maximum number of moves; fewer if the winner becomes certain.
 * @param rng Random generator.
 */
static void random_position(const hr_board *b, hr_pos *p, int pieces,
                            int plies, hr_rng *rng)
{
    CHECK(hr_pos_init(p, b, pieces) == HR_OK);
    for (int i = 0; i < plies; i++) {
        hr_pos next = *p;
        hr_action a;
        CHECK(hr_pos_random_action(b, &next, rng, &a));
        CHECK(hr_pos_apply(b, &next, a) == HR_OK);
        if (hr_pos_decided(&next) != HR_NOBODY)
            break;
        *p = next;
    }
}

/* =============================================================== Advancing */

/** @brief State of one comparison of a tree before and after advancing. */
typedef struct {
    const hr_mcts_node *before; /**< Copy of the node array before. */
    const hr_mcts *after;       /**< The search after. */
    uint32_t *moved;   /**< Per old block start: its new place, 0 if unseen. */
    uint32_t *origin;  /**< Per new block start: its old place, 0 if unseen. */
    size_t nodes;      /**< Nodes seen in blocks. */
    long shared;       /**< Further references to blocks already seen. */
} comparison;

/**
 * @brief Checks that everything below a node survived unchanged.
 *
 * Blocks of children must correspond one to one, so that nodes share a block
 * after exactly if they did before.
 *
 * @param c Collected state.
 * @param old_node A node of the old tree.
 * @param new_node The node that took its place.
 */
static void compare_below(comparison *c, const hr_mcts_node *old_node,
                          const hr_mcts_node *new_node)
{
    CHECK(children_of(old_node) == children_of(new_node));
    if (children_of(old_node) == 0)
        return;

    uint32_t from = old_node->first_child, to = new_node->first_child;
    CHECK(to > 0 && to + children_of(new_node) <= c->after->used);
    if (c->moved[from] != 0 || c->origin[to] != 0) {
        CHECK(c->moved[from] == to && c->origin[to] == from);
        c->shared++;
        return;
    }
    c->moved[from] = to;
    c->origin[to] = from;
    c->nodes += children_of(old_node);

    for (unsigned i = 0; i < children_of(old_node); i++) {
        const hr_mcts_node *a = &c->before[from + i];
        const hr_mcts_node *b = &c->after->nodes[to + i];
        CHECK(action_of(a) == action_of(b) && a->visits == b->visits &&
              a->wins == b->wins && proof_in(a) == proof_in(b));
        compare_below(c, a, b);
    }
}

/**
 * @brief Advances a search and checks what is left of it.
 *
 * @param s The search.
 * @param a The move, which must not end the game.
 * @param[in,out] shared Counts the references to shared blocks that survived.
 */
static void advance_and_compare(hr_mcts *s, hr_action a, long *shared)
{
    static hr_mcts_node before[ARENA];
    uint32_t used = s->used;
    memcpy(before, s->nodes, used * sizeof *before);

    hr_pos next = s->root;
    CHECK(hr_pos_apply(&s->board, &next, a) == HR_OK);

    /* The child of the old root that leads to the same position. */
    const hr_mcts_node *child = NULL;
    for (unsigned i = 0; i < children_of(&before[0]); i++) {
        const hr_mcts_node *c = &before[before[0].first_child + i];
        hr_pos p = s->root;
        CHECK(hr_pos_apply(&s->board, &p, action_of(c)) == HR_OK);
        if (memcmp(&p, &next, sizeof p) == 0) {
            CHECK(child == NULL);
            child = c;
        }
    }
    CHECK(child != NULL);

    CHECK(hr_mcts_advance(s, a) == HR_OK);
    CHECK(memcmp(&s->root, &next, sizeof next) == 0);
    const hr_mcts_node *root = &s->nodes[0];
    CHECK(s->used <= s->capacity && children_of(root) > 0);
    CHECK(root->visits == child->visits && root->wins == child->wins);
    CHECK(hr_mcts_iterations(s) == child->visits);
    if (proof_in(child) != 0)
        CHECK(proof_in(root) == proof_in(child));

    if (children_of(child) == 0) {
        /* Nothing was below: the root was expanded, or shares a block. */
        if (s->table_size == 0) {
            CHECK(s->used == 1u + children_of(root));
            for (unsigned i = 0; i < children_of(root); i++)
                CHECK(s->nodes[1 + i].visits == 0);
        }
        return;
    }
    CHECK(s->used <= used);

    comparison c = {before, s, NULL, NULL, 0, 0};
    c.moved = calloc(used, sizeof *c.moved);
    c.origin = calloc(used, sizeof *c.origin);
    CHECK(c.moved != NULL && c.origin != NULL);
    compare_below(&c, child, root);
    CHECK(c.nodes + 1 == s->used); /* nothing else is left */
    free(c.moved);
    free(c.origin);
    *shared += c.shared;
}

/**
 * @brief Chooses a move to advance by that does not end the game.
 *
 * @param s The search.
 * @param rng Random generator.
 * @param[out] a Receives the move: often the recommended one, else any legal
 *               one, which may be another blocked direction than the listed
 *               one.
 * @return Zero if every move tried ends the game.
 */
static int choose_move(const hr_mcts *s, hr_rng *rng, hr_action *a)
{
    for (int attempt = 0; attempt < 200; attempt++) {
        hr_action action;
        if (attempt == 0 && hr_rng_below(rng, 2)) {
            action = hr_mcts_best(s).action;
        } else {
            action = (hr_action)hr_rng_below(
                rng, (uint32_t)s->board.cells * HR_ACTIONS_PER_CELL);
        }
        hr_pos next = s->root;
        if (hr_pos_apply(&s->board, &next, action) == HR_OK &&
            !hr_pos_is_over(&next)) {
            *a = action;
            return 1;
        }
    }
    return 0;
}

/** @brief Tests rejected calls of hr_mcts_advance(). */
static void test_advance_arguments(void)
{
    static hr_mcts_node copy[4096];
    hr_board b;
    hr_pos p;
    hr_mcts s, before;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    CHECK(hr_mcts_init(&s, &b, &p, arena, 4096, 1) == HR_OK);
    CHECK(hr_mcts_run(&s, 300) == 300);

    memcpy(&before, &s, sizeof s);
    memcpy(copy, arena, sizeof copy);
    CHECK(hr_mcts_advance(NULL, hr_action_place(0)) == HR_ERR_ARG);
    CHECK(hr_mcts_advance(&s, hr_action_place(19)) == HR_ERR_OFF_BOARD);
    CHECK(hr_mcts_advance(&s, hr_action_sweep(0, HR_E)) ==
          HR_ERR_NOT_OWN_PIECE);
    CHECK(memcmp(&s, &before, sizeof s) == 0);
    CHECK(memcmp(copy, arena, sizeof copy) == 0);

    /* The last empty cell: the game would be over. */
    for (int c = 0; c < 18; c++) {
        hr_action a = hr_action_place(c);
        if (hr_pos_apply(&b, &p, a) != HR_OK) {
            /* Out of pieces: sweep to get one back. */
            hr_action list[HR_MAX_MOVES];
            CHECK(hr_pos_actions(&b, &p, list, HR_MAX_MOVES) > 0);
            int d = 0;
            while (hr_pos_ray_length(&b, &p, hr_action_cell(list[0]),
                                     (hr_dir)d) > 0)
                d++;
            CHECK(hr_pos_apply(&b, &p, hr_action_sweep(
                      hr_action_cell(list[0]), (hr_dir)d)) == HR_OK);
            c--;
        }
        if (p.empty_count == 1)
            break;
    }
    CHECK(p.empty_count == 1);
    if (p.in_hand[p.turn] > 0) {
        int last = 0;
        while (!hr_set_has(p.empty, last))
            last++;
        CHECK(hr_mcts_init(&s, &b, &p, arena, 4096, 1) == HR_OK);
        hr_mcts_run(&s, 100);
        memcpy(&before, &s, sizeof s);
        CHECK(hr_mcts_advance(&s, hr_action_place(last)) == HR_ERR_GAME_OVER);
        CHECK(memcmp(&s, &before, sizeof s) == 0);
    }

    /* An array that cannot hold the moves of the new position. */
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    CHECK(hr_pos_apply(&b, &p, hr_action_place(0)) == HR_OK);
    size_t moves = hr_pos_actions(&b, &p, NULL, 0);
    CHECK(moves == 18);
    CHECK(hr_mcts_init(&s, &b, &p, arena, moves + 1, 1) == HR_OK);
    memcpy(&before, &s, sizeof s);
    /* After P1 places, P0 has 17 placements and four distinct sweeps. */
    CHECK(hr_mcts_advance(&s, hr_action_place(9)) == HR_ERR_ARG);
    CHECK(memcmp(&s, &before, sizeof s) == 0);
    CHECK(hr_mcts_init(&s, &b, &p, arena, 22, 1) == HR_OK);
    CHECK(hr_mcts_advance(&s, hr_action_place(9)) == HR_OK);
    CHECK(s.used == 22 && children_of(&s.nodes[0]) == 21);
    CHECK(hr_mcts_run(&s, 100) == 100);
}

/** @brief Plays whole games with a search that is advanced after each move. */
static void test_advance(void)
{
    static const int sizes[][2] = {{1, 2}, {2, 3}, {3, 6}, {4, 6}, {5, 12},
                                   {8, 255}};
    static const size_t capacities[] = {0, 1, 7, 64, ENTRIES};
    hr_rng rng;
    long shared = 0, moves = 0;
    hr_rng_seed(&rng, 8);
    known = 0;

    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        hr_board b;
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        /* Large and small arrays, without and with tables. */
        for (int round = 0; round < 10; round++) {
            size_t table = capacities[round % 5];
            int full = round >= 5;
            size_t nodes = full ? FEW_NODES : ARENA;
            hr_pos p;
            hr_mcts s;
            CHECK(hr_pos_init(&p, &b, sizes[k][1]) == HR_OK);
            CHECK(hr_mcts_init(&s, &b, &p, arena, nodes, k * 10 + round) ==
                  HR_OK);
            if (table != 0)
                CHECK(hr_mcts_set_table(&s, entries, table) == HR_OK);

            for (int ply = 0; ply < 60; ply++) {
                uint32_t budget =
                    ply % 7 == 3 ? 0 : 1 + hr_rng_below(&rng, 3000);
                hr_mcts_run(&s, budget);
                advanced = ply > 0 ? 2 : 0;
                if (table != 0)
                    check_graph(&s, &s.root, full, 0, 0);
                else
                    check_node(&s, 0, &s.root, full, 0);

                hr_action a;
                if (!choose_move(&s, &rng, &a))
                    break;
                advance_and_compare(&s, a, &shared);
                moves++;
                advanced = 1; /* all nodes must be in use now */
                if (table != 0)
                    check_graph(&s, &s.root, full, 0, 0);
                else
                    check_node(&s, 0, &s.root, full, 0);
            }
            advanced = 0;
        }
    }
    printf("advanced %ld times, %ld references to shared moves survived\n",
           moves, shared);
    CHECK(moves > 1500 && shared > 200);
    CHECK(known > 1000); /* the table was checked after advancing, too */
}

/** @brief Compares advanced searches with the solver until the game is over. */
static void test_advance_exact(void)
{
    hr_rng rng;
    long positions = 0;
    hr_rng_seed(&rng, 9);

    for (int radius = 1; radius <= 2; radius++) {
        hr_board b;
        CHECK(hr_board_init(&b, radius) == HR_OK);
        for (int m = 1; m <= 3; m++) {
            solver_clear();
            for (int g = 0; g < 60; g++) {
                hr_pos p;
                hr_mcts s;
                random_position(&b, &p, m,
                                radius == 1 ? 2
                                            : 12 + (int)hr_rng_below(&rng, 20),
                                &rng);
                if (hr_pos_decided(&p) != HR_NOBODY ||
                    (radius == 2 && p.empty_count > 7))
                    continue;
                CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, (uint64_t)g) ==
                      HR_OK);
                if (g % 3 != 0)
                    CHECK(hr_mcts_set_table(&s, entries,
                                            g % 3 == 1 ? ENTRIES : 5) == HR_OK);
                for (;;) {
                    int truth = solve(&b, &s.root);
                    /* Short runs leave something to prove later. */
                    hr_mcts_run(&s, g % 2 ? 50 : 2000000);
                    advanced = 2;
                    if (s.table_size != 0)
                        check_graph(&s, &s.root, 0, 1, 0);
                    else
                        check_node(&s, 0, &s.root, 0, 1);
                    positions++;
                    if (g % 2 == 0) {
                        CHECK(hr_mcts_proven(&s) == (hr_player)truth);
                        if (truth == s.root.turn) {
                            hr_pos next = s.root;
                            CHECK(hr_pos_apply(&b, &next,
                                               hr_mcts_best(&s).action) ==
                                  HR_OK);
                            CHECK(solve(&b, &next) == truth);
                        }
                    }
                    hr_action a;
                    long unused = 0;
                    if (!choose_move(&s, &rng, &a))
                        break;
                    advance_and_compare(&s, a, &unused);
                }
                advanced = 0;
            }
        }
    }
    printf("%ld advanced positions agree with the solver\n", positions);
    CHECK(positions > 500);
}

/* ============================================================ Test cases */

/** @brief Tests rejected arguments and the smallest node arrays. */
static void test_init(void)
{
    hr_board b, other;
    hr_pos p, over;
    hr_mcts s, before;
    hr_rng rng;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_board_init(&other, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    over = p;
    hr_rng_seed(&rng, 1);
    hr_pos_playout(&b, &over, &rng, HR_PLAY_TO_END);

    memset(&s, 0xAA, sizeof s);
    memcpy(&before, &s, sizeof s);
    CHECK(hr_mcts_init(NULL, &b, &p, arena, ARENA, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, NULL, &p, arena, ARENA, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &b, NULL, arena, ARENA, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &b, &p, NULL, ARENA, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &other, &p, arena, ARENA, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &b, &p, arena, 19, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &b, &p, arena, 0, 1) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s, &b, &over, arena, ARENA, 1) == HR_ERR_GAME_OVER);
    CHECK(memcmp(&s, &before, sizeof s) == 0);

    /* Just enough room for the root and its children. */
    CHECK(hr_mcts_init(&s, &b, &p, arena, 20, 1) == HR_OK);
    CHECK(hr_mcts_iterations(&s) == 0);
    CHECK(hr_mcts_proven(&s) == HR_NOBODY);
    CHECK(hr_mcts_moves(&s, NULL, 0) == 19);
    CHECK(hr_mcts_best(&s).visits == 0);
    CHECK(hr_mcts_run(&s, 0) == 0);
    CHECK(hr_mcts_run(&s, 500) == 500);
    CHECK(s.used == 20 && hr_mcts_iterations(&s) == 500);
    check_node(&s, 0, &p, 1, 0);

    hr_mcts_move moves[3];
    moves[2].action = 999;
    CHECK(hr_mcts_moves(&s, moves, 2) == 19);
    CHECK(moves[2].action == 999);

    /* The same moves, one at a time. */
    hr_mcts_move all[19];
    CHECK(hr_mcts_moves(&s, all, 19) == 19);
    for (size_t i = 0; i < 19; i++) {
        hr_mcts_move one = hr_mcts_move_at(&s, i);
        CHECK(one.action == all[i].action && one.visits == all[i].visits &&
              one.wins == all[i].wins && one.proven == all[i].proven);
    }

    /* A table is only accepted before the first iteration. */
    entries[0].key = 12345;
    memcpy(&before, &s, sizeof s);
    CHECK(hr_mcts_set_table(&s, entries, ENTRIES) == HR_ERR_ARG);
    CHECK(memcmp(&s, &before, sizeof s) == 0);
    CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, 1) == HR_OK);
    memcpy(&before, &s, sizeof s);
    CHECK(hr_mcts_set_table(NULL, entries, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_mcts_set_table(&s, NULL, ENTRIES) == HR_ERR_ARG);
    CHECK(hr_mcts_set_table(&s, entries, 0) == HR_ERR_ARG);
    CHECK(memcmp(&s, &before, sizeof s) == 0);
    CHECK(entries[0].key == 12345);
    CHECK(hr_mcts_set_table(&s, entries, 1) == HR_OK);
    CHECK(entries[0].key == 0 && entries[0].first_child == 0);
    CHECK(hr_mcts_run(&s, 500) == 500);
    check_graph(&s, &p, 0, 0, 0);
}

/** @brief Checks searches with transposition tables of various sizes. */
static void test_tables(void)
{
    static const int sizes[][2] = {{1, 2}, {2, 3}, {3, 6}, {4, 6}, {5, 12},
                                   {8, 255}};
    static const size_t capacities[] = {1, 7, 64, ENTRIES};
    hr_rng rng;
    long shared = 0;
    hr_rng_seed(&rng, 7);

    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        hr_board b;
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        for (int stage = 0; stage < 4; stage++) {
            hr_pos p;
            hr_mcts s;
            random_position(&b, &p, sizes[k][1], stage * b.cells / 3, &rng);
            size_t moves = hr_pos_actions(&b, &p, NULL, 0);

            for (int t = 0; t < 4; t++) {
                size_t cap = capacities[t];
                CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, k) == HR_OK);
                if (stage % 2)
                    s.playout = hr_pos_playout;
                CHECK(hr_mcts_set_table(&s, entries, cap) == HR_OK);
                uint32_t done = hr_mcts_run(&s, 3000);
                CHECK(done == 3000 || hr_mcts_proven(&s) != HR_NOBODY);
                long found = check_graph(&s, &p, 0, 0, cap == ENTRIES);
                if (cap == ENTRIES)
                    shared += found;

                size_t small = 3 * moves + 1;
                CHECK(hr_mcts_init(&s, &b, &p, arena, small, k) == HR_OK);
                CHECK(hr_mcts_set_table(&s, entries, cap) == HR_OK);
                hr_mcts_run(&s, 3000);
                CHECK(s.used <= small);
                check_graph(&s, &p, 1, 0, 0);
            }
        }
    }
    CHECK(shared > 200);

    /* In a longer search many positions are reached in more than one way. */
    hr_board b;
    hr_pos p;
    hr_mcts s;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, 1) == HR_OK);
    CHECK(hr_mcts_set_table(&s, entries, ENTRIES) == HR_OK);
    CHECK(hr_mcts_run(&s, 50000) == 50000);
    long again = check_graph(&s, &p, 0, 0, 1);
    CHECK(again > 500);
    printf("radius 2, 50000 iterations: %ld nodes share the children of "
           "another\n", again);
}

/** @brief Checks trees grown on boards of various sizes. */
static void test_trees(void)
{
    static const int sizes[][2] = {{1, 2}, {2, 3}, {3, 6}, {4, 6}, {5, 12},
                                   {8, 255}};
    hr_rng rng;
    hr_rng_seed(&rng, 2);

    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        hr_board b;
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        for (int stage = 0; stage < 4; stage++) {
            hr_pos p;
            hr_mcts s;
            random_position(&b, &p, sizes[k][1], stage * b.cells / 3, &rng);
            size_t moves = hr_pos_actions(&b, &p, NULL, 0);

            CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, k + 10) == HR_OK);
            if (stage % 2)
                s.playout = hr_pos_playout;
            uint32_t done = hr_mcts_run(&s, 3000);
            CHECK(done == hr_mcts_iterations(&s));
            CHECK(done == 3000 || hr_mcts_proven(&s) != HR_NOBODY);
            CHECK(s.used < ARENA - MOVES_8);
            check_node(&s, 0, &p, 0, 0);

            /* A nearly full array stops the growth, not the search. */
            size_t small = 3 * moves + 1;
            CHECK(hr_mcts_init(&s, &b, &p, arena, small, k) == HR_OK);
            done = hr_mcts_run(&s, 3000);
            CHECK(done == 3000 || hr_mcts_proven(&s) != HR_NOBODY);
            CHECK(s.used <= small);
            check_node(&s, 0, &p, 1, 0);
        }
    }
}

/** @brief Tests positions whose winner is certain before the game is over. */
static void test_decided_root(void)
{
    hr_board b;
    hr_rng rng;
    int found = 0;
    hr_rng_seed(&rng, 6);
    CHECK(hr_board_init(&b, 2) == HR_OK);

    for (int g = 0; g < 500 && found < 50; g++) {
        hr_pos p;
        hr_mcts s;
        CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
        hr_player winner = hr_pos_playout(&b, &p, &rng, HR_PLAY_TO_DECIDED);
        if (hr_pos_is_over(&p))
            continue;
        found++;

        CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, (uint64_t)g) == HR_OK);
        CHECK(hr_mcts_proven(&s) == winner);
        CHECK(hr_mcts_run(&s, 100) == 0);
        CHECK(hr_mcts_iterations(&s) == 0);
        check_node(&s, 0, &p, 0, 0);

        hr_pos next = p;
        CHECK(hr_pos_apply(&b, &next, hr_mcts_best(&s).action) == HR_OK);
    }
    CHECK(found == 50);
}

/**
 * @brief Compares the statistics of two searches.
 *
 * @param x One search.
 * @param y The other.
 * @return Non-zero if all root moves have equal statistics.
 */
static int same_results(const hr_mcts *x, const hr_mcts *y)
{
    static hr_mcts_move a[HR_MAX_MOVES], b[HR_MAX_MOVES];
    size_t count = hr_mcts_moves(x, a, HR_MAX_MOVES);
    if (hr_mcts_moves(y, b, HR_MAX_MOVES) != count)
        return 0;
    for (size_t i = 0; i < count; i++)
        if (a[i].action != b[i].action || a[i].visits != b[i].visits ||
            a[i].wins != b[i].wins || a[i].proven != b[i].proven)
            return 0;
    return 1;
}

/** @brief Tests that a search depends only on its inputs. */
static void test_reproducible(void)
{
    static hr_mcts_node second[1u << 18];
    hr_board b;
    hr_pos p;
    hr_mcts x, y;
    CHECK(hr_board_init(&b, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 4) == HR_OK);

    CHECK(hr_mcts_init(&x, &b, &p, arena, 1u << 18, 7) == HR_OK);
    CHECK(hr_mcts_init(&y, &b, &p, second, 1u << 18, 7) == HR_OK);
    hr_mcts_run(&x, 4000);
    for (int i = 0; i < 40; i++) /* batches make no difference */
        hr_mcts_run(&y, 100);
    CHECK(same_results(&x, &y));

    CHECK(hr_mcts_init(&y, &b, &p, second, 1u << 18, 8) == HR_OK);
    hr_mcts_run(&y, 4000);
    CHECK(!same_results(&x, &y));

    /* The same with tables, which hold earlier contents. */
    static hr_mcts_entry other[ENTRIES];
    memset(other, 0xAA, sizeof other);
    CHECK(hr_mcts_init(&x, &b, &p, arena, 1u << 18, 7) == HR_OK);
    CHECK(hr_mcts_init(&y, &b, &p, second, 1u << 18, 7) == HR_OK);
    CHECK(hr_mcts_set_table(&x, entries, ENTRIES) == HR_OK);
    CHECK(hr_mcts_set_table(&y, other, ENTRIES) == HR_OK);
    hr_mcts_run(&x, 4000);
    for (int i = 0; i < 40; i++)
        hr_mcts_run(&y, 100);
    CHECK(same_results(&x, &y));
}

/** @brief Calls of counted_playout() so far. */
static long playout_calls;

/**
 * @brief A playout that checks how it is called and always lets P0 win.
 *
 * @param board The board.
 * @param pos Position to play from.
 * @param rng Random generator.
 * @param stop When to stop.
 * @return ::HR_P0.
 */
static hr_player counted_playout(const hr_board *board, hr_pos *pos,
                                 hr_rng *rng, hr_playout_stop stop)
{
    CHECK(board->radius == pos->radius && rng != NULL);
    CHECK(stop == HR_PLAY_TO_DECIDED);
    CHECK(hr_pos_decided(pos) == HR_NOBODY);
    playout_calls++;
    hr_pos_playout(board, pos, rng, HR_PLAY_TO_END); /* may change pos */
    return HR_P0;
}

/** @brief Tests that the search plays out games as it is told to. */
static void test_playout_choice(void)
{
    static hr_mcts_node second[1u << 18];
    hr_board b;
    hr_pos p;
    hr_mcts x, y;
    CHECK(hr_board_init(&b, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 4) == HR_OK);

    CHECK(hr_mcts_init(&x, &b, &p, arena, 1u << 18, 7) == HR_OK);
    CHECK(x.playout == hr_pos_sweeping_playout);
    CHECK(hr_mcts_init(&y, &b, &p, second, 1u << 18, 7) == HR_OK);
    y.playout = hr_pos_playout;
    hr_mcts_run(&x, 4000);
    hr_mcts_run(&y, 4000);
    CHECK(!same_results(&x, &y));
    check_node(&y, 0, &p, 0, 0);

    /* The result of the playout is what counts, for the player concerned. */
    CHECK(hr_mcts_init(&x, &b, &p, arena, 1u << 18, 7) == HR_OK);
    x.playout = counted_playout;
    playout_calls = 0;
    CHECK(hr_mcts_run(&x, 2000) == 2000);
    CHECK(playout_calls == 2000);
    static hr_mcts_move moves[HR_MAX_MOVES];
    size_t count = hr_mcts_moves(&x, moves, HR_MAX_MOVES);
    for (size_t i = 0; i < count; i++)
        CHECK(moves[i].wins == moves[i].visits);
    check_node(&x, 0, &p, 0, 0);

    /* It may be changed between runs. */
    x.playout = hr_pos_sweeping_playout;
    CHECK(hr_mcts_run(&x, 2000) == 2000);
    CHECK(playout_calls == 2000);
    check_node(&x, 0, &p, 0, 0);
}

/**
 * @brief Checks that two searches have grown the same tree and table.
 *
 * @param x One search.
 * @param y The other.
 */
static void check_same_tree(const hr_mcts *x, const hr_mcts *y)
{
    CHECK(x->used == y->used);
    CHECK(memcmp(x->nodes, y->nodes, x->used * sizeof *x->nodes) == 0);
    CHECK(x->table_size == y->table_size);
    for (uint32_t i = 0; i < x->table_size; i++) {
        CHECK(x->table[i].first_child == y->table[i].first_child);
        if (x->table[i].first_child != 0)
            CHECK(x->table[i].key == y->table[i].key &&
                  x->table[i].children == y->table[i].children);
    }
}

/** @brief Tests that one thread sharing a search does what a search does. */
static void test_shared_one_thread(void)
{
    static const int sizes[][2] = {{1, 2}, {2, 3}, {3, 6}, {4, 6}, {5, 12},
                                   {8, 255}};
    static const size_t capacities[] = {0, 1, 64, ENTRIES};
    static hr_mcts_node second[ARENA];
    static hr_mcts_entry other[ENTRIES];
    hr_rng rng;
    long runs = 0;
    hr_rng_seed(&rng, 11);

    if (!hr_mcts_shared_supported()) {
        hr_board b;
        hr_pos p;
        hr_mcts s, before;
        hr_rng own = rng;
        CHECK(hr_board_init(&b, 2) == HR_OK);
        CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
        CHECK(hr_mcts_init(&s, &b, &p, arena, 4096, 1) == HR_OK);
        memcpy(&before, &s, sizeof s);
        CHECK(hr_mcts_run_shared(&s, &own, 100) == 0);
        CHECK(memcmp(&s, &before, sizeof s) == 0 && own.state == rng.state);
        printf("threads cannot share a search on this build\n");
        return;
    }

    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        hr_board b;
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        for (int round = 0; round < 8; round++) {
            size_t table = capacities[round % 4];
            size_t nodes = round < 4 ? ARENA : FEW_NODES;
            hr_pos p;
            hr_mcts x, y;
            random_position(&b, &p, sizes[k][1], (int)hr_rng_below(&rng, 12),
                            &rng);
            CHECK(hr_mcts_init(&x, &b, &p, arena, nodes, k + round) == HR_OK);
            CHECK(hr_mcts_init(&y, &b, &p, second, nodes, k + round) ==
                  HR_OK);
            if (table != 0) {
                CHECK(hr_mcts_set_table(&x, entries, table) == HR_OK);
                CHECK(hr_mcts_set_table(&y, other, table) == HR_OK);
            }

            for (int ply = 0; ply < 12; ply++) {
                uint32_t budget = hr_rng_below(&rng, 5000);
                /* The generator given is used, not that of the search. */
                uint64_t untouched = y.rng.state;
                hr_rng own = y.rng;
                CHECK(hr_mcts_run(&x, budget) ==
                      hr_mcts_run_shared(&y, &own, budget));
                CHECK(y.rng.state == untouched && own.state == x.rng.state);
                y.rng = own;
                check_same_tree(&x, &y);
                runs++;
                if (table == 0) {
                    advanced = ply > 0 ? 2 : 0;
                    check_tree(&y, &y.root, nodes != ARENA, 0);
                    advanced = 0;
                }

                hr_action a;
                if (!choose_move(&x, &rng, &a))
                    break;
                CHECK(hr_mcts_advance(&x, a) == HR_OK);
                CHECK(hr_mcts_advance(&y, a) == HR_OK);
                check_same_tree(&x, &y);
            }
        }
    }
    CHECK(runs > 200);

    /* A full visit count stops both. */
    hr_board b;
    hr_pos p;
    hr_mcts s;
    CHECK(hr_board_init(&b, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 4) == HR_OK);
    for (int shared = 0; shared < 2; shared++) {
        CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, 1) == HR_OK);
        arena[0].visits = UINT32_MAX - 3;
        hr_rng own = s.rng;
        CHECK((shared ? hr_mcts_run_shared(&s, &own, 10)
                      : hr_mcts_run(&s, 10)) == 3);
        CHECK(hr_mcts_iterations(&s) == UINT32_MAX);
        CHECK((shared ? hr_mcts_run_shared(&s, &own, 10)
                      : hr_mcts_run(&s, 10)) == 0);
        CHECK(hr_mcts_iterations(&s) == UINT32_MAX);
    }

    /* A proven root takes no iteration and no random number. */
    CHECK(hr_board_init(&b, 1) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 2) == HR_OK);
    CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA, 1) == HR_OK);
    hr_mcts_run(&s, UINT32_MAX);
    CHECK(hr_mcts_proven(&s) != HR_NOBODY);
    uint32_t iterations = hr_mcts_iterations(&s);
    hr_rng own = rng;
    CHECK(hr_mcts_run_shared(&s, &own, 10) == 0);
    CHECK(own.state == rng.state && hr_mcts_iterations(&s) == iterations);
}

/** @brief Counters of the comparisons with the solver. */
typedef struct {
    int won;  /**< Positions won by the player to move. */
    int lost; /**< Positions lost by the player to move. */
} tally;

/** @brief Table sizes used in turn by check_exact(); 0 means no table. */
static const size_t EXACT_TABLES[] = {0, ENTRIES, 0, 5};

/**
 * @brief A visited, unproven node whose position is over, as equal hashes can
 *        cause, is proven and not expanded.
 */
static void test_over_leaf(void)
{
    hr_board b;
    hr_rng rng;
    int found = 0;
    hr_rng_seed(&rng, 10);
    CHECK(hr_board_init(&b, 1) == HR_OK);

    for (int g = 0; g < 100000 && found < 100; g++) {
        hr_pos p, over;
        hr_mcts s;
        CHECK(hr_pos_init(&p, &b, 2) == HR_OK);
        random_position(&b, &p, 2, 1 + (int)hr_rng_below(&rng, 8), &rng);
        if (hr_pos_decided(&p) != HR_NOBODY)
            continue;
        uint32_t n = (uint32_t)hr_pos_actions(&b, &p, NULL, 0);
        /* No room beyond the root and its children. */
        CHECK(hr_mcts_init(&s, &b, &p, arena, n + 1, (uint64_t)g) == HR_OK);

        uint32_t target = 0;
        for (uint32_t i = 1; i <= n && target == 0; i++) {
            over = p;
            CHECK(hr_pos_apply(&b, &over, action_of(&arena[i])) == HR_OK);
            if (hr_pos_is_over(&over))
                target = i;
        }
        if (target == 0)
            continue;
        found++;

        /* Make it the only child worth a visit, as if visited before. */
        arena[0].visits = n;
        for (uint32_t i = 1; i <= n; i++) {
            arena[i].visits = 1;
            if (i != target)
                arena[i].info |= (1u + (unsigned)(p.turn ^ 1))
                                 << HR_MCTS_INFO_PROVEN_SHIFT;
        }
        hr_mcts_node untouched;
        memset(&arena[n + 1], 0x5A, sizeof untouched);
        memcpy(&untouched, &arena[n + 1], sizeof untouched);

        CHECK(hr_mcts_run(&s, 1) == 1);
        CHECK(s.used == n + 1);
        CHECK(arena[target].visits == 2);
        CHECK(children_of(&arena[target]) == 0);
        CHECK(proof_in(&arena[target]) ==
              1u + (unsigned)hr_pos_decided(&over));
        CHECK(memcmp(&arena[n + 1], &untouched, sizeof untouched) == 0);
    }
    CHECK(found == 100);
}

/**
 * @brief Searches a position until it is proven and compares with the solver.
 *
 * @param b A board of radius 2 or less.
 * @param p A position in progress.
 * @param seed Seed of the search.
 * @param t Counters to update.
 */
static void check_exact(const hr_board *b, const hr_pos *p, uint64_t seed,
                        tally *t)
{
    hr_mcts s;
    int truth = solve(b, p);
    size_t cap = EXACT_TABLES[(t->won + t->lost) % 4];

    /*
     * Without a table, with a large one, and with a very small one; first with
     * sweeping playouts, then with uniform ones.
     */
    for (int round = 0; round < 2; round++, cap = ENTRIES) {
        CHECK(hr_mcts_init(&s, b, p, arena, ARENA, seed) == HR_OK);
        if (round == 1)
            s.playout = hr_pos_playout;
        if (cap != 0)
            CHECK(hr_mcts_set_table(&s, entries, cap) == HR_OK);
        hr_mcts_run(&s, 2000000);
        CHECK(hr_mcts_proven(&s) == (hr_player)truth);
        int full = s.used > ARENA - MOVES_8;
        if (cap != 0)
            check_graph(&s, p, full, 1, cap == ENTRIES);
        else
            check_node(&s, 0, p, full, 1);

        hr_mcts_move best = hr_mcts_best(&s);
        hr_pos next = *p;
        CHECK(hr_pos_apply(b, &next, best.action) == HR_OK);
        if (truth == p->turn) /* the recommended move keeps the win */
            CHECK(solve(b, &next) == truth);
    }
    if (truth == p->turn)
        t->won++;
    else
        t->lost++;
}

/** @brief Compares the search with the solver on the board of radius 1. */
static void test_exact_small(void)
{
    hr_board b;
    tally t = {0, 0};
    hr_rng rng;
    hr_rng_seed(&rng, 3);
    CHECK(hr_board_init(&b, 1) == HR_OK);

    printf("radius 1, winner with best play:");
    for (int m = 1; m <= 7; m++) {
        hr_pos p;
        solver_clear();
        CHECK(hr_pos_init(&p, &b, m) == HR_OK);
        printf(" m=%d P%d", m, solve(&b, &p));
        check_exact(&b, &p, (uint64_t)m, &t);
        for (int i = 0; i < 300; i++) {
            random_position(&b, &p, m, (int)hr_rng_below(&rng, 12), &rng);
            if (hr_pos_decided(&p) == HR_NOBODY)
                check_exact(&b, &p, (uint64_t)i, &t);
        }
    }
    printf("\nradius 1: %d won and %d lost positions agree\n", t.won, t.lost);
    CHECK(t.won > 100 && t.lost > 100);
}

/** @brief Compares the search with the solver on endgames of radius 2. */
static void test_exact_endgames(void)
{
    hr_board b;
    tally t = {0, 0};
    hr_rng rng;
    hr_rng_seed(&rng, 4);
    CHECK(hr_board_init(&b, 2) == HR_OK);

    for (int m = 1; m <= 3; m++) {
        solver_clear();
        for (int found = 0; found < 100;) {
            hr_pos p;
            random_position(&b, &p, m, 4 + (int)hr_rng_below(&rng, 30), &rng);
            if (hr_pos_decided(&p) != HR_NOBODY || p.empty_count > 7)
                continue;
            check_exact(&b, &p, (uint64_t)found, &t);
            found++;
        }
    }
    printf("radius 2 endgames: %d won and %d lost positions agree\n", t.won,
           t.lost);
    CHECK(t.won > 30 && t.lost > 30);
}

/** @brief Tests that the search plays far better than random moves. */
static void test_against_random(void)
{
    hr_board b;
    hr_rng rng;
    int wins = 0;
    const int games = 40;
    hr_rng_seed(&rng, 5);
    CHECK(hr_board_init(&b, 2) == HR_OK);

    for (int g = 0; g < games; g++) {
        hr_pos p;
        int searcher = g % 2;
        CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
        while (!hr_pos_is_over(&p)) {
            hr_action a;
            if (p.turn == searcher) {
                hr_mcts s;
                CHECK(hr_mcts_init(&s, &b, &p, arena, ARENA,
                                   hr_rng_next(&rng)) == HR_OK);
                if (g % 4 < 2)
                    CHECK(hr_mcts_set_table(&s, entries, ENTRIES) == HR_OK);
                hr_mcts_run(&s, 2000);
                a = hr_mcts_best(&s).action;
            } else {
                CHECK(hr_pos_random_action(&b, &p, &rng, &a));
            }
            CHECK(hr_pos_apply(&b, &p, a) == HR_OK);
        }
        wins += hr_pos_decided(&p) == (hr_player)searcher;
    }
    printf("search against random moves: %d of %d games won\n", wins, games);
    CHECK(wins >= 38);
}

#if HR_MAX_RADIUS > 8
/**
 * @brief Tests searches on boards that only a larger ::HR_MAX_RADIUS allows,
 *        with more than 255 cells and pieces and with actions and numbers of
 *        moves that need more than 11 bits.
 */
static void test_large_boards(void)
{
    static const int radii[] = {HR_MAX_RADIUS < 10 ? 9 : 10, HR_MAX_RADIUS};
    static const int pieces[] = {3, 300};
    static hr_mcts_node second[ARENA];
    static hr_mcts_entry other[ENTRIES];
    static hr_mcts x, y;
    static hr_board b;
    hr_rng rng;
    long shared = 0;
    int widest = 0;
    hr_rng_seed(&rng, 12);

    for (int k = 0; k < 8; k++) {
        int n = radii[k % 2], m = pieces[k / 2 % 2];
        size_t table = k < 4 ? 0 : ENTRIES;
        uint32_t budget = n <= 10 ? 3000 : 300;
        hr_pos p;
        CHECK(hr_board_init(&b, n) == HR_OK);
        /* From the start, so that the root has many moves. */
        random_position(&b, &p, m, k, &rng);
        CHECK(hr_mcts_init(&x, &b, &p, arena, ARENA, (uint64_t)k) == HR_OK);
        CHECK(hr_mcts_init(&y, &b, &p, second, ARENA, (uint64_t)k) == HR_OK);
        if (table != 0) {
            CHECK(hr_mcts_set_table(&x, entries, table) == HR_OK);
            CHECK(hr_mcts_set_table(&y, other, table) == HR_OK);
        }
        CHECK(children_of(&x.nodes[0]) == hr_pos_actions(&b, &p, NULL, 0));
        for (unsigned i = 0; i < children_of(&x.nodes[0]); i++) {
            int a = hr_mcts_move_at(&x, i).action;
            if (a > widest)
                widest = a;
        }

        for (int ply = 0; ply < 4; ply++) {
            CHECK(hr_mcts_run(&x, budget) == budget);
            if (hr_mcts_shared_supported()) {
                hr_rng own = y.rng;
                CHECK(hr_mcts_run_shared(&y, &own, budget) == budget);
                y.rng = own;
                check_same_tree(&x, &y);
            } else {
                CHECK(hr_mcts_run(&y, budget) == budget);
            }
            advanced = ply > 0 ? 2 : 0;
            if (table != 0)
                check_graph(&x, &x.root, 1, 0, 0);
            else
                check_node(&x, 0, &x.root, 1, 0);

            /*
             * One of the moves of the root, often the recommended one. Few
             * of all action codes are legal once the hands are empty.
             */
            uint32_t moves = (uint32_t)hr_mcts_moves(&x, NULL, 0);
            hr_action a = hr_rng_below(&rng, 2)
                              ? hr_mcts_best(&x).action
                              : hr_mcts_move_at(&x, hr_rng_below(&rng, moves))
                                    .action;
            advance_and_compare(&x, a, &shared);
            CHECK(hr_mcts_advance(&y, a) == HR_OK);
            check_same_tree(&x, &y);
            advanced = 1;
            if (table != 0)
                check_graph(&x, &x.root, 1, 0, 0);
            else
                check_node(&x, 0, &x.root, 1, 0);
        }
        advanced = 0;
    }
#if HR_MAX_RADIUS >= 10
    CHECK(widest > 2047); /* a board of radius 9 has no such action */
#else
    (void)widest;
#endif
}
#endif

/**
 * @brief Runs all tests.
 *
 * @return 0 on success; a failed check exits with status 1.
 */
int main(void)
{
    test_init();
    test_trees();
    test_tables();
    test_decided_root();
    test_reproducible();
    test_playout_choice();
    test_over_leaf();
    test_exact_small();
    test_exact_endgames();
    test_advance_arguments();
    test_advance();
    test_advance_exact();
    test_shared_one_thread();
#if HR_MAX_RADIUS > 8
    test_large_boards();
#endif
    test_against_random();
    printf("All search tests passed (%ld checks), "
           "sizeof(hr_mcts_node) = %zu bytes\n",
           checks, sizeof(hr_mcts_node));
    return 0;
}
