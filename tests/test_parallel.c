/**
 * @file test_parallel.c
 * @brief Tests of the parallel random games and searches.
 *
 * Threads must not change results: random games give the same counts with any
 * number of threads, and searches run side by side do what they do alone. Run
 * under ThreadSanitizer to look for data races.
 */
#include "hexreclaim_parallel.h"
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

/** @brief Number of searches used by the tests. */
#define SEARCHES 8
/** @brief Nodes of each search. */
#define NODES (1u << 18)
/** @brief Table entries of each search. */
#define ENTRIES (1u << 16)

/** @brief Node arrays of the searches run side by side. */
static hr_mcts_node nodes[SEARCHES][NODES];
/** @brief Their tables. */
static hr_mcts_entry tables[SEARCHES][ENTRIES];
/** @brief Node arrays of the searches run alone. */
static hr_mcts_node alone_nodes[SEARCHES][NODES];
/** @brief Their tables. */
static hr_mcts_entry alone_tables[SEARCHES][ENTRIES];

/**
 * @brief Plays random moves from the start while the winner is open.
 *
 * @param b The board.
 * @param p Receives the position reached.
 * @param pieces Pieces per player.
 * @param plies Maximum number of moves.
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

/** @brief Tests the random games. */
static void test_playouts(void)
{
    static const uint64_t counts[] = {0, 1, 1023, 1024, 1025, 5000, 100000};
    static const unsigned threads[] = {1, 2, 3, 7, 64,
                                       HR_PARALLEL_MAX_THREADS};
    static const int sizes[][2] = {{2, 3}, {3, 6}, {8, 20}};
    hr_board b, other;
    hr_pos p;
    hr_rng rng;
    uint64_t wins[2] = {11, 22};
    hr_rng_seed(&rng, 1);

    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_board_init(&other, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    CHECK(hr_parallel_playouts(NULL, &p, 10, 1, 1, wins) == HR_ERR_ARG);
    CHECK(hr_parallel_playouts(&b, NULL, 10, 1, 1, wins) == HR_ERR_ARG);
    CHECK(hr_parallel_playouts(&b, &p, 10, 1, 1, NULL) == HR_ERR_ARG);
    CHECK(hr_parallel_playouts(&other, &p, 10, 1, 1, wins) == HR_ERR_ARG);
    CHECK(hr_parallel_playouts(&b, &p, 10, 0, 1, wins) == HR_ERR_ARG);
    CHECK(hr_parallel_playouts(&b, &p, 10, HR_PARALLEL_MAX_THREADS + 1, 1,
                               wins) == HR_ERR_ARG);
    CHECK(wins[0] == 11 && wins[1] == 22);

    for (size_t k = 0; k < sizeof sizes / sizeof sizes[0]; k++) {
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        random_position(&b, &p, sizes[k][1], (int)k * 5, &rng);
        hr_pos before = p;
        for (size_t c = 0; c < sizeof counts / sizeof counts[0]; c++) {
            uint64_t one[2];
            CHECK(hr_parallel_playouts(&b, &p, counts[c], 1, 5, one) == HR_OK);
            CHECK(one[0] + one[1] == counts[c]);
            for (size_t t = 1; t < sizeof threads / sizeof threads[0]; t++) {
                CHECK(hr_parallel_playouts(&b, &p, counts[c], threads[t], 5,
                                           wins) == HR_OK);
                CHECK(wins[0] == one[0] && wins[1] == one[1]);
            }
        }
        CHECK(memcmp(&p, &before, sizeof p) == 0);
    }

    /* The groups are different, and so are the seeds. */
    CHECK(hr_board_init(&b, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    uint64_t x[2], y[2], z[2];
    CHECK(hr_parallel_playouts(&b, &p, 1024, 1, 7, x) == HR_OK);
    CHECK(hr_parallel_playouts(&b, &p, 2048, 1, 7, y) == HR_OK);
    CHECK(hr_parallel_playouts(&b, &p, 1024, 1, 8, z) == HR_OK);
    CHECK(y[0] != 2 * x[0]);
    CHECK(z[0] != x[0]);

    /* The share of wins is that of games played one after another. */
    const long games = 400000;
    long first = 0;
    for (long i = 0; i < games; i++) {
        hr_pos q = p;
        first += hr_pos_playout(&b, &q, &rng, HR_PLAY_TO_DECIDED) == HR_P0;
    }
    CHECK(hr_parallel_playouts(&b, &p, (uint64_t)games, 4, 9, wins) == HR_OK);
    long gap = (long)wins[0] - first;
    printf("random games: P0 wins %.2f%% in parallel, %.2f%% one by one\n",
           100.0 * (double)wins[0] / games, 100.0 * (double)first / games);
    CHECK(gap > -games / 200 && gap < games / 200);
}

/**
 * @brief Sets up searches of one position, with and without tables.
 *
 * @param s Receives the searches.
 * @param count Number of searches.
 * @param b The board.
 * @param p The position.
 * @param side_by_side Non-zero to use the memory of the parallel searches.
 */
static void start(hr_mcts *s, size_t count, const hr_board *b, const hr_pos *p,
                  int side_by_side)
{
    for (size_t i = 0; i < count; i++) {
        CHECK(hr_mcts_init(&s[i], b, p,
                           side_by_side ? nodes[i] : alone_nodes[i], NODES,
                           100 + i) == HR_OK);
        if (i % 2)
            CHECK(hr_mcts_set_table(&s[i],
                                    side_by_side ? tables[i] : alone_tables[i],
                                    ENTRIES) == HR_OK);
    }
}

/**
 * @brief Checks the sums of the root moves against those made here.
 *
 * @param s The searches.
 * @param count Number of searches.
 */
static void check_sums(const hr_mcts *s, size_t count)
{
    static long visits[HR_ACTION_LIMIT], wins[HR_ACTION_LIMIT];
    static int proven[HR_ACTION_LIMIT];
    hr_mcts_move one[HR_MAX_MOVES], total[HR_MAX_MOVES];
    size_t moves = hr_mcts_moves(&s[0], NULL, 0);

    memset(visits, 0, sizeof visits);
    memset(wins, 0, sizeof wins);
    for (size_t a = 0; a < HR_ACTION_LIMIT; a++)
        proven[a] = HR_NOBODY;
    for (size_t i = 0; i < count; i++) {
        CHECK(hr_mcts_moves(&s[i], one, HR_MAX_MOVES) == moves);
        for (size_t k = 0; k < moves; k++) {
            visits[one[k].action] += one[k].visits;
            wins[one[k].action] += one[k].wins;
            if (one[k].proven != HR_NOBODY) {
                CHECK(proven[one[k].action] == HR_NOBODY ||
                      proven[one[k].action] == (int)one[k].proven);
                proven[one[k].action] = one[k].proven;
            }
        }
    }

    CHECK(hr_parallel_moves(s, count, NULL, 0) == moves);
    total[1].action = 999;
    CHECK(hr_parallel_moves(s, count, total, 1) == moves);
    CHECK(total[1].action == 999);
    CHECK(hr_parallel_moves(s, count, total, HR_MAX_MOVES) == moves);

    hr_mcts_move best = hr_parallel_best(s, count);
    int mover = s[0].root.turn;
    int best_rank = best.proven == HR_NOBODY ? 1
                    : (int)best.proven == mover ? 2 : 0;
    int found = 0;
    for (size_t k = 0; k < moves; k++) {
        hr_action a = total[k].action;
        CHECK(k == 0 || total[k - 1].action < a);
        CHECK(total[k].visits == visits[a] && total[k].wins == wins[a]);
        CHECK((int)total[k].proven == proven[a]);
        int rank = proven[a] == HR_NOBODY ? 1 : proven[a] == mover ? 2 : 0;
        CHECK(rank < best_rank ||
              (rank == best_rank && total[k].visits <= best.visits));
        if (a == best.action) {
            CHECK(total[k].visits == best.visits &&
                  total[k].wins == best.wins &&
                  total[k].proven == best.proven);
            found = 1;
        }
    }
    CHECK(found);
}

/** @brief Tests that searches run side by side do what they do alone. */
static void test_search(void)
{
    static const int sizes[][2] = {{2, 3}, {3, 6}, {4, 6}, {5, 12}};
    static hr_mcts s[SEARCHES], alone[SEARCHES];
    hr_rng rng;
    long compared = 0;
    hr_rng_seed(&rng, 2);

    for (int round = 0; round < 24; round++) {
        hr_board b;
        hr_pos p;
        int k = round % 4;
        size_t count = 1 + (size_t)round % SEARCHES;
        CHECK(hr_board_init(&b, sizes[k][0]) == HR_OK);
        random_position(&b, &p, sizes[k][1], (int)hr_rng_below(&rng, 8), &rng);
        start(s, count, &b, &p, 1);
        start(alone, count, &b, &p, 0);

        /* Several rounds, moving on in between. */
        for (int ply = 0; ply < 4; ply++) {
            uint32_t iterations = hr_rng_below(&rng, 3000);
            CHECK(hr_parallel_run(s, count, iterations) == HR_OK);
            for (size_t i = 0; i < count; i++)
                hr_mcts_run(&alone[i], iterations);
            if (hr_parallel_proven(s, count) != HR_NOBODY)
                break;
            for (size_t i = 0; i < count; i++) {
                CHECK(s[i].used == alone[i].used);
                CHECK(memcmp(nodes[i], alone_nodes[i],
                             s[i].used * sizeof nodes[i][0]) == 0);
            }
            compared++;
            check_sums(s, count);

            hr_action a = hr_parallel_best(s, count).action;
            hr_pos next = s[0].root;
            CHECK(hr_pos_apply(&b, &next, a) == HR_OK);
            if (hr_pos_is_over(&next))
                break;
            for (size_t i = 0; i < count; i++) {
                CHECK(hr_mcts_advance(&s[i], a) == HR_OK);
                CHECK(hr_mcts_advance(&alone[i], a) == HR_OK);
            }
        }
    }
    CHECK(compared > 40);
}

/** @brief Tests that proofs stop all searches and agree with the solver. */
static void test_proofs(void)
{
    static hr_mcts s[SEARCHES];
    static hr_solver solver;
    static hr_solver_entry memory[1u << 20];
    hr_board b;
    hr_rng rng;
    int proven = 0;
    hr_rng_seed(&rng, 3);
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_solver_init(&solver, &b, memory, 1u << 20) == HR_OK);

    for (int round = 0; round < 60; round++) {
        hr_pos p;
        size_t count = 2 + (size_t)round % (SEARCHES - 1);
        random_position(&b, &p, 1 + round % 3,
                        14 + (int)hr_rng_below(&rng, 14), &rng);
        if (hr_pos_is_over(&p))
            continue;
        start(s, count, &b, &p, 1);
        /* Without a proof this many iterations would take far too long. */
        if (p.empty_count > 11)
            continue;
        CHECK(hr_parallel_run(s, count, UINT32_MAX) == HR_OK);

        hr_player winner, truth = hr_parallel_proven(s, count);
        CHECK(truth != HR_NOBODY);
        CHECK(hr_solver_winner(&solver, &p, &winner, NULL) == HR_OK);
        CHECK(winner == truth);
        for (size_t i = 0; i < count; i++)
            CHECK(hr_mcts_proven(&s[i]) == HR_NOBODY ||
                  hr_mcts_proven(&s[i]) == winner);
        check_sums(s, count);
        if ((int)winner == p.turn && hr_pos_decided(&p) == HR_NOBODY) {
            hr_pos next = p;
            CHECK(hr_pos_apply(&b, &next,
                               hr_parallel_best(s, count).action) == HR_OK);
            CHECK(hr_solver_winner(&solver, &next, &winner, NULL) == HR_OK);
            CHECK(winner == truth);
        }
        proven++;
    }
    printf("%d positions proven side by side agree with the solver\n", proven);
    CHECK(proven > 15);
}

/**
 * @brief Tests how moves are ranked when one search knows a proof.
 *
 * The proofs and counts are written into the trees here, as a search that
 * proves moves after visiting them often would leave them.
 */
static void test_ranking(void)
{
    static hr_mcts s[2];
    hr_board b;
    hr_pos p;
    CHECK(hr_board_init(&b, 3) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 4) == HR_OK);
    start(s, 2, &b, &p, 1);
    CHECK(hr_parallel_run(s, 2, 2000) == HR_OK);

    /* A move of P0 that one search has proven to lose, however popular. */
    hr_mcts_node *lost = &s[0].nodes[s[0].nodes[0].first_child];
    lost->visits = lost->wins = 1000000;
    lost->proven = 1 + HR_P1;
    hr_action avoid = (hr_action)lost->action;
    hr_mcts_move best = hr_parallel_best(s, 2);
    CHECK(best.action != avoid && best.proven == HR_NOBODY);
    check_sums(s, 2);

    /* A proven win comes first, however rarely it was visited. */
    hr_mcts_node *won = &s[1].nodes[s[1].nodes[0].first_child + 1];
    won->visits = won->wins = 1;
    won->proven = 1 + HR_P0;
    hr_action take = (hr_action)won->action;
    best = hr_parallel_best(s, 2);
    CHECK(best.action == take && best.proven == HR_P0);
    check_sums(s, 2);

    /* Sums stop at the largest count. */
    for (int i = 0; i < 2; i++) {
        hr_mcts_node *child = &s[i].nodes[s[i].nodes[0].first_child];
        for (unsigned k = 0; k < s[i].nodes[0].children; k++)
            if (child[k].action == avoid)
                child[k].visits = child[k].wins = UINT32_MAX - 5;
    }
    hr_mcts_move all[HR_MAX_MOVES];
    size_t count = hr_parallel_moves(s, 2, all, HR_MAX_MOVES);
    int found = 0;
    for (size_t k = 0; k < count; k++) {
        if (all[k].action != avoid)
            continue;
        CHECK(all[k].visits == UINT32_MAX && all[k].wins == UINT32_MAX);
        found = 1;
    }
    CHECK(found);
}

/** @brief Tests rejected arguments of hr_parallel_run(). */
static void test_arguments(void)
{
    static hr_mcts s[3], many[HR_PARALLEL_MAX_THREADS + 1];
    static hr_mcts_node few[HR_PARALLEL_MAX_THREADS + 1][64];
    hr_board b;
    hr_pos p, q;
    CHECK(hr_board_init(&b, 2) == HR_OK);
    CHECK(hr_pos_init(&p, &b, 3) == HR_OK);
    start(s, 3, &b, &p, 1);

    CHECK(hr_parallel_run(NULL, 3, 10) == HR_ERR_ARG);
    CHECK(hr_parallel_run(s, 0, 10) == HR_ERR_ARG);

    q = p;
    CHECK(hr_pos_apply(&b, &q, hr_action_place(0)) == HR_OK);
    CHECK(hr_mcts_init(&s[2], &b, &q, nodes[2], NODES, 1) == HR_OK);
    CHECK(hr_parallel_run(s, 3, 10) == HR_ERR_ARG);
    CHECK(hr_mcts_init(&s[2], &b, &p, nodes[0], NODES, 1) == HR_OK);
    CHECK(hr_parallel_run(s, 3, 10) == HR_ERR_ARG);
    start(s, 3, &b, &p, 1);
    CHECK(hr_mcts_set_table(&s[0], tables[1], ENTRIES) == HR_OK);
    CHECK(hr_parallel_run(s, 3, 10) == HR_ERR_ARG);
    for (int i = 0; i < 3; i++)
        CHECK(hr_mcts_iterations(&s[i]) == 0);

    /* As many searches as allowed, and one more. */
    for (int i = 0; i <= HR_PARALLEL_MAX_THREADS; i++)
        CHECK(hr_mcts_init(&many[i], &b, &p, few[i], 64, (uint64_t)i) ==
              HR_OK);
    CHECK(hr_parallel_run(many, HR_PARALLEL_MAX_THREADS + 1, 10) ==
          HR_ERR_ARG);
    CHECK(hr_parallel_run(many, HR_PARALLEL_MAX_THREADS, 500) == HR_OK);
    for (int i = 0; i < HR_PARALLEL_MAX_THREADS; i++)
        CHECK(hr_mcts_iterations(&many[i]) == 500);
    CHECK(hr_parallel_best(many, HR_PARALLEL_MAX_THREADS).visits > 0);
}

/**
 * @brief Runs all tests.
 *
 * @return 0 on success; a failed check exits with status 1.
 */
int main(void)
{
    test_playouts();
    test_arguments();
    test_search();
    test_proofs();
    test_ranking();
    printf("All parallel tests passed (%ld checks)\n", checks);
    return 0;
}
