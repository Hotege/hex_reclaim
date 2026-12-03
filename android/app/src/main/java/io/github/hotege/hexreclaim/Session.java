package io.github.hotege.hexreclaim;

import java.util.Arrays;

/**
 * A game as played on the screen: who is who, which piece is selected, what a
 * tap does and what undo takes back. It knows nothing of Android.
 */
final class Session implements AutoCloseable {
    enum Mode {
        VERSUS_COMPUTER, TWO_PLAYERS
    }

    enum Tap {
        IGNORED, SELECTED, DESELECTED, MOVED, NO_PIECE_IN_HAND
    }

    static final int NONE = -1;

    private final Game game;
    private final Mode mode;
    /** The player of the person; meaningful against the computer only. */
    private final int human;
    private int selected = NONE;
    private boolean[] changed;

    Session(int radius, int pieces, Mode mode, int human) {
        this.game = new Game(radius, pieces);
        this.mode = mode;
        this.human = human;
        this.changed = new boolean[game.cellCount()];
    }

    /**
     * Rebuilds a saved game. Returns null if the saved values do not make a
     * legal game.
     */
    static Session restore(int radius, int pieces, Mode mode, int human,
            String history) {
        if (radius < 1 || radius > Game.maxRadius() || pieces < 1
                || pieces > Game.maxPieces() || human < 0 || human > 1) {
            return null;
        }
        Session session = new Session(radius, pieces, mode, human);
        if (!history.isEmpty()) {
            for (String item : history.split(",")) {
                int action;
                try {
                    action = Integer.parseInt(item);
                } catch (NumberFormatException e) {
                    action = NONE;
                }
                if (!session.move(action)) {
                    session.close();
                    return null;
                }
            }
        }
        return session;
    }

    /** The moves made, in the form that restore() reads. */
    String saveHistory() {
        StringBuilder out = new StringBuilder();
        for (int action : game.history()) {
            if (out.length() > 0) {
                out.append(',');
            }
            out.append(action);
        }
        return out.toString();
    }

    @Override
    public void close() {
        game.close();
    }

    Game game() {
        return game;
    }

    Mode mode() {
        return mode;
    }

    int human() {
        return human;
    }

    int selected() {
        return selected;
    }

    /** Whether the last move changed a cell. */
    boolean changed(int cell) {
        return changed[cell];
    }

    boolean isComputerTurn() {
        return mode == Mode.VERSUS_COMPUTER && !game.isOver()
                && game.toMove() != human;
    }

    /**
     * The direction in which the selected piece must sweep to reach a cell, or
     * NONE if the cell is on none of its open rays.
     */
    int directionTo(int cell) {
        if (selected == NONE) {
            return NONE;
        }
        for (int dir = 0; dir < Game.DIRECTIONS; dir++) {
            int length = game.rayLength(selected, dir);
            for (int k = 1; k <= length; k++) {
                if (game.step(selected, dir, k) == cell) {
                    return dir;
                }
            }
        }
        return NONE;
    }

    /**
     * A direction in which the selected piece is blocked at once, or NONE.
     * Sweeping that way claims the cell of the piece only; all such directions
     * have the same result.
     */
    int blockedDirection() {
        if (selected == NONE) {
            return NONE;
        }
        for (int dir = 0; dir < Game.DIRECTIONS; dir++) {
            if (game.rayLength(selected, dir) == 0) {
                return dir;
            }
        }
        return NONE;
    }

    /** Handles a tap of a person on a cell, or beside the board (NONE). */
    Tap tap(int cell) {
        if (game.isOver() || isComputerTurn()) {
            return Tap.IGNORED;
        }
        if (selected != NONE) {
            int dir = directionTo(cell);
            if (dir != NONE) {
                move(Game.sweep(selected, dir));
                return Tap.MOVED;
            }
        }
        if (cell != NONE && game.hasPiece(cell, game.toMove())
                && cell != selected) {
            selected = cell;
            return Tap.SELECTED;
        }
        if (selected != NONE) {
            /* A tap elsewhere only drops the selection: no accidental moves. */
            selected = NONE;
            return Tap.DESELECTED;
        }
        if (cell != NONE && game.contents(cell) == Game.EMPTY) {
            if (game.inHand(game.toMove()) == 0) {
                return Tap.NO_PIECE_IN_HAND;
            }
            move(Game.placement(cell));
            return Tap.MOVED;
        }
        return Tap.IGNORED;
    }

    /** Claims only the cell of the selected piece, if a direction is blocked. */
    boolean claimOwnCell() {
        int dir = blockedDirection();
        if (dir == NONE || game.isOver() || isComputerTurn()) {
            return false;
        }
        return move(Game.sweep(selected, dir));
    }

    /** Makes a move of either side. */
    boolean move(int action) {
        if (action < 0) {
            return false;
        }
        int[] before = contents();
        if (!game.apply(action)) {
            return false;
        }
        selected = NONE;
        int[] after = contents();
        for (int c = 0; c < after.length; c++) {
            changed[c] = before[c] != after[c];
        }
        return true;
    }

    /**
     * The number of moves undo goes back to, or NONE if there is nothing to
     * undo. Against the computer that is the last earlier moment at which it
     * was the person's turn, so its reply is taken back too.
     */
    int undoTarget() {
        int ply = game.ply();
        if (mode == Mode.TWO_PLAYERS) {
            return ply > 0 ? ply - 1 : NONE;
        }
        /* P0 moves at even plies, P1 at odd ones. */
        for (int target = ply - 1; target >= 0; target--) {
            if (target % 2 == human) {
                return target;
            }
        }
        return NONE;
    }

    boolean undo() {
        int target = undoTarget();
        if (target == NONE) {
            return false;
        }
        while (game.ply() > target) {
            game.undo();
        }
        selected = NONE;
        Arrays.fill(changed, false);
        if (target > 0) {
            /* Mark the move that is now the last one. */
            int[] after = contents();
            int last = game.history()[target - 1];
            game.undo();
            int[] before = contents();
            game.apply(last);
            for (int c = 0; c < after.length; c++) {
                changed[c] = before[c] != after[c];
            }
        }
        return true;
    }

    private int[] contents() {
        int[] out = new int[game.cellCount()];
        for (int c = 0; c < out.length; c++) {
            out[c] = game.contents(c);
        }
        return out;
    }
}
