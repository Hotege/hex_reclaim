/**
 * @file hexreclaim_parallel.c
 * @brief Implementation of the parallel random games and searches.
 */
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "hexreclaim_parallel.h"

#include <pthread.h>
#include <string.h>

/** @brief Number of random games a thread takes on at a time. */
#define GROUP 1024

/** @brief Iterations of a search between two looks at the other searches. */
#define BATCH 256

/** @brief Iterations a thread of a shared search takes on at a time. */
#define PORTION 64

/* ================================================================= Threads */

/**
 * @brief Runs a function on several threads and waits for all of them.
 *
 * Call @p i receives the address of element @p i of an array. The calling
 * thread runs call 0, and every call whose thread could not be started.
 *
 * @param work  The function.
 * @param items The array.
 * @param size  Size of an element.
 * @param count Number of calls, from 1 to ::HR_PARALLEL_MAX_THREADS.
 */
static void run_threads(void *(*work)(void *), void *items, size_t size,
                        size_t count)
{
    pthread_t thread[HR_PARALLEL_MAX_THREADS];
    unsigned char started[HR_PARALLEL_MAX_THREADS];
    char *item = items;

    for (size_t i = 1; i < count; i++)
        started[i] =
            pthread_create(&thread[i], NULL, work, item + i * size) == 0;
    work(item);
    for (size_t i = 1; i < count; i++) {
        if (started[i])
            pthread_join(thread[i], NULL);
        else
            work(item + i * size);
    }
}

/* ============================================================ Random games */

/** @brief What the threads that play random games share. */
typedef struct {
    pthread_mutex_t lock; /**< Protects the members below it. */
    uint64_t next;        /**< Number of the next group to play. */
    uint64_t wins[2];     /**< Wins counted so far. */
    const hr_board *board; /**< The board. */
    const hr_pos *pos;     /**< Starting position. */
    uint64_t count;        /**< Number of games. */
    uint64_t seed;         /**< Seed of the games. */
} playout_job;

/**
 * @brief Plays groups of random games until none is left.
 *
 * @param arg Address of a pointer to the ::playout_job.
 * @return NULL.
 */
static void *play_groups(void *arg)
{
    playout_job *job = *(playout_job **)arg;
    uint64_t groups = job->count / GROUP + (job->count % GROUP != 0);
    uint64_t wins[2] = {0, 0};

    for (;;) {
        pthread_mutex_lock(&job->lock);
        uint64_t group = job->next;
        if (group < groups)
            job->next++;
        pthread_mutex_unlock(&job->lock);
        if (group >= groups)
            break;

        /* Seeds of neighboring groups must not give shifted sequences. */
        hr_rng rng;
        hr_rng_seed(&rng, job->seed ^ (group * 0xD1342543DE82EF95ULL));
        hr_rng_seed(&rng, hr_rng_next(&rng));

        uint64_t left = job->count - group * GROUP;
        for (uint64_t i = 0; i < left && i < GROUP; i++) {
            hr_pos p = *job->pos;
            wins[hr_pos_playout(job->board, &p, &rng, HR_PLAY_TO_DECIDED)]++;
        }
    }

    pthread_mutex_lock(&job->lock);
    job->wins[0] += wins[0];
    job->wins[1] += wins[1];
    pthread_mutex_unlock(&job->lock);
    return NULL;
}

hr_status hr_parallel_playouts(const hr_board *board, const hr_pos *pos,
                               uint64_t count, unsigned threads, uint64_t seed,
                               uint64_t wins[2])
{
    if (board == NULL || pos == NULL || wins == NULL ||
        board->radius != pos->radius || threads < 1 ||
        threads > HR_PARALLEL_MAX_THREADS)
        return HR_ERR_ARG;

    playout_job job = {PTHREAD_MUTEX_INITIALIZER, 0, {0, 0}, board, pos,
                       count, seed};
    playout_job *workers[HR_PARALLEL_MAX_THREADS];
    for (unsigned i = 0; i < threads; i++)
        workers[i] = &job;

    /* No more threads than groups of games. */
    uint64_t groups = count / GROUP + (count % GROUP != 0);
    if (groups < threads)
        threads = groups > 0 ? (unsigned)groups : 1;

    run_threads(play_groups, workers, sizeof workers[0], threads);
    pthread_mutex_destroy(&job.lock);
    wins[0] = job.wins[0];
    wins[1] = job.wins[1];
    return HR_OK;
}

