package io.github.hotege.hexreclaim;

/**
 * A game kept by the native library. Cells and actions are numbered as in
 * hexreclaim.h. Use one thread at a time, and {@link #close()} when done.
 */
final class Game implements AutoCloseable {
    static final int NOBODY = -1;

    /* hr_cell */
    static final int EMPTY = 1;
    static final int PIECE_P0 = 2;
    static final int CLAIMED_P0 = 4;

    static final int DIRECTIONS = 6;
    private static final int ACTIONS_PER_CELL = 7;
    /** Change of q and r for one step, per direction. */
    private static final int[] DQ = {1, 1, 0, -1, -1, 0};
    private static final int[] DR = {0, -1, -1, 0, 1, 1};

    private long handle;
    private final int radius;
    private final int pieces;
    private final int[] q;
    private final int[] r;
    private final int[] indexByCoords;
    private final int[] cells;
    private final int[] state = new int[8];

    Game(int radius, int pieces) {
        handle = NativeLib.gameNew(radius, pieces);
        if (handle == 0) {
            throw new IllegalArgumentException("cannot start a game with radius "
                    + radius + " and " + pieces + " pieces");
        }
        this.radius = radius;
        this.pieces = pieces;
        int count = 3 * radius * (radius + 1) + 1;
        q = new int[count];
        r = new int[count];
        cells = new int[count];
        NativeLib.gameCoords(handle, q, r);
        int width = 2 * radius + 1;
        indexByCoords = new int[width * width];
        java.util.Arrays.fill(indexByCoords, -1);
        for (int c = 0; c < count; c++) {
            indexByCoords[(r[c] + radius) * width + q[c] + radius] = c;
        }
        refresh();
    }

    static int maxRadius() {
        return NativeLib.maxRadius();
    }

    static int maxPieces() {
        return NativeLib.maxPieces();
    }

    static int placement(int cell) {
        return cell * ACTIONS_PER_CELL;
    }

    static int sweep(int cell, int dir) {
        return cell * ACTIONS_PER_CELL + 1 + dir;
    }

    static int actionCell(int action) {
        return action / ACTIONS_PER_CELL;
    }

    static boolean isPlacement(int action) {
        return action % ACTIONS_PER_CELL == 0;
    }

    @Override
    public void close() {
        if (handle != 0) {
            NativeLib.gameFree(handle);
            handle = 0;
        }
    }

    long handle() {
        if (handle == 0) {
            throw new IllegalStateException("the game has been closed");
        }
        return handle;
    }

    int radius() {
        return radius;
    }

    int pieces() {
        return pieces;
    }

    int cellCount() {
        return cells.length;
    }

    int q(int cell) {
        return q[cell];
    }

    int r(int cell) {
        return r[cell];
    }

    /** The cell at the coordinates, or -1 outside the board. */
    int cellAt(int atQ, int atR) {
        if (Math.abs(atQ) > radius || Math.abs(atR) > radius) {
            return -1;
        }
        return indexByCoords[(atR + radius) * (2 * radius + 1) + atQ + radius];
    }

    /** The cell reached by some steps in a direction, or -1 off the board. */
    int step(int cell, int dir, int steps) {
        return cellAt(q[cell] + steps * DQ[dir], r[cell] + steps * DR[dir]);
    }

    int contents(int cell) {
        return cells[cell];
    }

    /** The owner of the piece or claim in a cell, or {@link #NOBODY}. */
    int owner(int cell) {
        int c = cells[cell];
        return c < PIECE_P0 ? NOBODY : (c - PIECE_P0) % 2;
    }

    boolean hasPiece(int cell, int player) {
        return cells[cell] == PIECE_P0 + player;
    }

    int toMove() {
        return state[0];
    }

    int winner() {
        return state[1];
    }

    boolean isOver() {
        return state[0] == NOBODY;
    }

    int emptyCount() {
        return state[2];
    }

    int inHand(int player) {
        return state[3 + player];
    }

    int score(int player) {
        return state[5 + player];
    }

    int ply() {
        return state[7];
    }

    int rayLength(int cell, int dir) {
        return NativeLib.gameRayLength(handle(), cell, dir);
    }

    /** Makes a move. Returns false, changing nothing, if it is illegal. */
    boolean apply(int action) {
        boolean ok = NativeLib.gameApply(handle(), action) == 0;
        if (ok) {
            refresh();
        }
        return ok;
    }

    boolean undo() {
        boolean ok = NativeLib.gameUndo(handle()) == 0;
        if (ok) {
            refresh();
        }
        return ok;
    }

    int[] history() {
        int[] actions = new int[ply()];
        for (int i = 0; i < actions.length; i++) {
            actions[i] = NativeLib.gameHistory(handle(), i);
        }
        return actions;
    }

    private void refresh() {
        NativeLib.gameState(handle(), state);
        NativeLib.gameCells(handle(), cells);
    }
}
