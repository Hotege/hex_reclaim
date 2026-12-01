/**
 * @file tree_check.h
 * @brief Consistency checks of search trees, shared by the tests.
 *
 * The test that includes this file must define the macro CHECK(cond) and a
 * function `int solve(const hr_board *b, const hr_pos *p)` that returns the
 * winner with best play, 0 or 1.
 */
#ifndef HEXRECLAIM_TREE_CHECK_H
#define HEXRECLAIM_TREE_CHECK_H

/* ============================================================ Tree checks */

/**
 * @brief Non-zero while checking a search that has been advanced.
 *
 * Its root may have been visited before it was expanded. With a table, the
 * statistics of shared moves may stem from nodes that have been discarded, so
 * they no longer add up to the visits of the nodes that are left.
 */
static int advanced = 0;

/**
 * @brief Non-zero while checking a search that several threads have shared.
 *
 * More than one iteration may then end at a node, namely while another thread
 * expands it, or none, if one thread expanded it before the first one to reach
 * it went on. A leaf may have been visited twice: the thread that expanded its
 * parent goes on to it without expanding it, even if another thread was there
 * first. Equal positions may have been expanded twice.
 */
static int threaded = 0;

/** @brief Nodes that check_node() has visited. */
static long tree_nodes;

/** @brief Gets the number of children of a node. */
static unsigned children_of(const hr_mcts_node *node)
{
    return hr_mcts_info_children(node->info);
}

/** @brief Gets 0, or 1 + the proven winner, of a node. */
static unsigned proof_in(const hr_mcts_node *node)
{
    return hr_mcts_info_proven(node->info);
}

/** @brief Gets the action that leads to a node. */
static hr_action action_of(const hr_mcts_node *node)
{
    return hr_mcts_node_action(node);
}

/**
 * @brief Checks that no thread and no compaction has left anything in a node.
 *
 * @param node The node.
 */
static void check_clean(const hr_mcts_node *node)
{
    uint32_t used = HR_MCTS_INFO_CHILDREN |
                    (3u << HR_MCTS_INFO_PROVEN_SHIFT) | HR_MCTS_INFO_ACTION;
    CHECK((node->info & ~used) == 0);
}

/**
 * @brief Marks the actions of a position.
 *
 * Allocated, as arrays for all actions of the largest board would take a lot of
 * stack in the recursions below with a large ::HR_MAX_RADIUS.
 *
 * @param b The board.
 * @param p The position.
 * @param[out] count Receives the number of actions.
 * @return A byte per action code of the board, 1 for the actions of the
 *         position and 0 for others; release it with free().
 */
static char *mark_actions(const hr_board *b, const hr_pos *p, size_t *count)
{
    size_t codes = (size_t)b->cells * HR_ACTIONS_PER_CELL;
    hr_action *listed = malloc(codes * sizeof *listed);
    char *seen = calloc(codes, 1);
    if (listed == NULL || seen == NULL) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    *count = hr_pos_actions(b, p, listed, codes);
    for (size_t i = 0; i < *count; i++)
        seen[listed[i]] = 1;
    free(listed);
    return seen;
}

/**
 * @brief Checks a subtree for consistency.
 *
 * Verifies the children, the visit and win counts, which both must add up from
 * the children, and the proofs.
 *
 * @param s The search.
 * @param index Index of the subtree's root node.
 * @param p Position of that node.
 * @param full Non-zero if the node array may have run out.
 * @param exact Non-zero to compare every proof with the solver.
 */
