/**
 * @file test_gui_core.c
 * @brief Tests of the platform-independent part of the GUI, gui/hrgui_core.c.
 *
 * The Windows front end itself cannot run here. What it does with the mouse
 * and with the game is done by this module, and is tested on every system:
 *
 * - the screen geometry: cells fit their rectangle, and every pixel of a cell
 *   leads back to the cell;
 * - the mouse: every legal move of random games is made by the clicks that the
 *   front end draws for it, and no other click makes a move;
 * - undo: where it goes back to, who is to move there, and that the position
 *   there is the one that the moves lead to;
 * - the cells that a move changed, which the front end highlights;
 * - whole games, with the computer played by the tree search.
 */
#include "hexreclaim_mcts.h"
#include "hrgui_core.h"

#include <math.h>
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

/** @brief The session under test; too large for the stack. */
static hrg_session session;

/** @brief A copy of it, for undo tests. */
static hrg_session copy;

/** @brief Buffer for legal moves. */
static hr_move moves[HR_MAX_MOVES];

/**
 * @brief Builds settings.
 *
 * @param n     Radius.
 * @param m     Pieces per player.
 * @param mode  Mode.
 * @param human Side of the person.
 * @return The settings.
 */
static hrg_settings settings(int n, int m, hrg_mode mode, hr_player human)
{
    hrg_settings s;

    s.radius = n;
    s.pieces = m;
    s.mode = mode;
    s.human = human;
    s.think_ms = 100;
    return s;
}

/**
 * @brief Compares two coordinates.
 *
 * @param a One.
 * @param b The other.
 * @return Non-zero if they are equal.
 */
static int same_coord(hr_coord a, hr_coord b)
{
    return a.q == b.q && a.r == b.r;
}

/** @brief Tests the geometry of the board on the screen. */
static void test_geometry(void)
{
    static const double rect[3][4] = {
        {10, 20, 800, 600}, {0, 0, 300, 900}, {5, 5, 123, 77}};

    for (int n = 1; n <= HR_MAX_RADIUS; n++) {
        hr_board board;
        CHECK(hr_board_init(&board, n) == HR_OK);

        for (int t = 0; t < 3; t++) {
            hrg_layout lay;
            double left = rect[t][0], top = rect[t][1];
            double width = rect[t][2], height = rect[t][3];
            double minx = 1e18, maxx = -1e18, miny = 1e18, maxy = -1e18;

            hrg_layout_fit(&lay, n, left, top, width, height);
            for (int i = 0; i < board.cells; i++) {
                hr_coord at = {board.q[i], board.r[i]};
                double cx, cy, xs[6], ys[6];

                hrg_cell_center(&lay, at, &cx, &cy);
                hrg_hex_corners(cx, cy, lay.size, xs, ys);
                for (int k = 0; k < 6; k++) {
                    if (xs[k] < minx) minx = xs[k];
                    if (xs[k] > maxx) maxx = xs[k];
                    if (ys[k] < miny) miny = ys[k];
                    if (ys[k] > maxy) maxy = ys[k];
                }

                /* Every pixel well inside a cell leads back to it. */
                for (int k = 0; k < 12; k++) {
                    double a = k * 30.0 * 3.14159265358979 / 180.0;
                    double r = 0.85 * lay.size;
                    hr_coord back = hrg_pixel_to_cell(
                        &lay, cx + r * cos(a), cy + r * sin(a));
                    CHECK(same_coord(back, at));
                }
                CHECK(same_coord(hrg_pixel_to_cell(&lay, cx, cy), at));

                /* A pixel beyond an edge belongs to the neighbor. */
                for (int d = 0; d < HR_DIR_COUNT; d++) {
                    double ux, uy, nx, ny;
                    hr_coord next = hr_step(at, (hr_dir)d);

                    hrg_dir_vector((hr_dir)d, &ux, &uy);
                    CHECK(fabs(ux * ux + uy * uy - 1.0) < 1e-12);
                    hrg_cell_center(&lay, next, &nx, &ny);
                    CHECK(fabs(nx - cx - ux * lay.size * sqrt(3.0)) < 1e-9);
                    CHECK(fabs(ny - cy - uy * lay.size * sqrt(3.0)) < 1e-9);
                    CHECK(same_coord(
                        hrg_pixel_to_cell(&lay, cx + ux * 0.9 * lay.size,
                                          cy + uy * 0.9 * lay.size),
                        next));
                }
            }

            /* The board fits, touches the rectangle on one axis, and sits in
               the middle. */
            CHECK(minx >= left - 1e-6 && maxx <= left + width + 1e-6);
            CHECK(miny >= top - 1e-6 && maxy <= top + height + 1e-6);
            CHECK(fabs((maxx - minx) - width) < 1e-6 ||
                  fabs((maxy - miny) - height) < 1e-6);
            CHECK(fabs((minx + maxx) / 2 - (left + width / 2)) < 1e-6);
            CHECK(fabs((miny + maxy) / 2 - (top + height / 2)) < 1e-6);
        }
    }

    /* A tiny rectangle still gives a usable size. */
    hrg_layout tiny;
    hrg_layout_fit(&tiny, HR_MAX_RADIUS, 0, 0, 1, 1);
    CHECK(tiny.size >= 1.0);
}

