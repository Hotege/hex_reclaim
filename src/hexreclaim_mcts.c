/**
 * @file hexreclaim_mcts.c
 * @brief Implementation of the Monte Carlo tree search.
 *
 * Nodes hold no positions: each iteration replays the moves from a copy of the
 * root position. The children of a node are allocated together and shuffled, so
 * visiting unvisited children in order tries them in random order.
 *
 * A node stands for a move: its statistics are those of the move into it. With
 * a transposition table, nodes whose moves lead to equal positions point to one
 * common block of children, which turns the tree into a directed acyclic graph.
 * There can be no cycles, because every move advances at least one cell from
 * empty to piece or from piece to claimed, and no cell ever goes back.
 *
 * hr_mcts_advance() keeps the blocks reachable from the new root and slides
 * them together at the front of the node array, in their old order. Because
 * blocks can be shared, many nodes may point to one block. To update them
 * without further memory, the pointers to a block are chained into its first
 * node (Jonkers' threading compaction): the visit count of that node holds the
 * index of one referring node, whose child index holds the next one, and so on;
 * the last one holds the displaced visit count. Following the chain once the
 * new place of the block is known updates every pointer.
 *
 * Threads can share a search, see hr_mcts_run_shared(). The code that runs
 * iterations serves both cases: its argument `shared` is a constant in each
 * caller, and every access to memory that other threads may write goes through
 * the functions load(), replace(), add(), store() and enter(), which are atomic
 * in a shared search and plain otherwise. The atomic operations are those of
 * GCC and compatible compilers, or the intrinsics of Microsoft's compiler on
 * x86 and x64. All atomic accesses are sequentially consistent; they cost
 * little next to a playout. In a shared search:
 *
 * - A node gets its children from one thread, which claims it first by setting
 *   the busy bit, fills the children and then publishes their number. Others
 *   look at the children, and at hr_mcts_node::first_child, only after they
 *   have seen the number. It does not change any more.
 * - Blocks of nodes are reserved by moving hr_mcts::used.
 * - A table slot is claimed by writing ::ENTRY_BUSY into it, and published by
 *   writing the index of the children over that. A published slot does not
 *   change. Two threads may enter equal positions into different slots, or
 *   expand two nodes of equal positions; that costs memory, nothing else.
 * - A visit is counted on the way down, the win on the way back: the virtual
 *   loss.
 * - A proof is set once. The threads that set the last proofs among the
 *   children of a node cannot both miss the other's, so one of them proves the
 *   node.
 */
#include "hexreclaim_mcts.h"

#include <math.h>
#include <string.h>

/** @brief Number of table slots examined for one position. */
#define TABLE_PROBES 8

/**
 * @brief Most levels of the tree that relearn() descends, as each takes the
 *        stack space of a position. With the default ::HR_MAX_RADIUS this is
 *        more than the moves of the longest game.
 */
#define RELEARN_DEPTH ((int)(262144 / sizeof(hr_pos)))

/**
 * @brief hr_mcts_entry::first_child of a slot that a thread is writing. No
 *        block of children starts at this index.
 */
#define ENTRY_BUSY UINT32_MAX

/**
 * @name Marks in hr_mcts_node::info, used while the tree is compacted
 * @{
 */
#define MARK_LIVE 0x10000000u  /**< The node is kept. */
#define MARK_FIRST 0x20000000u /**< The node is the first of a block that is
                                    kept. */
#define MARK_CHAIN 0x40000000u /**< Its visit count starts a chain of referring
                                    nodes. */
#define MARK_LAST 0x80000000u  /**< Its child index ends a chain: it holds the
                                    visit count that the chain displaced. */
/** @} */

/* Fails to compile if the parts of a node became too narrow. */
typedef char hr_mcts_children_fit[(HR_MAX_MOVES <= HR_MCTS_INFO_CHILDREN)
                                      ? 1 : -1];
#if HR_MAX_RADIUS == 8
typedef char hr_mcts_actions_fit[(HR_ACTION_LIMIT - 1 <=
                                  (HR_MCTS_INFO_ACTION >>
                                   HR_MCTS_INFO_ACTION_SHIFT)) ? 1 : -1];
#endif

/*
 * Whether threads can share a search, and with which atomic operations: the
 * builtins of GCC if the compiler offers them and the processor can do them on
 * 32 bits without locks, or the intrinsics of Microsoft's compiler on x86 and
 * x64.
 */
#ifndef HR_NO_BUILTINS
#if defined(__ATOMIC_SEQ_CST) && defined(__GCC_ATOMIC_INT_LOCK_FREE)
#if __GCC_ATOMIC_INT_LOCK_FREE == 2
#define ATOMICS_GCC
#endif
#elif defined(_MSC_VER) && (defined(_M_IX86) || defined(_M_X64)) && \
    !defined(_M_ARM64EC)
