/**
 * @file hexreclaim_jni.c
 * @brief JNI functions behind the class NativeLib.
 *
 * Two kinds of native objects are handed to Java as handles: games (an
 * ::hr_game) and searches (an ::hr_mcts with its memory). A search copies the
 * position of a game when it is created, so it can run on another thread while
 * the game is used and changed. Neither object is protected against use by
 * several threads at once.
 */
#include <jni.h>
#include <stdlib.h>

#include "hexreclaim_parallel.h"

#define JNI(type, name) \
    JNIEXPORT type JNICALL Java_io_github_hotege_hexreclaim_NativeLib_##name

/** @brief Nodes of a search tree: 32 MiB with the default radius limit. */
#define SEARCH_NODES ((size_t)1 << 21)

/** @brief A search and the memory it works in. */
typedef struct {
    hr_mcts mcts;
    hr_mcts_node *nodes;
    hr_mcts_entry *table;
} app_search;

static hr_game *game_of(jlong handle)
{
    return (hr_game *)(intptr_t)handle;
}

static app_search *search_of(jlong handle)
{
    return (app_search *)(intptr_t)handle;
}

/* =================================================================== Games */

JNI(jint, maxRadius)(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return HR_MAX_RADIUS;
}

JNI(jint, maxPieces)(JNIEnv *env, jclass cls)
{
    (void)env;
    (void)cls;
    return HR_MAX_PIECES;
}

/* Returns 0 for bad arguments or if there is no memory. */
JNI(jlong, gameNew)(JNIEnv *env, jclass cls, jint radius, jint pieces)
{
    (void)env;
    (void)cls;
    hr_game *game = malloc(sizeof *game);
    if (game != NULL && hr_init(game, radius, pieces) != HR_OK) {
        free(game);
        game = NULL;
    }
    return (jlong)(intptr_t)game;
}

JNI(void, gameFree)(JNIEnv *env, jclass cls, jlong handle)
{
    (void)env;
    (void)cls;
    free(game_of(handle));
}

/* Returns an hr_status. */
JNI(jint, gameApply)(JNIEnv *env, jclass cls, jlong handle, jint action)
{
    (void)env;
    (void)cls;
    hr_game *game = game_of(handle);
    const hr_board *board = hr_game_board(game);

    if (action < 0 || action >= board->cells * HR_ACTIONS_PER_CELL)
        return HR_ERR_ARG;
    return hr_apply(game, hr_action_decode(board, (hr_action)action));
}

/* Returns an hr_status. */
JNI(jint, gameUndo)(JNIEnv *env, jclass cls, jlong handle)
{
    (void)env;
    (void)cls;
    return hr_undo(game_of(handle));
}

/*
 * Fills out with: player to move (-1 when over), winner (-1 while in progress),
 * empty cells, pieces in hand of P0 and P1, score of P0 and P1, moves made.
 */
JNI(void, gameState)(JNIEnv *env, jclass cls, jlong handle, jintArray out)
{
    (void)cls;
    const hr_game *game = game_of(handle);
    jint state[8] = {
        hr_to_move(game),          hr_winner(game),
        hr_empty_count(game),      hr_in_hand(game, HR_P0),
        hr_in_hand(game, HR_P1),   hr_score(game, HR_P0),
        hr_score(game, HR_P1),     hr_ply(game),
    };
    (*env)->SetIntArrayRegion(env, out, 0, 8, state);
}

/* Fills the arrays, one element per cell, with the coordinates. */
JNI(void, gameCoords)(JNIEnv *env, jclass cls, jlong handle, jintArray q,
                      jintArray r)
{
    (void)cls;
    const hr_board *board = hr_game_board(game_of(handle));

    for (jsize c = 0; c < board->cells; c++) {
        jint cq = board->q[c], cr = board->r[c];
        (*env)->SetIntArrayRegion(env, q, c, 1, &cq);
        (*env)->SetIntArrayRegion(env, r, c, 1, &cr);
    }
}