/** @brief Tests the start of a session and its checks. */
static void test_start(void)
{
    hrg_settings s = settings(2, 3, HRG_VS_COMPUTER, HR_P1);
    hrg_session *keep = malloc(sizeof *keep);

    CHECK(keep != NULL);
    CHECK(hrg_start(&session, &s) == HR_OK);
    CHECK(session.selected == -1);
    CHECK(hr_ply(&session.game) == 0 && hrg_ply(&session) == 0);
    CHECK(session.settings.human == HR_P1);
    CHECK(hrg_is_computer(&session, HR_P0) && !hrg_is_computer(&session, HR_P1));
    CHECK(hrg_computer_to_move(&session) && !hrg_human_to_move(&session));
    CHECK(hrg_undo_target(&session) == -1 && !hrg_undo(&session));
    CHECK(!hrg_changed_by_last_move(&session, 0));

    s.human = HR_P0;
    CHECK(hrg_start(&session, &s) == HR_OK);
    CHECK(!hrg_computer_to_move(&session) && hrg_human_to_move(&session));

    s.mode = HRG_TWO_PLAYERS;
    s.human = HR_P1;
    CHECK(hrg_start(&session, &s) == HR_OK);
    CHECK(!hrg_is_computer(&session, HR_P0) && !hrg_is_computer(&session, HR_P1));
    CHECK(hrg_human_to_move(&session) && !hrg_computer_to_move(&session));

    /* Bad settings leave the session as it is. */
    memcpy(keep, &session, sizeof session);
    s = settings(0, 3, HRG_TWO_PLAYERS, HR_P0);
    CHECK(hrg_start(&session, &s) == HR_ERR_ARG);
    s = settings(HR_MAX_RADIUS + 1, 3, HRG_TWO_PLAYERS, HR_P0);
    CHECK(hrg_start(&session, &s) == HR_ERR_ARG);
    s = settings(2, 0, HRG_TWO_PLAYERS, HR_P0);
    CHECK(hrg_start(&session, &s) == HR_ERR_ARG);
    s = settings(2, 3, (hrg_mode)7, HR_P0);
    CHECK(hrg_start(&session, &s) == HR_ERR_ARG);
    s = settings(2, 3, HRG_TWO_PLAYERS, HR_NOBODY);
    CHECK(hrg_start(&session, &s) == HR_ERR_ARG);
    CHECK(hrg_start(NULL, &s) == HR_ERR_ARG);
    CHECK(hrg_start(&session, NULL) == HR_ERR_ARG);
    CHECK(memcmp(keep, &session, sizeof session) == 0);
    free(keep);
}