/* =========================================================== Shared tree */

/** @brief What the threads of one hr_parallel_tree_run() share. */
typedef struct {
    pthread_mutex_t lock; /**< Protects @ref left. */
    uint32_t left;        /**< Iterations that no thread has taken on yet. */
    hr_mcts *search;      /**< The search. */
} tree_job;

/** @brief The part of one thread. */
typedef struct {
    tree_job *job; /**< The shared state. */
    hr_rng rng;    /**< Generator of the thread. */
} tree_worker;

/**
 * @brief Runs portions of the iterations of a shared search until none is left
 *        or the search cannot go on.
 *
 * @param arg The ::tree_worker.
 * @return NULL.
 */
static void *grow_tree(void *arg)
{
    tree_worker *w = arg;
    tree_job *job = w->job;

    for (;;) {
        pthread_mutex_lock(&job->lock);
        uint32_t portion = job->left < PORTION ? job->left : PORTION;
        job->left -= portion;
        pthread_mutex_unlock(&job->lock);
        /* Fewer iterations: proven, or the visit count is full. */
        if (portion == 0 ||
            hr_mcts_run_shared(job->search, &w->rng, portion) < portion)
            return NULL;
    }
}

hr_status hr_parallel_tree_run(hr_mcts *search, unsigned threads,
                               uint32_t iterations)
{
    if (search == NULL || threads < 1 || threads > HR_PARALLEL_MAX_THREADS)
        return HR_ERR_ARG;
    if (threads == 1 || !hr_mcts_shared_supported()) {
        hr_mcts_run(search, iterations);
        return HR_OK;
    }

    tree_job job = {PTHREAD_MUTEX_INITIALIZER, iterations, search};
    tree_worker workers[HR_PARALLEL_MAX_THREADS];
    for (unsigned i = 0; i < threads; i++) {
        workers[i].job = &job;
        hr_rng_seed(&workers[i].rng, hr_rng_next(&search->rng));
    }

    run_threads(grow_tree, workers, sizeof workers[0], threads);
    pthread_mutex_destroy(&job.lock);
    return HR_OK;
}

/* ======================================================= Separate searches */

/** @brief What the threads of one hr_parallel_run() share. */
typedef struct {
    pthread_mutex_t lock; /**< Protects @ref proven. */
    int proven;           /**< Non-zero once a search has proven the root. */
} search_job;

/** @brief The part of one thread. */
typedef struct {
    search_job *job;     /**< The shared state. */
    hr_mcts *search;     /**< The search of the thread. */
    uint32_t iterations; /**< Iterations to run. */
} search_worker;

/**
 * @brief Runs one search in batches until it is done or another has a proof.
 *
 * @param arg The ::search_worker.
 * @return NULL.
 */
static void *run_search(void *arg)
{
    search_worker *w = arg;
    uint32_t left = w->iterations;

    for (;;) {
        int own = hr_mcts_proven(w->search) != HR_NOBODY;
        pthread_mutex_lock(&w->job->lock);
        w->job->proven |= own;
        int stop = w->job->proven;
        pthread_mutex_unlock(&w->job->lock);
        if (stop || left == 0)
            return NULL;

        uint32_t batch = left < BATCH ? left : BATCH;
        if (hr_mcts_run(w->search, batch) == 0)
            return NULL; /* proven, or the visit counts are full */
        left -= batch;
    }
}

/**
 * @brief Tests whether searches may run side by side.
 *
 * @param searches The searches.
 * @param count    Number of searches.
 * @return `true` if they search the same position with memory of their own.
 */
static bool fit_together(const hr_mcts *searches, size_t count)
{
    for (size_t i = 1; i < count; i++) {
        if (memcmp(&searches[i].root, &searches[0].root,
                   sizeof searches[0].root) != 0)
            return false;
        for (size_t k = 0; k < i; k++) {
            if (searches[i].nodes == searches[k].nodes ||
                (searches[i].table != NULL &&
                 searches[i].table == searches[k].table))
                return false;
        }
    }
    return true;
}

