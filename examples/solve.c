/**
 * @file solve.c
 * @brief Example: solves a board of radius 1 or 2 from the start of the game.
 *
 * Usage: `solve [n] [m] [bits]`, where `n` is the board radius (1 or 2), `m`
 * the number of pieces per player and `2^bits` the number of table entries of
 * 8 bytes each. The defaults are 2, 1 and 24.
 *
 * Prints the winner and the final score with best play, for the empty board and
 * after each first move. First moves that are rotations or reflections of each
 * other are listed once.
 */
#include "hexreclaim_solve.h"

#include <stdio.h>
#include <stdlib.h>
#include <time.h>

/**
 * @brief Solves a position and prints the result on the current line.
 *
 * @param solver The solver.
 * @param pos    The position.
 */
static void report(hr_solver *solver, const hr_pos *pos)
{
    clock_t start = clock();
    int difference;
    hr_action best;

    if (hr_solver_score(solver, pos, &difference, &best) != HR_OK) {
        puts("failed");
        return;
    }
    printf("P%d wins by %2d", difference > 0 ? 0 : 1, abs(difference));
    if (best != HR_ACTION_LIMIT) {
        hr_move move = hr_action_decode(&solver->board, best);
        printf(", e.g. with %s (%d, %d)",
               move.type == HR_PLACE ? "placing at" : "a sweep from",
               move.at.q, move.at.r);
    }
    printf("   [%.1f s]\n", (double)(clock() - start) / CLOCKS_PER_SEC);
    fflush(stdout);
}

/**
 * @brief Solves the board given on the command line.
 *
 * @param argc Number of command-line arguments.
 * @param argv Command-line arguments: radius, pieces and table size, all
 *             optional.
 * @return 0 on success, 1 on invalid arguments or lack of memory.
 */
int main(int argc, char **argv)
{
    static hr_solver solver;
    int n = argc > 1 ? atoi(argv[1]) : 2;
    int m = argc > 2 ? atoi(argv[2]) : 1;
    int bits = argc > 3 ? atoi(argv[3]) : 24;
    hr_board board;
    hr_pos start;

    if (n < 1 || n > HR_SOLVER_MAX_RADIUS ||
        hr_board_init(&board, n) != HR_OK ||
        hr_pos_init(&start, &board, m) != HR_OK || bits < 2 || bits > 31) {
        fprintf(stderr,
                "Usage: %s [radius 1..%d] [pieces 1..%d] [bits 2..31]\n",
                argv[0], HR_SOLVER_MAX_RADIUS, HR_MAX_PIECES);
        return 1;
    }

    size_t entries = (size_t)1 << bits;
    hr_solver_entry *table = malloc(entries * sizeof *table);
    if (table == NULL ||
        hr_solver_init(&solver, &board, table, entries) != HR_OK) {
        fprintf(stderr, "Cannot set up a table of 2^%d entries\n", bits);
        free(table);
        return 1;
    }

    printf("radius %d, %d pieces per player\n", n, m);
    printf("empty board:              ");
    report(&solver, &start);

    /*
     * A first move places a piece. The cells with r >= 0 and q >= 0 form one of
     * the six sectors of the board and, as the board is symmetric about the
     * diagonal q = r, only those with q >= r are needed.
     */
    for (int r = 0; r <= n; r++) {
        for (int q = r; q + r <= n; q++) {
            hr_pos pos = start;
            hr_coord at = {q, r};
            hr_pos_apply(&board, &pos,
                         hr_action_place(hr_board_index(&board, at)));
            printf("after P0 places (%d, %d):  ", q, r);
            report(&solver, &pos);
        }
    }
    free(table);
    return 0;
}
