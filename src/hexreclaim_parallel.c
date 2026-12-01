/**
 * @file hexreclaim_parallel.c
 * @brief Implementation of the parallel random games and searches.
 *
 * On Windows the threads and locks are those of the system, which must be Vista
 * or later; elsewhere they are those of POSIX. Only the first section, below,
 * differs between the two.
 */
#ifdef _WIN32
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600 /* Vista, which added slim reader/writer locks */
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#elif !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "hexreclaim_parallel.h"

#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <process.h>
#else
#include <pthread.h>
#endif

/** @brief Number of random games a thread takes on at a time. */
#define GROUP 1024

/** @brief Iterations of a search between two looks at the other searches. */
#define BATCH 256

/** @brief Iterations a thread of a shared search takes on at a time. */
#define PORTION 64

/** @brief Number of actions whose statistics are added up in one pass. */
#define WINDOW 2048

/* ================================================================== System */

#ifdef _WIN32

/** @brief A thread of the system. */
typedef HANDLE system_thread;
/** @brief A lock of the system, which one thread at a time can hold. */
typedef SRWLOCK system_lock;
/** @brief Initial value of a ::system_lock. */
#define LOCK_INITIALIZER SRWLOCK_INIT

#else

/** @brief A thread of the system. */
typedef pthread_t system_thread;
/** @brief A lock of the system, which one thread at a time can hold. */
typedef pthread_mutex_t system_lock;
/** @brief Initial value of a ::system_lock. */
#define LOCK_INITIALIZER PTHREAD_MUTEX_INITIALIZER

#endif

/** @brief A call that a thread of its own is to make. */
typedef struct {
    void (*work)(void *); /**< The function. */
    void *item;           /**< Its argument. */
    system_thread thread; /**< The thread, if it was started. */
    bool started;         /**< Whether it was started. */
} thread_call;

#ifdef _WIN32

/** @brief Waits for a lock and takes it. */
static void lock_acquire(system_lock *lock)
{
    AcquireSRWLockExclusive(lock);
}

/** @brief Gives up a lock. */
static void lock_release(system_lock *lock)
{
    ReleaseSRWLockExclusive(lock);
}

/** @brief Frees what a lock holds, once no thread uses it any more. */
static void lock_destroy(system_lock *lock)
{
    (void)lock; /* nothing to free */
}

/** @brief Makes the call of a new thread. */
static unsigned __stdcall thread_entry(void *arg)
{
    const thread_call *call = arg;

    call->work(call->item);
    return 0;
}

/** @brief Starts a thread for a call; `false` if the system refuses. */
static bool thread_start(thread_call *call)
{
    /* Unlike CreateThread(), this sets up the C library for the thread. */
    uintptr_t handle = _beginthreadex(NULL, 0, thread_entry, call, 0, NULL);

    if (handle == 0)
        return false;
    call->thread = (HANDLE)handle;
    return true;
}

/** @brief Waits for a started thread to end and releases it. */
static void thread_join(thread_call *call)
{
    WaitForSingleObject(call->thread, INFINITE);
    CloseHandle(call->thread);
}

#else

/** @brief Waits for a lock and takes it. */
static void lock_acquire(system_lock *lock)
{
    pthread_mutex_lock(lock);
}

/** @brief Gives up a lock. */
static void lock_release(system_lock *lock)
{
    pthread_mutex_unlock(lock);
}

/** @brief Frees what a lock holds, once no thread uses it any more. */
static void lock_destroy(system_lock *lock)
{
    pthread_mutex_destroy(lock);
}

/** @brief Makes the call of a new thread. */
static void *thread_entry(void *arg)
{
    const thread_call *call = arg;

    call->work(call->item);
    return NULL;
}

/** @brief Starts a thread for a call; `false` if the system refuses. */
static bool thread_start(thread_call *call)
{
    return pthread_create(&call->thread, NULL, thread_entry, call) == 0;
}

/** @brief Waits for a started thread to end and releases it. */
static void thread_join(thread_call *call)
{
    pthread_join(call->thread, NULL);
}