hr_status hr_parallel_run(hr_mcts *searches, size_t count, uint32_t iterations)
{
    if (searches == NULL || count < 1 || count > HR_PARALLEL_MAX_THREADS ||
        !fit_together(searches, count))
        return HR_ERR_ARG;

    search_job job = {PTHREAD_MUTEX_INITIALIZER, 0};
    search_worker workers[HR_PARALLEL_MAX_THREADS];
    for (size_t i = 0; i < count; i++) {
        workers[i].job = &job;
        workers[i].search = &searches[i];
        workers[i].iterations = iterations;
    }

    run_threads(run_search, workers, sizeof workers[0], count);
    pthread_mutex_destroy(&job.lock);
    return HR_OK;
}

/**
 * @brief Adds up the statistics of the root moves of several searches.
 *
 * @param      searches The searches.
 * @param      count    Number of searches.
 * @param[out] total    Receives the moves by increasing action.
 * @return The number of moves.
 */
static size_t add_up(const hr_mcts *searches, size_t count,
                     hr_mcts_move total[HR_MAX_MOVES])
{
    /* 1 + the place of each action in the list; 0 if not yet listed. */
    uint16_t place[HR_ACTION_LIMIT];
    hr_mcts_move one[HR_MAX_MOVES];
    size_t listed = 0;

    memset(place, 0, sizeof place);
    for (size_t i = 0; i < count; i++) {
        size_t moves = hr_mcts_moves(&searches[i], one, HR_MAX_MOVES);
        for (size_t k = 0; k < moves; k++) {
            hr_action a = one[k].action;
            if (place[a] == 0) {
                if (listed == HR_MAX_MOVES)
                    continue; /* cannot happen with equal positions */
                total[listed] = one[k];
                place[a] = (uint16_t)++listed;
                continue;
            }
            hr_mcts_move *m = &total[place[a] - 1];
            m->visits = one[k].visits > UINT32_MAX - m->visits
                            ? UINT32_MAX
                            : m->visits + one[k].visits;
            m->wins = one[k].wins > UINT32_MAX - m->wins
                          ? UINT32_MAX
                          : m->wins + one[k].wins;
            if (one[k].proven != HR_NOBODY)
                m->proven = one[k].proven;
        }
    }

    /* Order the list by action, using the places noted above. */
    hr_mcts_move sorted[HR_MAX_MOVES];
    size_t n = 0;
    for (size_t a = 0; a < HR_ACTION_LIMIT; a++) {
        if (place[a] != 0)
            sorted[n++] = total[place[a] - 1];
    }
    memcpy(total, sorted, n * sizeof *total);
    return n;
}

size_t hr_parallel_moves(const hr_mcts *searches, size_t count,
                         hr_mcts_move *out, size_t cap)
{
    hr_mcts_move total[HR_MAX_MOVES];
    size_t moves = add_up(searches, count, total);

    for (size_t i = 0; out != NULL && i < moves && i < cap; i++)
        out[i] = total[i];
    return moves;
}

hr_mcts_move hr_parallel_best(const hr_mcts *searches, size_t count)
{
    hr_mcts_move total[HR_MAX_MOVES];
    size_t moves = add_up(searches, count, total);
    hr_player mover = (hr_player)searches[0].root.turn;
    size_t best = 0;
    int best_rank = -1;

    for (size_t i = 0; i < moves; i++) {
        /* 2: proven win, 1: open, 0: proven loss. */
        int rank = total[i].proven == HR_NOBODY ? 1
                   : total[i].proven == mover   ? 2
                                                : 0;
        if (rank > best_rank ||
            (rank == best_rank &&
             (total[i].visits > total[best].visits ||
              (total[i].visits == total[best].visits &&
               total[i].wins > total[best].wins)))) {
            best_rank = rank;
            best = i;
        }
    }
    return total[best];
}

hr_player hr_parallel_proven(const hr_mcts *searches, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        hr_player winner = hr_mcts_proven(&searches[i]);
        if (winner != HR_NOBODY)
            return winner;
    }
    return HR_NOBODY;
}