/* Fills out, one element per cell, with the hr_cell contents. */
JNI(void, gameCells)(JNIEnv *env, jclass cls, jlong handle, jintArray out)
{
    (void)cls;
    const hr_game *game = game_of(handle);
    const hr_pos *pos = hr_game_position(game);

    for (jsize c = 0; c < hr_cell_count(game); c++) {
        jint contents = hr_pos_cell(pos, c);
        (*env)->SetIntArrayRegion(env, out, c, 1, &contents);
    }
}

/* Cells of the board that a sweep covers beyond its origin, or -1. */
JNI(jint, gameRayLength)(JNIEnv *env, jclass cls, jlong handle, jint cell,
                         jint dir)
{
    (void)env;
    (void)cls;
    const hr_game *game = game_of(handle);
    return hr_pos_ray_length(hr_game_board(game), hr_game_position(game), cell,
                             (hr_dir)dir);
}

/* The action of move number index, or -1. */
JNI(jint, gameHistory)(JNIEnv *env, jclass cls, jlong handle, jint index)
{
    (void)env;
    (void)cls;
    const hr_game *game = game_of(handle);
    hr_move move;
    hr_action action;

    if (hr_history_move(game, index, &move) != HR_OK ||
        hr_action_encode(hr_game_board(game), move, &action) != HR_OK)
        return -1;
    return action;
}

/* ================================================================ Searches */

static void search_destroy(app_search *s)
{
    if (s != NULL) {
        free(s->nodes);
        free(s->table);
        free(s);
    }
}

/*
 * Starts a search of the current position of a game. Returns 0 if the game is
 * over or there is not enough memory.
 */
JNI(jlong, searchNew)(JNIEnv *env, jclass cls, jlong game_handle, jlong seed)
{
    (void)env;
    (void)cls;
    const hr_game *game = game_of(game_handle);

    if (hr_is_over(game))
        return 0;
    app_search *s = calloc(1, sizeof *s);
    if (s == NULL)
        return 0;

    /* Settle for a smaller tree on a device that is short of memory. */
    size_t nodes = SEARCH_NODES;
    while ((s->nodes = malloc(nodes * sizeof *s->nodes)) == NULL &&
           nodes / 2 >= HR_MCTS_MIN_NODES)
        nodes /= 2;
    if (s->nodes == NULL ||
        hr_mcts_init(&s->mcts, hr_game_board(game), hr_game_position(game),
                     s->nodes, nodes, (uint64_t)seed) != HR_OK) {
        search_destroy(s);
        return 0;
    }

    /* The table is optional: go on without it if it cannot be had. */
    s->table = malloc(nodes / 4 * sizeof *s->table);
    if (s->table != NULL)
        hr_mcts_set_table(&s->mcts, s->table, nodes / 4);
    return (jlong)(intptr_t)s;
}

JNI(void, searchFree)(JNIEnv *env, jclass cls, jlong handle)
{
    (void)env;
    (void)cls;
    search_destroy(search_of(handle));
}

/* Runs iterations, of all threads together. Returns an hr_status. */
JNI(jint, searchRun)(JNIEnv *env, jclass cls, jlong handle, jint threads,
                     jint iterations)
{
    (void)env;
    (void)cls;
    if (threads < 1 || iterations < 0)
        return HR_ERR_ARG;
    return hr_parallel_tree_run(&search_of(handle)->mcts, (unsigned)threads,
                                (uint32_t)iterations);
}

/*
 * Fills out with: recommended action, its visits, its wins, its proven winner,
 * iterations of the search, proven winner of the searched position. Proven
 * winners are -1 if unknown.
 */
JNI(void, searchResult)(JNIEnv *env, jclass cls, jlong handle, jlongArray out)
{
    (void)cls;
    const hr_mcts *mcts = &search_of(handle)->mcts;
    hr_mcts_move best = hr_mcts_best(mcts);
    jlong result[6] = {
        best.action,
        best.visits,
        best.wins,
        best.proven,
        hr_mcts_iterations(mcts),
        hr_mcts_proven(mcts),
    };
    (*env)->SetLongArrayRegion(env, out, 0, 6, result);
}