static void check_node(const hr_mcts *s, uint32_t index, const hr_pos *p,
                       int full, int exact)
{
    CHECK(index < s->used);
    const hr_mcts_node *node = &s->nodes[index];
    int mover = p->turn;
    hr_player decided = hr_pos_decided(p);

    check_clean(node);
    tree_nodes++;
    CHECK(node->wins <= node->visits);
    CHECK(proof_in(node) <= 2);
    if (exact && proof_in(node) != 0)
        CHECK(solve(&s->board, p) == (int)proof_in(node) - 1);

    if (children_of(node) == 0) {
        if (proof_in(node) != 0)
            CHECK(decided == (hr_player)(proof_in(node) - 1));
        else if (node->visits > 0)
            CHECK(decided == HR_NOBODY);
        if (proof_in(node) == 0 && !full)
            /* The second visit expands, but see the note on `threaded`. */
            CHECK(node->visits <= 1u + (unsigned)threaded);
        return;
    }

    size_t count;
    char *seen = mark_actions(&s->board, p, &count);
    CHECK(children_of(node) == count);

    long visits = 0, wins = 0;
    int any_win = 0, all_lost = 1;
    for (size_t i = 0; i < count; i++) {
        uint32_t c = node->first_child + (uint32_t)i;
        const hr_mcts_node *child = &s->nodes[c];
        hr_pos next = *p;

        /* Each action exactly once. */
        CHECK(hr_action_cell(action_of(child)) < s->board.cells &&
              seen[action_of(child)] == 1);
        seen[action_of(child)] = 2;
        CHECK(hr_pos_apply(&s->board, &next, action_of(child)) == HR_OK);
        visits += child->visits;
        wins += (long)child->visits - (long)child->wins;
        any_win |= proof_in(child) == 1u + (unsigned)mover;
        all_lost &= proof_in(child) == 2u - (unsigned)mover;
        check_node(s, c, &next, full, exact);
    }
    free(seen);

    /* Iterations that ended at this node, before it was expanded. */
    long own = (long)node->visits - visits;
    if (threaded)
        /* At the root, only what comes after the proof can end. */
        CHECK(own == 0 || (own > 0 && (index != 0 || advanced ||
                                       proof_in(node) != 0)));
    else if (index == 0)
        CHECK(own == 0 || (advanced && (own == 1 || (full && own > 0))));
    else if (full)
        CHECK(own >= 1);
    else
        CHECK(own == 1);
    CHECK((long)node->wins - wins >= 0 && (long)node->wins - wins <= own);

    if (decided != HR_NOBODY) {
        /* Only the root is expanded although its winner is certain. */
        CHECK(index == 0 && proof_in(node) == 1u + (unsigned)decided);
    } else if (proof_in(node) == 1u + (unsigned)mover) {
        CHECK(any_win);
    } else if (proof_in(node) != 0) {
        CHECK(all_lost);
    } else {
        CHECK(!any_win && !all_lost);
    }
}

/**
 * @brief Checks the whole tree of a search without a table, and that every
 *        node in use belongs to it.
 *
 * @param s The search.
 * @param p Position searched.
 * @param full As for check_node().
 * @param exact As for check_node().
 */
static void check_tree(const hr_mcts *s, const hr_pos *p, int full, int exact)
{
    tree_nodes = 0;
    check_node(s, 0, p, full, exact);
    CHECK(tree_nodes == (long)s->used);
}

/** @brief What check_graph() collects about one block of children. */
typedef struct {
    hr_pos pos;      /**< Position whose moves the block holds. */
    uint32_t first;  /**< Index of the first node of the block. */
    uint32_t count;  /**< Number of nodes in the block. */
    long in_visits;  /**< Visits of the nodes that point to the block. */
    long in_wins;    /**< Wins of these nodes. */
    long at_least;   /**< Iterations that must have gone on into the block. */
} block_info;

/** @brief State of one check_graph(). */
typedef struct {
    const hr_mcts *s;   /**< The search. */
    uint32_t *block_of; /**< Per node index: 1 + number of the block there. */
    block_info *blocks; /**< Blocks found. */
    size_t used;        /**< Number of blocks found. */
    long shared;        /**< Nodes found pointing to an already known block. */
    int full;           /**< As for check_node(). */
    int exact;          /**< As for check_node(). */
    size_t room;        /**< Number of blocks that fit in @ref blocks. */
} graph;