#define ATOMICS_MSVC
#include <intrin.h>
#endif
#endif
#if defined(ATOMICS_GCC) || defined(ATOMICS_MSVC)
#define SHARED_SEARCH 1
#else
#define SHARED_SEARCH 0
#endif

/* ====================================================== Atomic operations */

/*
 * sync_load(), sync_replace(), sync_fetch_add() and sync_store() read, compare
 * and exchange, add to and write a 32-bit word, each as one sequentially
 * consistent step. They exist only if SHARED_SEARCH is 1.
 */
#if defined(ATOMICS_GCC)

static inline uint32_t sync_load(const uint32_t *word)
{
    return __atomic_load_n(word, __ATOMIC_SEQ_CST);
}

static inline bool sync_replace(uint32_t *word, uint32_t *expected,
                                uint32_t desired)
{
    return __atomic_compare_exchange_n(word, expected, desired, false,
                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
}

static inline uint32_t sync_fetch_add(uint32_t *word, uint32_t amount)
{
    return __atomic_fetch_add(word, amount, __ATOMIC_SEQ_CST);
}

static inline void sync_store(uint32_t *word, uint32_t value)
{
    __atomic_store_n(word, value, __ATOMIC_SEQ_CST);
}

#elif defined(ATOMICS_MSVC)

/* The intrinsics work on long, which Windows gives 32 bits. */
typedef char hr_mcts_long_fits[sizeof(long) == sizeof(uint32_t) ? 1 : -1];

static inline uint32_t sync_load(const uint32_t *word)
{
    /*
     * On x86 and x64 a plain load is sequentially consistent if every store is
     * a locked instruction, as those below are. The barrier keeps the compiler
     * from moving later accesses before the load.
     */
    uint32_t value = (uint32_t)*(const volatile long *)word;
#pragma warning(suppress : 4996) /* _ReadWriteBarrier() is deprecated */
    _ReadWriteBarrier();
    return value;
}

static inline bool sync_replace(uint32_t *word, uint32_t *expected,
                                uint32_t desired)
{
    uint32_t found = (uint32_t)_InterlockedCompareExchange(
        (volatile long *)word, (long)desired, (long)*expected);

    if (found == *expected)
        return true;
    *expected = found;
    return false;
}

static inline uint32_t sync_fetch_add(uint32_t *word, uint32_t amount)
{
    return (uint32_t)_InterlockedExchangeAdd((volatile long *)word,
                                             (long)amount);
}

static inline void sync_store(uint32_t *word, uint32_t value)
{
    _InterlockedExchange((volatile long *)word, (long)value);
}

#endif

/* ========================================================== Shared memory */

/**
 * @brief Reads a word that other threads of a shared search may write.
 *
 * @param word   The word.
 * @param shared Whether the search is shared.
 * @return Its value.
 */
static inline uint32_t load(const uint32_t *word, bool shared)
{
#if SHARED_SEARCH
    if (shared)
        return sync_load(word);
#endif
    (void)shared;
    return *word;
}

/**
 * @brief Replaces a word if it still holds the value expected.
 *
 * @param         word     The word.
 * @param[in,out] expected The value expected; receives the value found if it is
 *                         another one.
 * @param         desired  The new value.
 * @param         shared   Whether the search is shared.
 * @return `true` if the word was replaced.
 */
static inline bool replace(uint32_t *word, uint32_t *expected,
                           uint32_t desired, bool shared)
{
#if SHARED_SEARCH
    if (shared)
        return sync_replace(word, expected, desired);
#endif
    (void)shared;
    if (*word != *expected) {
        *expected = *word;
        return false;
    }
    *word = desired;
    return true;
}

/**
 * @brief Adds to a counter.
 *
 * @param word   The counter.
 * @param amount What to add.
 * @param shared Whether the search is shared.
 */
static inline void add(uint32_t *word, uint32_t amount, bool shared)
{
#if SHARED_SEARCH
    if (shared) {
        sync_fetch_add(word, amount);
        return;
    }
#endif
    (void)shared;
    *word += amount;
}

/**
 * @brief Writes a word that other threads of a shared search may read.
 *
 * @param word   The word.
 * @param value  The new value.
 * @param shared Whether the search is shared.
 */
static inline void store(uint32_t *word, uint32_t value, bool shared)
{
#if SHARED_SEARCH
    if (shared) {
        sync_store(word, value);
        return;
    }
#endif
    (void)shared;
    *word = value;
}

/* ================================================================== Nodes */

/**
 * @brief Encodes a proven winner as hr_mcts_info_proven() returns it.
 *
 * @param winner ::HR_P0 or ::HR_P1.
 * @return The value.
 */
static unsigned proof_of(int winner)
{
    return 1u + (unsigned)winner;
}

/**
 * @brief Decodes the value of hr_mcts_info_proven().
 *
 * @param proven The value.
 * @return The proven winner, or ::HR_NOBODY.
 */
static hr_player proven_winner(unsigned proven)
{
    return proven == 0 ? HR_NOBODY : (hr_player)(proven - 1);
}

/**
 * @brief Gets the number of children of a node.
 *
 * Only after this has returned a number other than 0 may the index of the first
 * child be read in a shared search.
 *
 * @param node   The node.
 * @param shared Whether the search is shared.
 * @return The number; 0 if not expanded.
 */
static inline unsigned children_of(const hr_mcts_node *node, bool shared)
{
    return hr_mcts_info_children(load(&node->info, shared));
}

/**
 * @brief Gets the proof of a node.
 *
 * @param node   The node.
 * @param shared Whether the search is shared.
 * @return 0, or proof_of() the proven winner.
 */
static inline unsigned proof_in(const hr_mcts_node *node, bool shared)
{
    return hr_mcts_info_proven(load(&node->info, shared));
}

/**
 * @brief Gets the action that leads to a node.
 *
 * @param node   The node.
 * @param shared Whether the search is shared.
 * @return The action.
 */
static inline hr_action action_of(const hr_mcts_node *node, bool shared)
{
#if HR_MAX_RADIUS == 8
    return hr_mcts_info_action(load(&node->info, shared));
#else
    /* Written before the node was published, and not changed after that. */
    (void)shared;
    return hr_mcts_node_action(node);
#endif
}

/**
 * @brief Makes a node stand for a move into a position not yet visited.
 *
 * @param node   A node that no other thread can see yet.
 * @param action The move.
 */
static inline void init_node(hr_mcts_node *node, hr_action action)
{
    node->visits = 0;
    node->wins = 0;
    node->first_child = 0;
#if HR_MAX_RADIUS == 8
    node->info = (uint32_t)action << HR_MCTS_INFO_ACTION_SHIFT;
#else
    node->info = 0;
    node->action = action;
#endif
}

/**
 * @brief Removes the action of a node that becomes the root.
 *
 * @param node The node.
 */
static inline void clear_action(hr_mcts_node *node)
{
#if HR_MAX_RADIUS == 8
    node->info &= ~HR_MCTS_INFO_ACTION;
#else
    node->action = 0;
#endif
}

/**
 * @brief Proves a node, unless it is proven already.
 *
 * @param node   The node.
 * @param proof  proof_of() the winner.
 * @param shared Whether the search is shared.
 */
static void set_proof(hr_mcts_node *node, unsigned proof, bool shared)
{
    uint32_t info = load(&node->info, shared);

    while (hr_mcts_info_proven(info) == 0 &&
           !replace(&node->info, &info,
                    info | (uint32_t)proof << HR_MCTS_INFO_PROVEN_SHIFT,
                    shared)) {
    }
}

/**
 * @brief Claims a node without children, to give it some.
 *
 * @param node   The node.
 * @param shared Whether the search is shared.
 * @return `false` if the node has children or another thread has claimed it.
 */
static bool claim(hr_mcts_node *node, bool shared)
{
    uint32_t info = load(&node->info, shared);

    do {
        if ((info & (HR_MCTS_INFO_BUSY | HR_MCTS_INFO_CHILDREN)) != 0)
            return false;
    } while (!replace(&node->info, &info, info | HR_MCTS_INFO_BUSY, shared));
    return true;
}

/**
 * @brief Ends the claim of a node and publishes its children.
 *
 * @param node     A claimed node.
 * @param children Their number, 0 if the node got none. The index of the first
 *                 one must have been written.
 * @param shared   Whether the search is shared.
 */
static void release(hr_mcts_node *node, unsigned children, bool shared)
{
    uint32_t info = load(&node->info, shared);

    while (!replace(&node->info, &info,
                    (info & ~HR_MCTS_INFO_BUSY) | children, shared)) {
    }
}

/* ===================================================== Transposition table */

/**
 * @brief Finds the table slot of a position.
 *
 * Examines a few slots, starting where the hash points. Entries are never
 * removed, so a free slot ends the search. In a shared search, slots that other
 * threads are writing are passed over, and a free slot may be taken by the time
 * the caller looks at it.
 *
 * @param search A search with a table.
 * @param key    Hash of the position.
 * @param shared Whether the search is shared.
 * @return The slot holding the key, else the free slot where it belongs, else
 *         NULL if all slots examined hold other positions.
 */
static hr_mcts_entry *find_slot(const hr_mcts *search, uint64_t key,
                                bool shared)
{
    uint32_t size = search->table_size;
    uint32_t i = (uint32_t)(((key >> 32) * size) >> 32);

    for (int probe = 0; probe < TABLE_PROBES; probe++) {
        hr_mcts_entry *entry = &search->table[i];
        uint32_t first = load(&entry->first_child, shared);
        if (first == 0 || (first != ENTRY_BUSY && entry->key == key))
            return entry;
        i = i + 1 < size ? i + 1 : 0;
    }
    return NULL;
}

/**
 * @brief Gives a node the children of an equal position expanded earlier.
 *
 * @param search The search.
 * @param node   A node without children.
 * @param pos    The position of the node.
 * @param shared Whether the search is shared.
 * @return `true` if the node got children this way.
 */
static bool share(const hr_mcts *search, hr_mcts_node *node, const hr_pos *pos,
                  bool shared)
{
    if (search->table_size == 0)
        return false;

    uint64_t key = hr_pos_hash(pos);
    const hr_mcts_entry *entry = find_slot(search, key, shared);
    if (entry == NULL)
        return false;
    uint32_t first = load(&entry->first_child, shared);
    /* A free slot may have been taken by now, for any position. */
    if (first == 0 || first == ENTRY_BUSY || entry->key != key ||
        !claim(node, shared))
        return false;
    node->first_child = first;
    release(node, entry->children, shared);
    return true;
}

/**
 * @brief Enters the children of an expanded node into the table, if possible.
 *
 * A shared search keeps the entry it has for a position. Otherwise the last
 * one entered counts.
 *
 * @param search   The search.
 * @param first    Index of the first child.
 * @param children Number of children.
 * @param pos      The position of the node.
 * @param shared   Whether the search is shared.
 */
static void record(const hr_mcts *search, uint32_t first, uint32_t children,
                   const hr_pos *pos, bool shared)
{
    if (search->table_size == 0)
        return;

    uint64_t key = hr_pos_hash(pos);
    for (;;) {
        hr_mcts_entry *entry = find_slot(search, key, shared);
        if (entry == NULL)
            return;
        if (shared) {
            uint32_t found = 0;
            if (!replace(&entry->first_child, &found, ENTRY_BUSY, true)) {
                if (found != ENTRY_BUSY && entry->key == key)
                    return; /* the position is known */
                continue;   /* the slot was taken meanwhile: look again */
            }
        }
        entry->key = key;
        entry->children = children;
        store(&entry->first_child, first, shared);
        return;
    }
}

/* ============================================================= Iterations */

/**
 * @brief Takes unused nodes from the node array.
 *
 * @param search The search.
 * @param count  Number of nodes.
 * @param shared Whether the search is shared.
 * @return Index of the first node, or 0 if there is no room for them.
 */
static uint32_t reserve(hr_mcts *search, uint32_t count, bool shared)
{
    uint32_t used = load(&search->used, shared);

    do {
        if (count > search->capacity - used)
            return 0;
    } while (!replace(&search->used, &used, used + count, shared));
    return used;
}

/**
 * @brief Gives a node its children, if there are any and the node array has
 *        room for them.
 *
 * A visited node that is not proven normally has a game in progress. If two
 * positions have the same hash, the game may be over; there is nothing to
 * expand then.
 *
 * @param search The search.
 * @param node   A node without children.
 * @param pos    The position of the node.
 * @param rng    Generator that orders the children.
 * @param shared Whether the search is shared.
 * @return `true` if the node was expanded. In a shared search it may have
 *         children although this returns `false`, from another thread.
 */
static bool expand(hr_mcts *search, hr_mcts_node *node, const hr_pos *pos,
                   hr_rng *rng, bool shared)
{
    hr_action actions[HR_MAX_MOVES];
    size_t count =
        hr_pos_actions(&search->board, pos, actions, HR_MAX_MOVES);

    if (count == 0 || !claim(node, shared))
        return false;
    uint32_t first = reserve(search, (uint32_t)count, shared);
    if (first == 0) {
        release(node, 0, shared);
        return false;
    }

    /* Take the actions in random order. */
    hr_mcts_node *child = &search->nodes[first];
    for (size_t left = count; left > 0; left--, child++) {
        size_t i = hr_rng_below(rng, (uint32_t)left);

        init_node(child, actions[i]);
        actions[i] = actions[left - 1];
    }
    node->first_child = first;
    release(node, (unsigned)count, shared);
    record(search, first, (uint32_t)count, pos, shared);
    return true;
}

/**
 * @brief Chooses the child to descend into, by UCB1.
 *
 * An unvisited child comes first. Children proven to lose are skipped.
 *
 * @param search The search.
 * @param node   An expanded node that is not proven.
 * @param mover  The player to move at the node.
 * @param shared Whether the search is shared.
 * @return The chosen child.
 */
static inline hr_mcts_node *select_child(const hr_mcts *search,
                                         const hr_mcts_node *node, int mover,
                                         bool shared)
{
    unsigned children = children_of(node, shared);
    hr_mcts_node *child = &search->nodes[node->first_child];
    hr_mcts_node *best = child;
    unsigned loss = proof_of(mover ^ 1);
    uint32_t total;
    double best_value = -1.0;

    if (search->table_size != 0) {
        /*
         * Other nodes may share the children: count the iterations that went
         * through them, and take a win that another path has proven.
         */
        total = 0;
        for (unsigned i = 0; i < children; i++) {
            if (proof_in(&child[i], shared) == proof_of(mover))
                return &child[i];
            total += load(&child[i].visits, shared);
        }
    } else {
        /* A shared search has counted this iteration already. */
        total = load(&node->visits, shared) - (shared ? 1u : 0u);
    }
    double log_visits = total > 1 ? log((double)total) : 0.0;

    for (unsigned i = 0; i < children; i++) {
        uint32_t visits = load(&child[i].visits, shared);
        if (visits == 0)
            return &child[i];
        if (proof_in(&child[i], shared) == loss)
            continue;

        double inverse = 1.0 / (double)visits;
        double value = (double)load(&child[i].wins, shared) * inverse +
                       search->exploration * sqrt(log_visits * inverse);
        if (value > best_value) {
            best_value = value;
            best = &child[i];
        }
    }
    return best;
}

/**
 * @brief Proves a node, if possible, after one of its children was proven.
 *
 * @param search The search.
 * @param node   An expanded node that is not proven.
 * @param mover  The player to move at the node.
 * @param proof  The proof of the child just proven.
 * @param shared Whether the search is shared.
 */
static void prove_from_child(const hr_mcts *search, hr_mcts_node *node,
                             int mover, unsigned proof, bool shared)
{
    if (proof != proof_of(mover)) { /* else one winning move is enough */
        unsigned children = children_of(node, shared);
        const hr_mcts_node *child = &search->nodes[node->first_child];
        for (unsigned i = 0; i < children; i++) {
            if (proof_in(&child[i], shared) != proof)
                return; /* some move is not yet known to lose */
        }
    }
    set_proof(node, proof, shared);
}

/**
 * @brief Counts an iteration that enters a node.
 *
 * A shared search counts it at once, so that other threads see it. Its win is
 * added later: until then it looks like a loss, a virtual loss. Otherwise the
 * visit is counted together with the win.
 *
 * @param node   A node below the root.
 * @param shared Whether the search is shared.
 * @return The number of iterations that entered the node before.
 */
static inline uint32_t enter(hr_mcts_node *node, bool shared)
{
#if SHARED_SEARCH
    if (shared)
        return sync_fetch_add(&node->visits, 1);
#endif
    (void)shared;
    return node->visits;
}

/**
 * @brief Runs one iteration: selection, expansion, playout, backpropagation.
 *
 * @param search A search whose root was not proven.
 * @param rng    Generator for expansion and playout.
 * @param before Iterations that entered the root before; a shared search has
 *               counted this one already.
 * @param shared Whether the search is shared.
 */
static inline void iterate(hr_mcts *search, hr_rng *rng, uint32_t before,
                           bool shared)
{
    uint32_t path[HR_MAX_PLIES + 1];
    int depth = 0;
    hr_pos pos = search->root;
    hr_mcts_node *node = &search->nodes[0];
    path[0] = 0;

    /* Descend while the node has children or can share those of another. */
    while (proof_in(node, shared) == 0 &&
           (children_of(node, shared) != 0 ||
            share(search, node, &pos, shared))) {
        hr_mcts_node *next = select_child(search, node, pos.turn, shared);
        /* Fails only if two positions have the same hash. */
        if (hr_pos_apply(&search->board, &pos, action_of(next, shared)) !=
            HR_OK)
            break;
        node = next;
        path[++depth] = (uint32_t)(node - search->nodes);
        before = enter(node, shared);
    }

    /*
     * A leaf is expanded when it is reached for the second time. In a shared
     * search, the first thread to reach it may not have noticed yet that the
     * winner is certain there, so that is looked at first.
     */
    if (proof_in(node, shared) == 0 && children_of(node, shared) == 0 &&
        before > 0 && (!shared || hr_pos_decided(&pos) == HR_NOBODY) &&
        expand(search, node, &pos, rng, shared)) {
        node = select_child(search, node, pos.turn, shared);
        hr_pos_apply(&search->board, &pos, action_of(node, shared));
        path[++depth] = (uint32_t)(node - search->nodes);
        enter(node, shared);
    }

    unsigned proof = proof_in(node, shared);
    if (proof == 0) {
        hr_player decided = hr_pos_decided(&pos);
        if (decided != HR_NOBODY) {
            proof = proof_of(decided);
            set_proof(node, proof, shared);
        }
    }
    int winner = proof != 0
                     ? (int)proven_winner(proof)
                     : (int)search->playout(&search->board, &pos, rng,
                                            HR_PLAY_TO_DECIDED);

    for (int d = depth; d >= 0; d--) {
        hr_mcts_node *n = &search->nodes[path[d]];
        /* Turns alternate, so the depth tells who moves at the node. */
        int mover = search->root.turn ^ (d & 1);

        if (!shared)
            n->visits++;
        add(&n->wins, winner != mover, shared); /* won by who moved there */
        if (d < depth && proof_in(n, shared) == 0) {
            unsigned below = proof_in(&search->nodes[path[d + 1]], shared);
            if (below != 0)
                prove_from_child(search, n, mover, below, shared);
        }
    }
}

hr_status hr_mcts_init(hr_mcts *search, const hr_board *board,
                       const hr_pos *pos, hr_mcts_node *nodes, size_t capacity,
                       uint64_t seed)
{
    if (search == NULL || board == NULL || pos == NULL || nodes == NULL ||
        board->radius != pos->radius)
        return HR_ERR_ARG;
    if (hr_pos_is_over(pos))
        return HR_ERR_GAME_OVER;
    if (capacity <= hr_pos_actions(board, pos, NULL, 0))
        return HR_ERR_ARG;

    search->board = *board;
    search->root = *pos;
    search->nodes = nodes;
    search->capacity =
        capacity > UINT32_MAX ? UINT32_MAX : (uint32_t)capacity;
    search->used = 1;
    search->table = NULL;
    search->table_size = 0;
    hr_rng_seed(&search->rng, seed);
    search->exploration = HR_MCTS_EXPLORATION;
    search->playout = hr_pos_sweeping_playout;

    init_node(&nodes[0], 0);
    /* Cannot fail: the capacity was checked above. */
    expand(search, &nodes[0], &search->root, &search->rng, false);

    hr_player decided = hr_pos_decided(&search->root);
    if (decided != HR_NOBODY)
        set_proof(&nodes[0], proof_of(decided), false);
    return HR_OK;
}

hr_status hr_mcts_set_table(hr_mcts *search, hr_mcts_entry *table,
                            size_t capacity)
{
    if (search == NULL || table == NULL || capacity == 0 ||
        search->nodes[0].visits != 0)
        return HR_ERR_ARG;

    search->table = table;
    search->table_size =
        capacity > UINT32_MAX ? UINT32_MAX : (uint32_t)capacity;
    memset(table, 0, search->table_size * sizeof *table);
    return HR_OK;
}

/** @brief A block on the path of mark_live(). */
typedef struct {
    uint32_t next; /**< Index of the next node of the block to look at. */
    uint32_t end;  /**< Index behind the block. */
} block_cursor;

/**
 * @brief Marks the root and every block that can be reached from it.
 *
 * @param search The search.
 */
static void mark_live(hr_mcts *search)
{
    hr_mcts_node *nodes = search->nodes;
    block_cursor stack[HR_MAX_PLIES + 1];
    int depth = 1;

    nodes[0].info |= MARK_LIVE | MARK_FIRST;
    stack[0].next = 0;
    stack[0].end = 1;
    while (depth > 0) {
        block_cursor *top = &stack[depth - 1];
        if (top->next == top->end) {
            depth--;
            continue;
        }
        hr_mcts_node *node = &nodes[top->next++];
        unsigned children = children_of(node, false);
        if (children == 0 ||
            (nodes[node->first_child].info & MARK_FIRST) != 0)
            continue;
        /*
         * A path cannot be longer than a game, unless two positions have the
         * same hash. Then the tree is cut here.
         */
        if (depth > HR_MAX_PLIES) {
            node->info &= ~HR_MCTS_INFO_CHILDREN;
            continue;
        }
        uint32_t first = node->first_child, end = first + children;
        for (uint32_t i = first; i < end; i++)
            nodes[i].info |= MARK_LIVE;
        nodes[first].info |= MARK_FIRST;
        stack[depth].next = first;
        stack[depth].end = end;
        depth++;
    }
}

/**
 * @brief Adds a node to the chain of the block it refers to.
 *
 * @param nodes The node array.
 * @param index A node with children.
 */
static void thread_reference(hr_mcts_node *nodes, uint32_t index)
{
    hr_mcts_node *node = &nodes[index];
    hr_mcts_node *head = &nodes[node->first_child];

    if ((head->info & MARK_CHAIN) == 0) {
        head->info |= MARK_CHAIN;
        node->info |= MARK_LAST;
    }
    node->first_child = head->visits;
    head->visits = index;
}

/**
 * @brief Points all nodes in the chain of a block to its new place.
 *
 * @param nodes The node array.
 * @param index First node of a block.
 * @param place New index of the block.
 */
static void unthread_block(hr_mcts_node *nodes, uint32_t index, uint32_t place)
{
    hr_mcts_node *head = &nodes[index];

    if ((head->info & MARK_CHAIN) == 0)
        return;
    head->info &= ~MARK_CHAIN;
    for (uint32_t i = head->visits;;) {
        hr_mcts_node *node = &nodes[i];
        uint32_t link = node->first_child;
        node->first_child = place;
        if ((node->info & MARK_LAST) != 0) {
            node->info &= ~MARK_LAST;
            head->visits = link;
            return;
        }
        i = link;
    }
}

/**
 * @brief Moves everything reachable from the root to the front of the array.
 *
 * @param search The search.
 */
static void compact(hr_mcts *search)
{
    hr_mcts_node *nodes = search->nodes;
    uint32_t place = 0;

    mark_live(search);

    /* Updates the pointers to later blocks and chains those to earlier ones. */
    for (uint32_t i = 0; i < search->used; i++) {
        if ((nodes[i].info & MARK_LIVE) == 0)
            continue;
        if ((nodes[i].info & MARK_FIRST) != 0)
            unthread_block(nodes, i, place);
        if (children_of(&nodes[i], false) != 0)
            thread_reference(nodes, i);
        place++;
    }

    /* Updates the pointers to earlier blocks and moves the nodes. */
    place = 0;
    for (uint32_t i = 0; i < search->used; i++) {
        if ((nodes[i].info & MARK_LIVE) == 0)
            continue;
        if ((nodes[i].info & MARK_FIRST) != 0)
            unthread_block(nodes, i, place);
        nodes[place] = nodes[i];
        nodes[place].info &= ~HR_MCTS_INFO_MARKS;
        place++;
    }
    search->used = place;
}

/**
 * @brief Enters the expanded positions below a node into the table again.
 *
 * Marks the blocks it has seen. Every step down is a move of the game, which
 * bounds the depth, and ::RELEARN_DEPTH bounds the stack on large boards.
 *
 * @param search The search, with a table.
 * @param node   A node.
 * @param pos    The position of the node.
 * @param depth  Levels between the root and the node.
 */
static void relearn(hr_mcts *search, const hr_mcts_node *node,
                    const hr_pos *pos, int depth)
{
    unsigned children = children_of(node, false);
    if (children == 0)
        return;

    hr_mcts_node *child = &search->nodes[node->first_child];
    if ((child->info & MARK_FIRST) != 0)
        return;
    child->info |= MARK_FIRST;
    record(search, node->first_child, children, pos, false);

    for (unsigned i = 0; depth < RELEARN_DEPTH && i < children; i++) {
        if (children_of(&child[i], false) == 0)
            continue;
        hr_pos next = *pos;
        if (hr_pos_apply(&search->board, &next, action_of(&child[i], false)) ==
            HR_OK)
            relearn(search, &child[i], &next, depth + 1);
    }
}

/**
 * @brief Proves the root, if what is known about it and its moves suffices.
 *
 * @param search A search with an expanded root.
 */
static void settle_root(hr_mcts *search)
{
    hr_mcts_node *root = &search->nodes[0];
    hr_player decided = hr_pos_decided(&search->root);

    if (decided != HR_NOBODY) {
        set_proof(root, proof_of(decided), false);
        return;
    }
    unsigned children = children_of(root, false);
    for (unsigned i = 0; i < children && proof_in(root, false) == 0; i++) {
        unsigned proof =
            proof_in(&search->nodes[root->first_child + i], false);
        if (proof != 0)
            prove_from_child(search, root, search->root.turn, proof, false);
    }
}

hr_status hr_mcts_advance(hr_mcts *search, hr_action action)
{
    if (search == NULL)
        return HR_ERR_ARG;

    hr_pos next = search->root;
    hr_status status = hr_pos_apply(&search->board, &next, action);
    if (status != HR_OK)
        return status;
    if (hr_pos_is_over(&next))
        return HR_ERR_GAME_OVER;

    /*
     * Find the child that leads to the new position; its action may be another
     * of the blocked directions of a piece. The root has all of them.
     */
    const hr_mcts_node *root = &search->nodes[0];
    hr_mcts_node kept;
    init_node(&kept, 0); /* a node not yet visited */
    for (unsigned i = 0; i < children_of(root, false); i++) {
        const hr_mcts_node *child = &search->nodes[root->first_child + i];
        hr_pos reached = search->root;
        if (hr_pos_apply(&search->board, &reached, action_of(child, false)) ==
                HR_OK &&
            memcmp(&reached, &next, sizeof next) == 0) {
            kept = *child;
            break;
        }
    }
    if (children_of(&kept, false) == 0 &&
        !share(search, &kept, &next, false) &&
        hr_pos_actions(&search->board, &next, NULL, 0) >= search->capacity)
        return HR_ERR_ARG;

    search->root = next;
    search->nodes[0] = kept;
    clear_action(&search->nodes[0]);
    compact(search);

    if (search->table_size != 0) {
        memset(search->table, 0, search->table_size * sizeof *search->table);
        relearn(search, &search->nodes[0], &search->root, 0);
        for (uint32_t i = 0; i < search->used; i++)
            search->nodes[i].info &= ~HR_MCTS_INFO_MARKS;
    }
    /* Cannot fail: the room was checked above. */
    if (children_of(&search->nodes[0], false) == 0)
        expand(search, &search->nodes[0], &search->root, &search->rng, false);
    settle_root(search);
    return HR_OK;
}

uint32_t hr_mcts_run(hr_mcts *search, uint32_t iterations)
{
    const hr_mcts_node *root = &search->nodes[0];
    uint32_t done = 0;
    /*
     * The generator works on a copy, so that searches next to each other in
     * memory do not slow each other down by writing to a shared cache line.
     */
    hr_rng rng = search->rng;

    while (done < iterations && proof_in(root, false) == 0 &&
           root->visits < UINT32_MAX) {
        iterate(search, &rng, root->visits, false);
        done++;
    }
    search->rng = rng;
    return done;
}

bool hr_mcts_shared_supported(void)
{
    return SHARED_SEARCH;
}

uint32_t hr_mcts_run_shared(hr_mcts *search, hr_rng *rng, uint32_t iterations)
{
    uint32_t done = 0;
#if SHARED_SEARCH
    hr_mcts_node *root = &search->nodes[0];
    hr_rng own = *rng; /* generators of threads may be neighbors in memory */

    while (done < iterations && proof_in(root, true) == 0) {
        /* Count the iteration at the root, unless the count is full. */
        uint32_t before = load(&root->visits, true);
        while (before < UINT32_MAX &&
               !replace(&root->visits, &before, before + 1, true)) {
        }
        if (before == UINT32_MAX)
            break;
        iterate(search, &own, before, true);
        done++;
    }
    *rng = own;
#else
    (void)search;
    (void)rng;
    (void)iterations;
#endif
    return done;
}

/**
 * @brief Gets the statistics of a child of the root.
 *
 * @param node The child.
 * @return The statistics.
 */
static hr_mcts_move move_of(const hr_mcts_node *node)
{
    hr_mcts_move move;
    move.action = action_of(node, false);
    move.visits = node->visits;
    move.wins = node->wins;
    move.proven = proven_winner(proof_in(node, false));
    return move;
}

hr_mcts_move hr_mcts_best(const hr_mcts *search)
{
    const hr_mcts_node *root = &search->nodes[0];
    const hr_mcts_node *child = &search->nodes[root->first_child];
    const hr_mcts_node *best = child;
    int best_rank = -1;

    for (unsigned i = 0; i < children_of(root, false); i++) {
        /* 2: proven win, 1: open, 0: proven loss. */
        unsigned proof = proof_in(&child[i], false);
        int rank = proof == 0 ? 1
                   : proof == proof_of(search->root.turn) ? 2
                                                          : 0;
        if (rank > best_rank ||
            (rank == best_rank &&
             (child[i].visits > best->visits ||
              (child[i].visits == best->visits &&
               child[i].wins > best->wins)))) {
            best_rank = rank;
            best = &child[i];
        }
    }
    return move_of(best);
}

size_t hr_mcts_moves(const hr_mcts *search, hr_mcts_move *out, size_t cap)
{
    const hr_mcts_node *root = &search->nodes[0];

    unsigned children = children_of(root, false);

    for (unsigned i = 0; out != NULL && i < children && i < cap; i++)
        out[i] = move_of(&search->nodes[root->first_child + i]);
    return children;
}

hr_mcts_move hr_mcts_move_at(const hr_mcts *search, size_t index)
{
    return move_of(&search->nodes[search->nodes[0].first_child + index]);
}

uint32_t hr_mcts_iterations(const hr_mcts *search)
{
    return search->nodes[0].visits;
}

hr_player hr_mcts_proven(const hr_mcts *search)
{
    return proven_winner(proof_in(&search->nodes[0], false));
}