#endif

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
static void run_threads(void (*work)(void *), void *items, size_t size,
                        size_t count)
{
    thread_call calls[HR_PARALLEL_MAX_THREADS];
    char *item = items;

    for (size_t i = 1; i < count; i++) {
        calls[i].work = work;
        calls[i].item = item + i * size;
        calls[i].started = thread_start(&calls[i]);
    }
    work(item);
    for (size_t i = 1; i < count; i++) {
        if (calls[i].started)
            thread_join(&calls[i]);
        else
            work(calls[i].item);
    }
}

/* ============================================================ Random games */

/** @brief What the threads that play random games share. */
typedef struct {
    system_lock lock;      /**< Protects the members below it. */
    uint64_t next;         /**< Number of the next group to play. */
    uint64_t wins[2];      /**< Wins counted so far. */
    const hr_board *board; /**< The board. */
    const hr_pos *pos;     /**< Starting position. */
    uint64_t count;        /**< Number of games. */
    uint64_t seed;         /**< Seed of the games. */
} playout_job;

/**
 * @brief Plays groups of random games until none is left.
 *
 * @param arg Address of a pointer to the ::playout_job.
 */
static void play_groups(void *arg)
{
    playout_job *job = *(playout_job **)arg;
    uint64_t groups = job->count / GROUP + (job->count % GROUP != 0);
    uint64_t wins[2] = {0, 0};

    for (;;) {
        lock_acquire(&job->lock);
        uint64_t group = job->next;
        if (group < groups)
            job->next++;
        lock_release(&job->lock);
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

    lock_acquire(&job->lock);
    job->wins[0] += wins[0];
    job->wins[1] += wins[1];
    lock_release(&job->lock);
}

hr_status hr_parallel_playouts(const hr_board *board, const hr_pos *pos,
                               uint64_t count, unsigned threads, uint64_t seed,
                               uint64_t wins[2])
{
    if (board == NULL || pos == NULL || wins == NULL ||
        board->radius != pos->radius || threads < 1 ||
        threads > HR_PARALLEL_MAX_THREADS)
        return HR_ERR_ARG;

    playout_job job = {LOCK_INITIALIZER, 0, {0, 0}, board, pos,
                       count, seed};
    playout_job *workers[HR_PARALLEL_MAX_THREADS];
    for (unsigned i = 0; i < threads; i++)
        workers[i] = &job;

    /* No more threads than groups of games. */
    uint64_t groups = count / GROUP + (count % GROUP != 0);
    if (groups < threads)
        threads = groups > 0 ? (unsigned)groups : 1;

    run_threads(play_groups, workers, sizeof workers[0], threads);
    lock_destroy(&job.lock);
    wins[0] = job.wins[0];
    wins[1] = job.wins[1];
    return HR_OK;
}

/* =========================================================== Shared tree */

/** @brief What the threads of one hr_parallel_tree_run() share. */
typedef struct {
    system_lock lock; /**< Protects @ref left. */
    uint32_t left;    /**< Iterations that no thread has taken on yet. */
    hr_mcts *search;  /**< The search. */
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
 */
static void grow_tree(void *arg)
{
    tree_worker *w = arg;
    tree_job *job = w->job;

    for (;;) {
        lock_acquire(&job->lock);
        uint32_t portion = job->left < PORTION ? job->left : PORTION;
        job->left -= portion;
        lock_release(&job->lock);
        /* Fewer iterations: proven, or the visit count is full. */
        if (portion == 0 ||
            hr_mcts_run_shared(job->search, &w->rng, portion) < portion)
            return;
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

    tree_job job = {LOCK_INITIALIZER, iterations, search};
    tree_worker workers[HR_PARALLEL_MAX_THREADS];
    for (unsigned i = 0; i < threads; i++) {
        workers[i].job = &job;
        hr_rng_seed(&workers[i].rng, hr_rng_next(&search->rng));
    }

    run_threads(grow_tree, workers, sizeof workers[0], threads);
    lock_destroy(&job.lock);
    return HR_OK;
}

/* ======================================================= Separate searches */

/** @brief What the threads of one hr_parallel_run() share. */
typedef struct {
    system_lock lock; /**< Protects @ref proven. */
    int proven;       /**< Non-zero once a search has proven the root. */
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
 */
static void run_search(void *arg)
{
    search_worker *w = arg;
    uint32_t left = w->iterations;

    for (;;) {
        int own = hr_mcts_proven(w->search) != HR_NOBODY;
        lock_acquire(&w->job->lock);
        w->job->proven |= own;
        int stop = w->job->proven;
        lock_release(&w->job->lock);
        if (stop || left == 0)
            return;

        uint32_t batch = left < BATCH ? left : BATCH;
        if (hr_mcts_run(w->search, batch) == 0)
            return; /* proven, or the visit counts are full */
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

    search_job job = {LOCK_INITIALIZER, 0};
    search_worker workers[HR_PARALLEL_MAX_THREADS];
    for (size_t i = 0; i < count; i++) {
        workers[i].job = &job;
        workers[i].search = &searches[i];
        workers[i].iterations = iterations;
    }

    run_threads(run_search, workers, sizeof workers[0], count);
    lock_destroy(&job.lock);
    return HR_OK;
}

/**
 * @brief Adds up the statistics of those root moves of several searches whose
 *        actions lie in a window.
 *
 * The moves are taken window by window, as a buffer for all of them would be
 * large with a large ::HR_MAX_RADIUS.
 *
 * @param      searches The searches.
 * @param      count    Number of searches.
 * @param      first    First action of the window.
 * @param[out] total    Receives the moves of the window by increasing action.
 * @return The number of moves.
 */
static size_t add_up(const hr_mcts *searches, size_t count, size_t first,
                     hr_mcts_move total[WINDOW])
{
    /* Move of action first + k in total[k], if it has been seen. */
    bool seen[WINDOW];

    memset(seen, 0, sizeof seen);
    for (size_t i = 0; i < count; i++) {
        size_t moves = hr_mcts_moves(&searches[i], NULL, 0);
        for (size_t k = 0; k < moves; k++) {
            hr_mcts_move one = hr_mcts_move_at(&searches[i], k);
            /* Actions before the window wrap around to large values. */
            size_t slot = (size_t)one.action - first;
            if (slot >= WINDOW)
                continue;
            if (!seen[slot]) {
                total[slot] = one;
                seen[slot] = true;
                continue;
            }
            hr_mcts_move *m = &total[slot];
            m->visits = one.visits > UINT32_MAX - m->visits
                            ? UINT32_MAX
                            : m->visits + one.visits;
            m->wins = one.wins > UINT32_MAX - m->wins ? UINT32_MAX
                                                       : m->wins + one.wins;
            if (one.proven != HR_NOBODY)
                m->proven = one.proven;
        }
    }

    /* Close the gaps. A move never moves up, so none is overwritten. */
    size_t n = 0;
    for (size_t slot = 0; slot < WINDOW; slot++) {
        if (seen[slot])
            total[n++] = total[slot];
    }
    return n;
}

/**
 * @brief Gets the number of action codes of the board of a search.
 *
 * @param search The search.
 * @return One more than the largest action.
 */
static size_t action_codes(const hr_mcts *search)
{
    return (size_t)search->board.cells * HR_ACTIONS_PER_CELL;
}

size_t hr_parallel_moves(const hr_mcts *searches, size_t count,
                         hr_mcts_move *out, size_t cap)
{
    hr_mcts_move window[WINDOW];
    size_t total = 0;

    for (size_t first = 0; first < action_codes(searches); first += WINDOW) {
        size_t moves = add_up(searches, count, first, window);
        for (size_t i = 0; i < moves; i++, total++) {
            if (out != NULL && total < cap)
                out[total] = window[i];
        }
    }
    return total;
}

hr_mcts_move hr_parallel_best(const hr_mcts *searches, size_t count)
{
    hr_mcts_move window[WINDOW];
    hr_mcts_move best = {0, 0, 0, HR_NOBODY};
    hr_player mover = (hr_player)searches[0].root.turn;
    int best_rank = -1;

    for (size_t first = 0; first < action_codes(searches); first += WINDOW) {
        size_t moves = add_up(searches, count, first, window);
        for (size_t i = 0; i < moves; i++) {
            /* 2: proven win, 1: open, 0: proven loss. */
            int rank = window[i].proven == HR_NOBODY ? 1
                       : window[i].proven == mover   ? 2
                                                     : 0;
            if (rank > best_rank ||
                (rank == best_rank &&
                 (window[i].visits > best.visits ||
                  (window[i].visits == best.visits &&
                   window[i].wins > best.wins)))) {
                best_rank = rank;
                best = window[i];
            }
        }
    }
    return best;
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