/**
 * @brief Checks one node of a search with a table, and what lies below it.
 *
 * Blocks of children reached before are not walked again.
 *
 * @param g Collected state.
 * @param index Index of the node.
 * @param p Position of the node.
 */
static void walk(graph *g, uint32_t index, const hr_pos *p)
{
    const hr_mcts *s = g->s;
    CHECK(index < s->used);
    const hr_mcts_node *node = &s->nodes[index];
    int mover = p->turn;
    hr_player decided = hr_pos_decided(p);

    check_clean(node);
    CHECK(node->wins <= node->visits);
    CHECK(proof_in(node) <= 2);
    if (g->exact && proof_in(node) != 0)
        CHECK(solve(&s->board, p) == (int)proof_in(node) - 1);

    if (children_of(node) == 0) {
        if (proof_in(node) != 0)
            CHECK(decided == (hr_player)(proof_in(node) - 1));
        else if (node->visits > 0)
            CHECK(decided == HR_NOBODY);
        if (proof_in(node) == 0 && !g->full)
            CHECK(node->visits <= 1u + (unsigned)threaded);
        return;
    }
    CHECK(index == 0 || decided == HR_NOBODY);

    size_t count;
    char *seen = mark_actions(&s->board, p, &count);
    CHECK(children_of(node) == count);

    int any_win = 0, all_lost = 1;
    for (size_t i = 0; i < count; i++) {
        const hr_mcts_node *child = &s->nodes[node->first_child + i];
        /* Each action exactly once. */
        CHECK(hr_action_cell(action_of(child)) < s->board.cells &&
              seen[action_of(child)] == 1);
        seen[action_of(child)] = 2;
        any_win |= proof_in(child) == 1u + (unsigned)mover;
        all_lost &= proof_in(child) == 2u - (unsigned)mover;
    }
    free(seen);
    /* An unproven node may not yet know what others proved about the block. */
    if (decided != HR_NOBODY)
        CHECK(proof_in(node) == 1u + (unsigned)decided);
    else if (proof_in(node) == 1u + (unsigned)mover)
        CHECK(any_win);
    else if (proof_in(node) != 0)
        CHECK(all_lost);

    if (g->block_of[node->first_child] == 0) {
        if (g->used == g->room) {
            g->room *= 2;
            g->blocks = realloc(g->blocks, g->room * sizeof *g->blocks);
            if (g->blocks == NULL) {
                fprintf(stderr, "Out of memory\n");
                exit(1);
            }
        }
        block_info *k = &g->blocks[g->used];
        memset(k, 0, sizeof *k);
        k->pos = *p;
        k->first = node->first_child;
        k->count = children_of(node);
        g->block_of[node->first_child] = (uint32_t)++g->used;
        for (size_t i = 0; i < count; i++) {
            uint32_t c = node->first_child + (uint32_t)i;
            hr_pos next = *p;
            CHECK(hr_pos_apply(&s->board, &next, action_of(&s->nodes[c])) ==
                  HR_OK);
            walk(g, c, &next);
        }
    } else {
        g->shared++;
    }

    block_info *k = &g->blocks[g->block_of[node->first_child] - 1];
    /* Only equal positions share children. */
    CHECK(memcmp(&k->pos, p, sizeof *p) == 0);
    CHECK(k->count == children_of(node));
    k->in_visits += node->visits;
    k->in_wins += node->wins;
    /* At most one visit of an unproven node ends there. */
    if (!threaded && proof_in(node) == 0 && node->visits > 0)
        k->at_least += (long)node->visits - 1;
}

/**
 * @brief Orders blocks by position.
 *
 * @param a One ::block_info.
 * @param b The other.
 * @return Negative, zero or positive, as qsort() expects.
 */
static int by_position(const void *a, const void *b)
{
    return memcmp(&((const block_info *)a)->pos,
                  &((const block_info *)b)->pos, sizeof(hr_pos));
}

/** @brief Blocks that check_graph() found in the table. */
static long known;

