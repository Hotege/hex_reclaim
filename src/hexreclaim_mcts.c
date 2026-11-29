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
 */
#include "hexreclaim_mcts.h"

#include <math.h>
#include <string.h>

/** @brief Number of table slots examined for one position. */
#define TABLE_PROBES 8

/**
 * @name Flags of hr_mcts_node::mark, used while the tree is compacted
 * @{
 */
#define MARK_LIVE 1u  /**< The node is kept. */
#define MARK_FIRST 2u /**< The node is the first of a block that is kept. */
#define MARK_CHAIN 4u /**< Its visit count starts a chain of referring nodes. */
#define MARK_LAST 8u  /**< Its child index ends a chain: it holds the visit
                           count that the chain displaced. */
/** @} */

/* Fails to compile if the bit fields of a node became too narrow. */
typedef char hr_mcts_fields_fit[(HR_ACTION_LIMIT <= 2048 &&
                                 HR_MAX_MOVES < 2048) ? 1 : -1];

/**
 * @brief Encodes a proven winner for hr_mcts_node::proven.
 *
 * @param winner ::HR_P0 or ::HR_P1.
 * @return The field value.
 */
static unsigned proof_of(int winner)
{
    return 1u + (unsigned)winner;
}

/**
 * @brief Decodes hr_mcts_node::proven.
 *
 * @param proven The field value.
 * @return The proven winner, or ::HR_NOBODY.
 */
static hr_player proven_winner(unsigned proven)
{
    return proven == 0 ? HR_NOBODY : (hr_player)(proven - 1);
}

/**
 * @brief Finds the table slot of a position.
 *
 * Examines a few slots, starting where the hash points. Entries are never
 * removed, so a free slot ends the search.
 *
 * @param search A search with a table.
 * @param key    Hash of the position.
 * @return The slot holding the key, else the free slot where it belongs, else
 *         NULL if all slots examined hold other positions.
 */