/** @brief Tests clicks on a small game, move by move. */
static void test_clicks(void)
{
    hrg_settings s = settings(2, 2, HRG_TWO_PLAYERS, HR_P0);
    const hr_board *board;
    hr_move mv;
    hr_coord off = {5, 0};

    CHECK(hrg_start(&session, &s) == HR_OK);
    board = hr_game_board(&session.game);

    /* Off the board and on the empty board. */
    CHECK(hrg_click(&session, off, 0, 0, &mv) == HRG_CLICK_IGNORED);
    CHECK(hrg_click(&session, hr_step(off, HR_E), 0, 0, &mv) ==
          HRG_CLICK_IGNORED);

    /* P0 places at (-2, 0): a click proposes the move, playing it makes it. */
    hr_coord a = {-2, 0}, b = {1, 0};
    CHECK(hrg_click(&session, a, 0.1, -0.2, &mv) == HRG_CLICK_MOVE);
    CHECK(mv.type == HR_PLACE && same_coord(mv.at, a));
    CHECK(hr_ply(&session.game) == 0); /* nothing has been played yet */
    CHECK(hrg_play(&session, mv) == HR_OK);
    CHECK(hr_to_move(&session.game) == HR_P1);
    CHECK(hrg_changed_by_last_move(&session, hr_board_index(board, a)));
    CHECK(!hrg_changed_by_last_move(&session, hr_board_index(board, b)));

    /* A move that is not legal is refused and changes nothing. */
    CHECK(hrg_play(&session, hr_place(-2, 0)) == HR_ERR_NOT_EMPTY);
    CHECK(hr_ply(&session.game) == 1);
    CHECK(hrg_changed_by_last_move(&session, hr_board_index(board, a)));

    /* P1 may not choose the piece of P0, and clicking it does nothing. */
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_IGNORED);
    CHECK(session.selected == -1);
    CHECK(hrg_click(&session, b, 0, 0, &mv) == HRG_CLICK_MOVE);
    CHECK(hrg_play(&session, mv) == HR_OK);

    /* P0 chooses the piece; (-2,0) has the pieces at (1,0) in its way east. */
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(session.selected == hr_board_index(board, a));
    CHECK(hrg_sweep_dir_at(&session, a, 0, 0) == -1);

    hr_coord mid = {-1, 0}, far = {0, 0};
    CHECK(hrg_sweep_dir_at(&session, mid, 0, 0) == HR_E);
    CHECK(hrg_sweep_dir_at(&session, far, 0.3, 0.3) == HR_E);
    CHECK(hrg_sweep_dir_at(&session, b, 0, 0) == -1); /* the blocker */

    /* West of (-2,0) is the edge: a blocked direction, marked in the cell. */
    CHECK(hr_ray_length(&session.game, a, HR_W) == 0);
    CHECK(hrg_sweep_dir_at(&session, a, -HRG_MARKER_DIST, 0) == HR_W);
    CHECK(hrg_sweep_dir_at(&session, a, -HRG_MARKER_DIST + 0.2, 0.1) == HR_W);
    CHECK(hrg_sweep_dir_at(&session, a, -HRG_MARKER_DIST + 0.5, 0) == -1);
    CHECK(hrg_sweep_dir_at(&session, a, HRG_MARKER_DIST, 0) == -1); /* east */
    CHECK(hrg_click(&session, a, -HRG_MARKER_DIST, 0, &mv) == HRG_CLICK_MOVE);
    CHECK(mv.type == HR_SWEEP && same_coord(mv.at, a) && mv.dir == HR_W);
    CHECK(session.selected >= 0); /* still chosen until the move is played */

    /* The east ray gives the sweep, the blocker lets go of the piece. */
    CHECK(hrg_click(&session, mid, 0, 0, &mv) == HRG_CLICK_MOVE);
    CHECK(mv.type == HR_SWEEP && same_coord(mv.at, a) && mv.dir == HR_E);
    CHECK(hrg_click(&session, b, 0, 0, &mv) == HRG_CLICK_DESELECTED);
    CHECK(session.selected == -1);
    CHECK(!hrg_deselect(&session));

    /* The middle of the piece's own cell lets it go too, off the board does. */
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_DESELECTED);
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(hrg_click(&session, off, 0, 0, &mv) == HRG_CLICK_DESELECTED);
    CHECK(hrg_click(&session, off, 0, 0, &mv) == HRG_CLICK_IGNORED);
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(hrg_deselect(&session) && session.selected == -1);

    /* Pieces in hand run out: P0 places its second, P1 its second. */
    hr_coord c = {0, -2}, d = {2, -1}, e = {-1, 2};
    CHECK(hrg_click(&session, c, 0, 0, &mv) == HRG_CLICK_MOVE);
    CHECK(hrg_play(&session, mv) == HR_OK);
    CHECK(hrg_click(&session, d, 0, 0, &mv) == HRG_CLICK_MOVE);
    CHECK(hrg_play(&session, mv) == HR_OK);
    CHECK(hr_in_hand(&session.game, HR_P0) == 0);
    CHECK(hrg_click(&session, e, 0, 0, &mv) == HRG_CLICK_NO_PIECES);
    CHECK(hr_ply(&session.game) == 4 && session.selected == -1);

    /* The choice moves from one own piece to the other. */
    CHECK(hrg_click(&session, a, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(hrg_click(&session, c, 0, 0, &mv) == HRG_CLICK_SELECTED);
    CHECK(session.selected == hr_board_index(board, c));
    /* An empty cell off every ray lets go and does not place a piece. */
    hr_coord odd = {-1, 1};
    CHECK(hrg_sweep_dir_at(&session, odd, 0, 0) == -1);
    CHECK(hrg_click(&session, odd, 0, 0, &mv) == HRG_CLICK_DESELECTED);
    CHECK(hr_ply(&session.game) == 4);
}

/**
 * @brief Makes a move through the clicks that the front end offers for it.
 *
 * @param s    The session; nothing is chosen.
 * @param want The move.
 * @param pick Which cell of a ray to click, 0 for the last one.
 * @return The move that the clicks made up.
 */
static hr_move click_for(hrg_session *s, hr_move want, int pick)
{
    hr_move mv;

    if (want.type == HR_PLACE) {
        CHECK(hrg_click(s, want.at, 0, 0, &mv) == HRG_CLICK_MOVE);
        return mv;
    }
    CHECK(hrg_click(s, want.at, 0, 0, &mv) == HRG_CLICK_SELECTED);

    int length = hr_ray_length(&s->game, want.at, want.dir);
    if (length > 0) {
        hr_coord at = want.at;
        int stop = pick % length + 1;

        for (int k = 0; k < stop; k++)
            at = hr_step(at, want.dir);
        CHECK(hrg_sweep_dir_at(s, at, 0, 0) == (int)want.dir);
        CHECK(hrg_click(s, at, 0, 0, &mv) == HRG_CLICK_MOVE);
    } else {
        double ux, uy;

        hrg_dir_vector(want.dir, &ux, &uy);
        CHECK(hrg_click(s, want.at, 0, 0, &mv) == HRG_CLICK_DESELECTED);
        CHECK(hrg_click(s, want.at, 0, 0, &mv) == HRG_CLICK_SELECTED);
        CHECK(hrg_click(s, want.at, ux * HRG_MARKER_DIST, uy * HRG_MARKER_DIST,
                        &mv) == HRG_CLICK_MOVE);
    }
    return mv;
}

/**
 * @brief Plays random games where each move goes through the clicks, and checks
 * undo and the changed cells on the way.
 *
 * @param s    Settings.
 * @param seed Seed of the moves.
 * @param full Check undo after every move, not only some.
 */
static void play_random_game(hrg_settings s, uint64_t seed, int full)
{
    static hrg_session replay;
    hr_rng rng;
    hr_move history[HR_MAX_PLIES];
    int plies = 0;

    hr_rng_seed(&rng, seed);
    CHECK(hrg_start(&session, &s) == HR_OK);

    while (!hr_is_over(&session.game)) {
        size_t total = hr_legal_moves(&session.game, moves, HR_MAX_MOVES);
        CHECK(total > 0);
        hr_move want = moves[hr_rng_below(&rng, (uint32_t)total)];
        hr_move got;

        if (hrg_computer_to_move(&session)) {
            /* The computer does not click: clicks are ignored meanwhile. */
            hr_coord c = want.at;
            hr_move ignored;

            CHECK(hrg_click(&session, c, 0, 0, &ignored) == HRG_CLICK_IGNORED);
            CHECK(session.selected == -1);
            got = want;
        } else {
            got = click_for(&session, want, (int)hr_rng_next(&rng) & 1023);
        }

        /* The clicks made up exactly the move that was wanted. */
        CHECK(got.type == want.type && same_coord(got.at, want.at));
        if (want.type == HR_SWEEP)
            CHECK(got.dir == want.dir);
        CHECK(hrg_play(&session, got) == HR_OK);
        history[plies++] = got;
        CHECK(hrg_ply(&session) == plies && session.selected == -1);

        /* Who is to move follows the turn, and the computer side is the
           other one. */
        if (!hr_is_over(&session.game)) {
            CHECK((int)hr_to_move(&session.game) == (plies & 1));
            CHECK(hrg_computer_to_move(&session) ==
                  (s.mode == HRG_VS_COMPUTER &&
                   (plies & 1) != (int)s.human));
            CHECK(hrg_human_to_move(&session) ==
                  !hrg_computer_to_move(&session));
        }

        /* Undo goes back to the latest moment at which a person was to move. */
        int target = hrg_undo_target(&session);
        if (s.mode == HRG_TWO_PLAYERS) {
            CHECK(target == plies - 1);
        } else {
            CHECK(target < plies);
            if (target >= 0)
                CHECK((target & 1) == (int)s.human);
            for (int t = target + 1; t < plies; t++)
                CHECK((t & 1) != (int)s.human);
            if (target < 0)
                for (int t = 0; t < plies; t++)
                    CHECK((t & 1) != (int)s.human);
        }
        if (target >= 0 && (full || (plies % 5) == 0)) {
            memcpy(&copy, &session, sizeof copy);
            copy.selected = 3; /* undo must let go of it */
            CHECK(hrg_undo(&copy));
            CHECK(hr_ply(&copy.game) == target && copy.selected == -1);
            if (s.mode == HRG_VS_COMPUTER && !hr_is_over(&copy.game))
                CHECK(hrg_human_to_move(&copy));

            /* The position is the one that these moves lead to. */
            CHECK(hrg_start(&replay, &s) == HR_OK);
            for (int i = 0; i < target; i++)
                CHECK(hrg_play(&replay, history[i]) == HR_OK);
            CHECK(memcmp(hr_game_position(&copy.game),
                         hr_game_position(&replay.game),
                         sizeof(hr_pos)) == 0);
            /* And what the last move changed is that of the earlier game. */
            for (int i = 0; i < hr_cell_count(&copy.game); i++)
                CHECK(hrg_changed_by_last_move(&copy, i) ==
                      hrg_changed_by_last_move(&replay, i));
        }
    }

    /* Nothing is left to click, and the winner is the one with more cells. */
    hr_move mv;
    hr_coord c = {0, 0};
    CHECK(hrg_click(&session, c, 0, 0, &mv) == HRG_CLICK_IGNORED);
    CHECK(!hrg_computer_to_move(&session) && !hrg_human_to_move(&session));
    CHECK(hr_winner(&session.game) ==
          (hr_score(&session.game, HR_P0) > hr_score(&session.game, HR_P1)
               ? HR_P0 : HR_P1));

    /* Every move changed exactly the cells that a replay shows. */
    CHECK(hrg_start(&replay, &s) == HR_OK);
    for (int i = 0; i < plies; i++) {
        const hr_pos *pos = hr_game_position(&replay.game);
        hr_cell before[HR_MAX_CELLS];
        int cells = hr_cell_count(&replay.game);

        for (int k = 0; k < cells; k++)
            before[k] = hr_pos_cell(pos, k);
        CHECK(hrg_play(&replay, history[i]) == HR_OK);
        pos = hr_game_position(&replay.game);
        for (int k = 0; k < cells; k++)
            CHECK(hrg_changed_by_last_move(&replay, k) ==
                  (hr_pos_cell(pos, k) != before[k]));
        /* A placement changes one cell; a sweep claims at least its origin. */
        int count = 0;
        for (int k = 0; k < cells; k++)
            count += hrg_changed_by_last_move(&replay, k);
        CHECK(history[i].type == HR_PLACE ? count == 1 : count >= 1);
    }
    CHECK(!hrg_changed_by_last_move(&replay, -1));
    CHECK(!hrg_changed_by_last_move(&replay, hr_cell_count(&replay.game)));

    /* Undo all the way, as far as the mode allows. */
    while (hrg_undo(&session))
        ;
    CHECK(hrg_undo_target(&session) == -1);
    CHECK(s.mode == HRG_TWO_PLAYERS ? hr_ply(&session.game) == 0
                                    : hr_ply(&session.game) <= 1);
}

/** @brief Tests random games in every mode and on several boards. */
static void test_random_games(void)
{
    uint64_t seed = 1;

    for (int n = 1; n <= 4; n++) {
        for (int m = 1; m <= 6; m += (m == 1 ? 1 : 2)) {
            for (int side = 0; side < 3; side++) {
                hrg_settings s;

                if (side == 0)
                    s = settings(n, m, HRG_VS_COMPUTER, HR_P0);
                else if (side == 1)
                    s = settings(n, m, HRG_VS_COMPUTER, HR_P1);
                else
                    s = settings(n, m, HRG_TWO_PLAYERS, HR_P0);
                play_random_game(s, seed++, n <= 2);
            }
        }
    }
    play_random_game(settings(HR_MAX_RADIUS, 12, HRG_TWO_PLAYERS, HR_P0), 99, 0);
}

/**
 * @brief Plays whole games in which the computer's moves come from the tree
 * search and the person's from clicks, as in the program.
 */
static void test_against_search(void)
{
    static hr_mcts_node nodes[1u << 16];
    static hr_mcts search;

    for (int side = 0; side < 2; side++) {
        hrg_settings s = settings(3, 4, HRG_VS_COMPUTER, (hr_player)side);
        hr_rng rng;
        int computer_moves = 0, person_moves = 0;

        hr_rng_seed(&rng, 7 + side);
        CHECK(hrg_start(&session, &s) == HR_OK);
        while (!hr_is_over(&session.game)) {
            const hr_board *board = hr_game_board(&session.game);

            if (hrg_computer_to_move(&session)) {
                CHECK(hr_mcts_init(&search, board, hr_game_position(&session.game),
                                   nodes, 1u << 16, (uint64_t)computer_moves) ==
                      HR_OK);
                hr_mcts_run(&search, 400);
                hr_mcts_move best = hr_mcts_best(&search);
                /* A position whose winner is certain is proven without any
                   iteration, and its move has no visits. */
                CHECK(best.visits > 0 || hr_mcts_proven(&search) != HR_NOBODY);
                CHECK(hr_pos_decided(hr_game_position(&session.game)) !=
                          HR_NOBODY ||
                      best.visits > 0);
                CHECK(hrg_play(&session, hr_action_decode(board, best.action)) ==
                      HR_OK);
                computer_moves++;
            } else {
                size_t total = hr_legal_moves(&session.game, moves, HR_MAX_MOVES);
                hr_move want = moves[hr_rng_below(&rng, (uint32_t)total)];
                hr_move got = click_for(&session, want, 0);

                CHECK(hrg_play(&session, got) == HR_OK);
                person_moves++;
            }
        }
        CHECK(computer_moves > 0 && person_moves > 0);
        CHECK(computer_moves + person_moves == hr_ply(&session.game));
        CHECK(hr_score(&session.game, HR_P0) + hr_score(&session.game, HR_P1) ==
              hr_cell_count(&session.game));

        /* Taking back the person's last move and the reply leaves the person
           to move. */
        CHECK(hrg_undo(&session));
        CHECK(hrg_human_to_move(&session));
    }
}

/**
 * @brief Runs the tests.
 *
 * @return 0 if all checks pass.
 */
int main(void)
{
    test_geometry();
    test_start();
    test_clicks();
    test_random_games();
    test_against_search();
    printf("test_gui_core: %ld checks passed\n", checks);
    return 0;
}