/** @brief Compares two hashes for qsort() and bsearch(). */
static int by_key(const void *a, const void *b)
{
    uint64_t x = *(const uint64_t *)a, y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

/**
 * @brief Checks the graph of a search with a transposition table.
 *
 * Verifies what check_node() verifies, as far as it holds when positions are
 * shared, and that only equal positions share children.
 *
 * @param s The search.
 * @param p Position searched.
 * @param full Non-zero if the node array may have run out.
 * @param exact Non-zero to compare every proof with the solver.
 * @param unique Non-zero if the table cannot have run out of slots, so that no
 *               position may have two blocks of children.
 * @return Number of nodes that share the children of another node.
 */
static long check_graph(const hr_mcts *s, const hr_pos *p, int full,
                        int exact, int unique)
{
    graph g = {s, NULL, NULL, 0, 0, full, exact, 64};
    g.block_of = calloc(s->used, sizeof *g.block_of);
    g.blocks = malloc(g.room * sizeof *g.blocks);
    CHECK(g.block_of != NULL && g.blocks != NULL);
    walk(&g, 0, p);

    for (size_t i = 0; i < g.used; i++) {
        const block_info *k = &g.blocks[i];
        long visits = 0, wins = 0; /* wins of who moved into the position */
        for (uint32_t c = k->first; c < k->first + k->count; c++) {
            visits += s->nodes[c].visits;
            wins += (long)s->nodes[c].visits - (long)s->nodes[c].wins;
        }
        if (!full)
            CHECK(visits >= k->at_least);
        if (advanced)
            continue;
        CHECK(visits <= k->in_visits);
        CHECK(wins <= k->in_wins && k->in_wins - wins <= k->in_visits - visits);
        if (!threaded && k->first == s->nodes[0].first_child)
            CHECK(visits == (long)s->nodes[0].visits);
    }

    /* The table leads only to the block of the position it names. */
    for (uint32_t i = 0; i < s->table_size; i++) {
        const hr_mcts_entry *e = &s->table[i];
        if (e->first_child == 0)
            continue;
        CHECK(e->first_child < s->used && g.block_of[e->first_child] != 0);
        const block_info *k = &g.blocks[g.block_of[e->first_child] - 1];
        CHECK(e->key == hr_pos_hash(&k->pos) && e->children == k->count);
    }

    /*
     * With room to spare, the table knows every expanded position. The root's
     * may be missing, as no line of play leads back to it.
     */
    if (s->table_size / 16 >= g.used && g.used > 0) {
        uint64_t *keys = malloc(s->table_size * sizeof *keys);
        CHECK(keys != NULL);
        size_t stored = 0;
        for (uint32_t i = 0; i < s->table_size; i++)
            if (s->table[i].first_child != 0)
                keys[stored++] = s->table[i].key;
        qsort(keys, stored, sizeof *keys, by_key);
        for (size_t i = 0; i < g.used; i++) {
            if (g.blocks[i].first == s->nodes[0].first_child && advanced != 1)
                continue;
            uint64_t key = hr_pos_hash(&g.blocks[i].pos);
            CHECK(bsearch(&key, keys, stored, sizeof *keys, by_key) != NULL);
            known++;
        }
        free(keys);
    }

    if (unique && !full && !threaded) {
        qsort(g.blocks, g.used, sizeof *g.blocks, by_position);
        for (size_t i = 1; i < g.used; i++)
            CHECK(by_position(&g.blocks[i - 1], &g.blocks[i]) != 0);
    }

    /* Every node is in use, and none is left marked. */
    size_t reached = 1;
    for (size_t i = 0; i < g.used; i++)
        reached += g.blocks[i].count;
    if (advanced == 1 || threaded)
        CHECK(reached == s->used);
    for (uint32_t i = 0; i < s->used; i++)
        check_clean(&s->nodes[i]);

    free(g.block_of);
    free(g.blocks);
    return g.shared;
}

#endif /* HEXRECLAIM_TREE_CHECK_H */