static hr_mcts_entry *find_slot(const hr_mcts *search, uint64_t key)
{
    uint32_t size = search->table_size;
    uint32_t i = (uint32_t)(((key >> 32) * size) >> 32);

    for (int probe = 0; probe < TABLE_PROBES; probe++) {
        hr_mcts_entry *entry = &search->table[i];
        if (entry->first_child == 0 || entry->key == key)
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
 * @return `true` if the table knew the position.
 */
static bool share(const hr_mcts *search, hr_mcts_node *node, const hr_pos *pos)
{
    if (search->table_size == 0)
        return false;

    const hr_mcts_entry *entry = find_slot(search, hr_pos_hash(pos));
    if (entry == NULL || entry->first_child == 0)
        return false;
    node->first_child = entry->first_child;
    node->children = entry->children;
    return true;
}

/**
 * @brief Enters the children of an expanded node into the table, if possible.
 *
 * @param search The search.
 * @param node   A node that has just been expanded.
 * @param pos    The position of the node.
 */
static void record(const hr_mcts *search, const hr_mcts_node *node,
                   const hr_pos *pos)
{
    if (search->table_size == 0)
        return;

    uint64_t key = hr_pos_hash(pos);
    hr_mcts_entry *entry = find_slot(search, key);
    if (entry != NULL) {
        entry->key = key;
        entry->first_child = node->first_child;
        entry->children = node->children;
    }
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
 * @return `true` if the node was expanded.
 */
static bool expand(hr_mcts *search, hr_mcts_node *node, const hr_pos *pos,
                   hr_rng *rng)
{
    hr_action actions[HR_MAX_MOVES];
    size_t count =
        hr_pos_actions(&search->board, pos, actions, HR_MAX_MOVES);

    if (count == 0 || count > search->capacity - search->used)
        return false;

    node->first_child = search->used;
    node->children = (unsigned)count;
    /* Take the actions in random order. */
    for (size_t left = count; left > 0; left--) {
        size_t i = hr_rng_below(rng, (uint32_t)left);
        hr_mcts_node *child = &search->nodes[search->used++];

        child->visits = 0;
        child->wins = 0;
        child->first_child = 0;
        child->action = actions[i];
        child->children = 0;
        child->proven = 0;
        child->mark = 0;
        actions[i] = actions[left - 1];
    }
    record(search, node, pos);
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
 * @return The chosen child.
 */
static hr_mcts_node *select_child(const hr_mcts *search,
                                  const hr_mcts_node *node, int mover)
{
    hr_mcts_node *child = &search->nodes[node->first_child];
    hr_mcts_node *best = child;
    unsigned loss = proof_of(mover ^ 1);
    uint32_t total = node->visits;
    double best_value = -1.0;

    if (search->table_size != 0) {
        /*
         * Other nodes may share the children: count the iterations that went
         * through them, and take a win that another path has proven.
         */
        total = 0;
        for (unsigned i = 0; i < node->children; i++) {
            if (child[i].proven == proof_of(mover))
                return &child[i];
            total += child[i].visits;
        }
    }
    double log_visits = total > 1 ? log((double)total) : 0.0;

    for (unsigned i = 0; i < node->children; i++) {
        if (child[i].visits == 0)
            return &child[i];
        if (child[i].proven == loss)
            continue;

        double inverse = 1.0 / (double)child[i].visits;
        double value = (double)child[i].wins * inverse +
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
 */
static void prove_from_child(const hr_mcts *search, hr_mcts_node *node,
                             int mover, unsigned proof)
{
    if (proof == proof_of(mover)) { /* one winning move is enough */
        node->proven = proof;
        return;
    }

    const hr_mcts_node *child = &search->nodes[node->first_child];
    for (unsigned i = 0; i < node->children; i++) {
        if (child[i].proven != proof)
            return; /* some move is not yet known to lose */
    }
    node->proven = proof;
}

/**
 * @brief Runs one iteration: selection, expansion, playout, backpropagation.
 *
 * @param search A search whose root is not proven.
 * @param rng    Generator for expansion and playout.
 */
static void iterate(hr_mcts *search, hr_rng *rng)
{
    uint32_t path[HR_MAX_PLIES + 1];
    int depth = 0;
    hr_pos pos = search->root;
    hr_mcts_node *node = &search->nodes[0];
    path[0] = 0;

    /* Descend while the node has children or can share those of another. */
    while (node->proven == 0 &&
           (node->children != 0 || share(search, node, &pos))) {
        hr_mcts_node *next = select_child(search, node, pos.turn);
        /* Fails only if two positions have the same hash. */
        if (hr_pos_apply(&search->board, &pos, (hr_action)next->action) !=
            HR_OK)
            break;
        node = next;
        path[++depth] = (uint32_t)(node - search->nodes);
    }

    /* A leaf is expanded when it is reached for the second time. */
    if (node->proven == 0 && node->children == 0 && node->visits > 0 &&
        expand(search, node, &pos, rng)) {
        node = select_child(search, node, pos.turn);
        hr_pos_apply(&search->board, &pos, (hr_action)node->action);
        path[++depth] = (uint32_t)(node - search->nodes);
    }

    if (node->proven == 0) {
        hr_player decided = hr_pos_decided(&pos);
        if (decided != HR_NOBODY)
            node->proven = proof_of(decided);
    }
    int winner = node->proven != 0
                     ? (int)proven_winner(node->proven)
                     : (int)search->playout(&search->board, &pos, rng,
                                            HR_PLAY_TO_DECIDED);

    for (int d = depth; d >= 0; d--) {
        hr_mcts_node *n = &search->nodes[path[d]];
        /* Turns alternate, so the depth tells who moves at the node. */
        int mover = search->root.turn ^ (d & 1);

        n->visits++;
        n->wins += winner != mover; /* won by who moved into the node */
        if (d < depth && n->proven == 0) {
            unsigned proof = search->nodes[path[d + 1]].proven;
            if (proof != 0)
                prove_from_child(search, n, mover, proof);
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

    nodes[0].visits = 0;
    nodes[0].wins = 0;
    nodes[0].first_child = 0;
    nodes[0].action = 0;
    nodes[0].children = 0;
    nodes[0].proven = 0;
    nodes[0].mark = 0;
    /* Cannot fail: the capacity was checked above. */
    expand(search, &nodes[0], &search->root, &search->rng);

    hr_player decided = hr_pos_decided(&search->root);
    if (decided != HR_NOBODY)
        nodes[0].proven = proof_of(decided);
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

    nodes[0].mark = MARK_LIVE | MARK_FIRST;
    stack[0].next = 0;
    stack[0].end = 1;
    while (depth > 0) {
        block_cursor *top = &stack[depth - 1];
        if (top->next == top->end) {
            depth--;
            continue;
        }
        hr_mcts_node *node = &nodes[top->next++];
        if (node->children == 0 ||
            (nodes[node->first_child].mark & MARK_FIRST) != 0)
            continue;
        /*
         * A path cannot be longer than a game, unless two positions have the
         * same hash. Then the tree is cut here.
         */
        if (depth > HR_MAX_PLIES) {
            node->children = 0;
            continue;
        }
        uint32_t first = node->first_child, end = first + node->children;
        for (uint32_t i = first; i < end; i++)
            nodes[i].mark |= MARK_LIVE;
        nodes[first].mark |= MARK_FIRST;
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

    if ((head->mark & MARK_CHAIN) == 0) {
        head->mark |= MARK_CHAIN;
        node->mark |= MARK_LAST;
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

    if ((head->mark & MARK_CHAIN) == 0)
        return;
    head->mark &= ~MARK_CHAIN;
    for (uint32_t i = head->visits;;) {
        hr_mcts_node *node = &nodes[i];
        uint32_t link = node->first_child;
        node->first_child = place;
        if ((node->mark & MARK_LAST) != 0) {
            node->mark &= ~MARK_LAST;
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
        if ((nodes[i].mark & MARK_LIVE) == 0)
            continue;
        if ((nodes[i].mark & MARK_FIRST) != 0)
            unthread_block(nodes, i, place);
        if (nodes[i].children != 0)
            thread_reference(nodes, i);
        place++;
    }

    /* Updates the pointers to earlier blocks and moves the nodes. */
    place = 0;
    for (uint32_t i = 0; i < search->used; i++) {
        if ((nodes[i].mark & MARK_LIVE) == 0)
            continue;
        if ((nodes[i].mark & MARK_FIRST) != 0)
            unthread_block(nodes, i, place);
        nodes[place] = nodes[i];
        nodes[place].mark = 0;
        place++;
    }
    search->used = place;
}

/**
 * @brief Enters the expanded positions below a node into the table again.
 *
 * Marks the blocks it has seen. Every step down is a move of the game, which
 * bounds the depth.
 *
 * @param search The search, with a table.
 * @param node   A node.
 * @param pos    The position of the node.
 */
static void relearn(hr_mcts *search, const hr_mcts_node *node,
                    const hr_pos *pos)
{
    if (node->children == 0)
        return;

    hr_mcts_node *child = &search->nodes[node->first_child];
    if ((child->mark & MARK_FIRST) != 0)
        return;
    child->mark |= MARK_FIRST;
    record(search, node, pos);

    for (unsigned i = 0; i < node->children; i++) {
        if (child[i].children == 0)
            continue;
        hr_pos next = *pos;
        if (hr_pos_apply(&search->board, &next, (hr_action)child[i].action) ==
            HR_OK)
            relearn(search, &child[i], &next);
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
        root->proven = proof_of(decided);
        return;
    }
    for (unsigned i = 0; i < root->children && root->proven == 0; i++) {
        unsigned proof = search->nodes[root->first_child + i].proven;
        if (proof != 0)
            prove_from_child(search, root, search->root.turn, proof);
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
    hr_mcts_node kept = {0, 0, 0, 0, 0, 0, 0}; /* a node not yet visited */
    for (unsigned i = 0; i < root->children; i++) {
        const hr_mcts_node *child = &search->nodes[root->first_child + i];
        hr_pos reached = search->root;
        if (hr_pos_apply(&search->board, &reached, (hr_action)child->action) ==
                HR_OK &&
            memcmp(&reached, &next, sizeof next) == 0) {
            kept = *child;
            break;
        }
    }
    if (kept.children == 0 && !share(search, &kept, &next) &&
        hr_pos_actions(&search->board, &next, NULL, 0) >= search->capacity)
        return HR_ERR_ARG;

    search->root = next;
    search->nodes[0] = kept;
    search->nodes[0].action = 0;
    compact(search);

    if (search->table_size != 0) {
        memset(search->table, 0, search->table_size * sizeof *search->table);
        relearn(search, &search->nodes[0], &search->root);
        for (uint32_t i = 0; i < search->used; i++)
            search->nodes[i].mark = 0;
    }
    /* Cannot fail: the room was checked above. */
    if (search->nodes[0].children == 0)
        expand(search, &search->nodes[0], &search->root, &search->rng);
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

    while (done < iterations && root->proven == 0 &&
           root->visits < UINT32_MAX) {
        iterate(search, &rng);
        done++;
    }
    search->rng = rng;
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
    move.action = (hr_action)node->action;
    move.visits = node->visits;
    move.wins = node->wins;
    move.proven = proven_winner(node->proven);
    return move;
}

hr_mcts_move hr_mcts_best(const hr_mcts *search)
{
    const hr_mcts_node *root = &search->nodes[0];
    const hr_mcts_node *child = &search->nodes[root->first_child];
    const hr_mcts_node *best = child;
    int best_rank = -1;

    for (unsigned i = 0; i < root->children; i++) {
        /* 2: proven win, 1: open, 0: proven loss. */
        int rank = child[i].proven == 0 ? 1
                   : child[i].proven == proof_of(search->root.turn) ? 2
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

    for (unsigned i = 0; out != NULL && i < root->children && i < cap; i++)
        out[i] = move_of(&search->nodes[root->first_child + i]);
    return root->children;
}

uint32_t hr_mcts_iterations(const hr_mcts *search)
{
    return search->nodes[0].visits;
}

hr_player hr_mcts_proven(const hr_mcts *search)
{
    return proven_winner(search->nodes[0].proven);
}
