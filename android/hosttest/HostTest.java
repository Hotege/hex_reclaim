package io.github.hotege.hexreclaim;

import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

/**
 * Tests, on a desktop Java machine, the parts of the app that need no Android:
 * the native functions, the handling of taps and undo, the geometry of the
 * board and the computer player. Run it with run.sh.
 */
public final class HostTest {
    private static long checks;

    private static void check(boolean condition, String what) {
        checks++;
        if (!condition) {
            throw new AssertionError(what);
        }
    }

    public static void main(String[] args) throws Exception {
        testBasics();
        testRandomGames();
        testTapsAndUndo();
        testSaving();
        testLayout();
        testComputer();
        System.out.println("HostTest: " + checks + " checks passed");
    }

    /* ------------------------------------------- A model of the rules */

    /** The rules once more, written apart from the library. */
    private static final class Model {
        final Game shape;
        final int[] cells;
        final int[] hand;
        int turn;

        Model(Game shape) {
            this.shape = shape;
            cells = new int[shape.cellCount()];
            Arrays.fill(cells, Game.EMPTY);
            hand = new int[] {shape.pieces(), shape.pieces()};
        }

        int empty() {
            int n = 0;
            for (int c : cells) {
                n += c == Game.EMPTY ? 1 : 0;
            }
            return n;
        }

        int score(int player) {
            int n = 0;
            for (int c : cells) {
                n += c == Game.PIECE_P0 + player
                        || c == Game.CLAIMED_P0 + player ? 1 : 0;
            }
            return n;
        }

        int ray(int cell, int dir) {
            int n = 0;
            for (int k = 1; ; k++) {
                int c = shape.step(cell, dir, k);
                if (c < 0 || cells[c] != Game.EMPTY) {
                    return n;
                }
                n++;
            }
        }

        List<Integer> moves() {
            List<Integer> out = new ArrayList<>();
            if (empty() == 0) {
                return out;
            }
            for (int c = 0; c < cells.length; c++) {
                if (cells[c] == Game.EMPTY && hand[turn] > 0) {
                    out.add(Game.placement(c));
                }
                if (cells[c] == Game.PIECE_P0 + turn) {
                    for (int d = 0; d < Game.DIRECTIONS; d++) {
                        out.add(Game.sweep(c, d));
                    }
                }
            }
            return out;
        }

        void apply(int action) {
            int cell = Game.actionCell(action);
            if (Game.isPlacement(action)) {
                cells[cell] = Game.PIECE_P0 + turn;
                hand[turn]--;
            } else {
                int dir = action % 7 - 1;
                int length = ray(cell, dir);
                for (int k = 0; k <= length; k++) {
                    cells[shape.step(cell, dir, k)] = Game.CLAIMED_P0 + turn;
                }
                hand[turn]++;
            }
            turn = 1 - turn;
        }

        void compare(Game game) {
            for (int c = 0; c < cells.length; c++) {
                check(game.contents(c) == cells[c], "cell contents");
            }
            check(game.emptyCount() == empty(), "empty count");
            check(game.toMove() == (empty() == 0 ? Game.NOBODY : turn), "turn");
            for (int p = 0; p < 2; p++) {
                check(game.inHand(p) == hand[p], "in hand");
                check(game.score(p) == score(p), "score");
            }
            int winner = empty() > 0 ? Game.NOBODY
                    : score(0) > score(1) ? 0 : 1;
            check(game.winner() == winner, "winner");
        }
    }

    private static int[] contents(Game game) {
        int[] out = new int[game.cellCount()];
        for (int c = 0; c < out.length; c++) {
            out[c] = game.contents(c);
        }
        return out;
    }

    /* ------------------------------------------------------- Games */

    private static void testBasics() {
        check(Game.maxRadius() == 8, "radius limit of the app");
        check(Game.maxPieces() == 255, "piece limit of the app");
        for (int[] bad : new int[][] {{0, 1}, {9, 1}, {1, 0}, {1, 256}}) {
            try {
                new Game(bad[0], bad[1]).close();
                check(false, "bad game accepted");
            } catch (IllegalArgumentException expected) {
                check(true, "");
            }
        }
        for (int n = 1; n <= Game.maxRadius(); n++) {
            try (Game g = new Game(n, 3)) {
                check(g.cellCount() == 3 * n * (n + 1) + 1, "cell count");
                for (int c = 0; c < g.cellCount(); c++) {
                    check(g.cellAt(g.q(c), g.r(c)) == c, "coordinates");
                }
                check(g.cellAt(n, n) == -1 && g.cellAt(n + 1, 0) == -1,
                        "off the board");
                int[] bad = {-1, g.cellCount() * 7, 65536, 65536 + 7,
                        Integer.MAX_VALUE, Game.sweep(0, 0)};
                for (int action : bad) {
                    check(!g.apply(action), "illegal action accepted");
                }
                check(!g.undo(), "undo of nothing");
                check(g.ply() == 0 && g.emptyCount() == g.cellCount(),
                        "unchanged");
            }
        }
        Game closed = new Game(1, 1);
        closed.close();
        closed.close();
        try {
            closed.apply(0);
            check(false, "closed game used");
        } catch (IllegalStateException expected) {
            check(true, "");
        }
    }

    private static void testRandomGames() {
        Random random = new Random(1);
        for (int i = 0; i < 1500; i++) {
            int n = 1 + i % 8;
            int m = 1 + random.nextInt(i % 5 == 0 ? 255 : 8);
            try (Game g = new Game(n, m)) {
                Model model = new Model(g);
                List<int[]> seen = new ArrayList<>();
                while (!g.isOver()) {
                    List<Integer> moves = model.moves();
                    check(!moves.isEmpty(), "a move exists");
                    int action = moves.get(random.nextInt(moves.size()));
                    seen.add(contents(g));
                    check(g.apply(action), "legal action refused");
                    model.apply(action);
                    model.compare(g);
                    check(g.history()[g.ply() - 1] == action, "history");
                }
                check(!g.apply(Game.placement(0)), "move after the end");
                while (g.ply() > 0) {
                    check(g.undo(), "undo");
                    check(Arrays.equals(contents(g), seen.get(g.ply())),
                            "position after undo");
                }
            }
        }
    }

    /* ------------------------------------------------------- Taps */

    /** The same game as a session, replayed up to a number of moves. */
    private static int[] replayed(Session s, int[] history, int count) {
        try (Game g = new Game(s.game().radius(), s.game().pieces())) {
            for (int i = 0; i < count; i++) {
                check(g.apply(history[i]), "replay");
            }
            return contents(g);
        }
    }

    /** Makes a legal action through taps, as a person would. */
    private static void byTaps(Session s, int action, Random random) {
        Game g = s.game();
        int cell = Game.actionCell(action);
        if (Game.isPlacement(action)) {
            check(s.tap(cell) == Session.Tap.MOVED, "tap to place");
            return;
        }
        check(s.tap(cell) == Session.Tap.SELECTED, "tap to select");
        int dir = action % 7 - 1;
        int length = g.rayLength(cell, dir);
        if (length == 0) {
            check(s.claimOwnCell(), "claim the own cell");
        } else {
            int target = g.step(cell, dir, 1 + random.nextInt(length));
            check(s.directionTo(target) == dir, "direction of a cell");
            check(s.tap(target) == Session.Tap.MOVED, "tap to sweep");
        }
    }

    private static void testTapsAndUndo() {
        Random random = new Random(2);
        for (int i = 0; i < 600; i++) {
            int n = 1 + i % 5;
            int m = 1 + random.nextInt(5);
            Session.Mode mode = i % 3 == 0 ? Session.Mode.TWO_PLAYERS
                    : Session.Mode.VERSUS_COMPUTER;
            int human = i % 2;
            try (Session s = new Session(n, m, mode, human)) {
                Game g = s.game();
                while (!g.isOver()) {
                    Model model = new Model(g);
                    System.arraycopy(contents(g), 0, model.cells, 0,
                            g.cellCount());
                    model.turn = g.toMove();
                    model.hand[0] = g.inHand(0);
                    model.hand[1] = g.inHand(1);
                    List<Integer> moves = model.moves();
                    int action = moves.get(random.nextInt(moves.size()));
                    int[] before = contents(g);
                    int ply = g.ply();

                    if (s.isComputerTurn()) {
                        for (int c = -1; c < g.cellCount(); c++) {
                            check(s.tap(c) == Session.Tap.IGNORED,
                                    "tap during the computer's turn");
                        }
                        check(!s.claimOwnCell(), "claim for the computer");
                        check(s.move(action), "move of the computer");
                    } else {
                        strayTaps(s, random);
                        check(g.ply() == ply, "stray taps do not move");
                        byTaps(s, action, random);
                    }
                    model.apply(action);
                    model.compare(g);
                    check(s.selected() == Session.NONE, "selection dropped");
                    for (int c = 0; c < g.cellCount(); c++) {
                        check(s.changed(c) == (before[c] != g.contents(c)),
                                "changed cells");
                    }
                    if (random.nextInt(8) == 0) {
                        undoAndCheck(s, human);
                    }
                }
                check(s.tap(0) == Session.Tap.IGNORED, "tap after the end");
                while (s.undoTarget() != Session.NONE) {
                    undoAndCheck(s, human);
                }
                int first = mode == Session.Mode.TWO_PLAYERS ? 0 : human;
                check(g.ply() <= first, "undone as far as possible");
                check(!s.undo(), "nothing left to undo");
            }
        }
    }

    /** Taps that must not move: selecting, deselecting, useless cells. */
    private static void strayTaps(Session s, Random random) {
        Game g = s.game();
        for (int i = 0; i < 6; i++) {
            if (s.selected() == Session.NONE) {
                int cell = random.nextInt(g.cellCount() + 1) - 1;
                if (cell >= 0 && g.contents(cell) == Game.EMPTY) {
                    if (g.inHand(g.toMove()) > 0) {
                        continue; /* that would place a piece */
                    }
                    check(s.tap(cell) == Session.Tap.NO_PIECE_IN_HAND,
                            "no piece in hand");
                } else {
                    boolean own = cell >= 0 && g.hasPiece(cell, g.toMove());
                    check(s.tap(cell) == (own ? Session.Tap.SELECTED
                            : Session.Tap.IGNORED), "tap without selection");
                }
            } else {
                int cell = random.nextInt(g.cellCount() + 1) - 1;
                if (s.directionTo(cell) != Session.NONE) {
                    continue;
                }
                boolean other = cell >= 0 && cell != s.selected()
                        && g.hasPiece(cell, g.toMove());
                check(s.tap(cell) == (other ? Session.Tap.SELECTED
                        : Session.Tap.DESELECTED), "tap with selection");
            }
        }
        if (s.selected() != Session.NONE) {
            check(s.tap(Session.NONE) == Session.Tap.DESELECTED, "deselect");
        }
    }

    private static void undoAndCheck(Session s, int human) {
        Game g = s.game();
        int ply = g.ply();
        int target = s.undoTarget();
        int[] history = g.history();
        if (s.mode() == Session.Mode.TWO_PLAYERS) {
            check(target == (ply > 0 ? ply - 1 : Session.NONE), "undo one");
        } else if (target != Session.NONE) {
            check(target < ply && target % 2 == human, "undo to own turn");
            for (int t = target + 1; t < ply; t++) {
                check(t % 2 != human, "no later turn of the person");
            }
        } else {
            check(ply <= human, "undo missing");
        }
        if (target == Session.NONE) {
            check(!s.undo() && g.ply() == ply, "refused undo");
            return;
        }
        check(s.undo() && g.ply() == target, "undo");
        int[] now = contents(g);
        check(Arrays.equals(now, replayed(s, history, target)), "replayed");
        int[] earlier = target > 0 ? replayed(s, history, target - 1) : now;
        for (int c = 0; c < g.cellCount(); c++) {
            check(s.changed(c) == (earlier[c] != now[c]), "marks after undo");
        }
        if (s.mode() == Session.Mode.VERSUS_COMPUTER) {
            check(!s.isComputerTurn(), "the person moves after undo");
        }
    }

    private static void testSaving() {
        Random random = new Random(3);
        for (int i = 0; i < 200; i++) {
            int n = 1 + i % 8;
            try (Session s = new Session(n, 4,
                    Session.Mode.VERSUS_COMPUTER, 1)) {
                int stop = random.nextInt(2 * s.game().cellCount());
                for (int k = 0; k < stop && !s.game().isOver(); k++) {
                    Game g = s.game();
                    int action;
                    do {
                        action = random.nextInt(g.cellCount() * 7);
                    } while (!s.move(action));
                }
                try (Session back = Session.restore(n, 4, s.mode(), 1,
                        s.saveHistory())) {
                    check(back != null, "restore");
                    check(Arrays.equals(contents(back.game()),
                            contents(s.game())), "restored position");
                    check(Arrays.equals(back.game().history(),
                            s.game().history()), "restored history");
                    for (int c = 0; c < s.game().cellCount(); c++) {
                        check(back.changed(c) == s.changed(c),
                                "restored marks");
                    }
                }
            }
        }
        Session.Mode two = Session.Mode.TWO_PLAYERS;
        for (String bad : new String[] {"x", "-1", "7000000", "1", "0,0",
                "0,,7"}) {
            check(Session.restore(2, 3, two, 0, bad) == null, "bad history");
        }
        check(Session.restore(0, 3, two, 0, "") == null, "bad radius");
        check(Session.restore(9, 3, two, 0, "") == null, "bad radius");
        check(Session.restore(2, 0, two, 0, "") == null, "bad pieces");
        check(Session.restore(2, 256, two, 0, "") == null, "bad pieces");
        check(Session.restore(2, 3, two, 2, "") == null, "bad player");
    }

    /* ------------------------------------------------------ Geometry */

    private static void testLayout() {
        float[][] views = {{1080, 1700}, {1700, 800}, {360, 360}, {97, 53}};
        Random random = new Random(4);
        for (int n = 1; n <= 8; n++) {
            try (Game g = new Game(n, 1)) {
                for (float[] view : views) {
                    HexLayout l = new HexLayout(n, view[0], view[1]);
                    float inner = l.size * (float) Math.sqrt(3) / 2;
                    for (int c = 0; c < g.cellCount(); c++) {
                        float x = l.x(g.q(c), g.r(c));
                        float y = l.y(g.r(c));
                        check(x - inner >= -0.01f
                                && x + inner <= view[0] + 0.01f
                                && y - l.size >= -0.01f
                                && y + l.size <= view[1] + 0.01f,
                                "cell inside the view");
                        for (int k = 0; k < 20; k++) {
                            double angle = random.nextDouble() * 2 * Math.PI;
                            double far = random.nextDouble() * 0.98 * inner;
                            check(l.cellAt(g,
                                    x + (float) (far * Math.cos(angle)),
                                    y + (float) (far * Math.sin(angle))) == c,
                                    "point in a cell");
                        }
                    }
                    float beyond = l.x(n + 1, 0);
                    check(l.cellAt(g, beyond, l.y(0)) == Session.NONE,
                            "point beside the board");
                }
                check(new HexLayout(n, 0, 0).cellAt(g, 0, 0) == Session.NONE,
                        "view without size");
            }
        }
    }

    /* ------------------------------------------------------ Computer */

    private static ComputerPlayer.Result think(Game g, long millis,
            int threads, long seed) {
        return new ComputerPlayer(g, millis, threads, seed).run();
    }

    private static void testComputer() throws Exception {
        Random random = new Random(5);

        /* Known results: radius 1 is won by P0 with any number of pieces. */
        for (int m = 1; m <= 5; m++) {
            try (Game g = new Game(1, m)) {
                ComputerPlayer.Result r = think(g, 10000, 2, m);
                check(r != null && r.provenWinner == 0, "radius 1 is proven");
                check(g.apply(r.action), "the proven move is legal");
            }
        }
        /* Radius 2 with one piece: P1 wins after the center opening. */
        try (Game g = new Game(2, 1)) {
            check(g.apply(Game.placement(g.cellAt(0, 0))), "center");
            ComputerPlayer.Result r = think(g, 20000, 1, 7);
            check(r != null && r.provenWinner == 1, "center opening is proven");
        }

        /* Whole games against random moves, on several board sizes. */
        int won = 0;
        int played = 0;
        for (int[] board : new int[][] {{2, 3}, {3, 4}, {4, 6}, {8, 20}}) {
            for (int side = 0; side < 2; side++) {
                try (Game g = new Game(board[0], board[1])) {
                    while (!g.isOver()) {
                        if (g.toMove() == side) {
                            ComputerPlayer.Result r = think(g,
                                    board[0] == 8 ? 20 : 60,
                                    ComputerPlayer.defaultThreads(),
                                    random.nextLong());
                            check(r != null, "a result");
                            /* A decided position is proven without visits. */
                            check(r.visits > 0 || r.provenWinner != Game.NOBODY,
                                    "visits or proof");
                            check(g.apply(r.action), "legal computer move");
                        } else {
                            int action;
                            do {
                                action = random.nextInt(g.cellCount() * 7);
                            } while (!g.apply(action));
                        }
                    }
                    played++;
                    won += g.winner() == side ? 1 : 0;
                }
            }
        }
        System.out.println("  computer against random moves: won " + won
                + " of " + played);
        check(won == played, "the computer beats random moves");

        /* Stopping: soon after cancel(), also while the game changes. */
        long slowest = 0;
        for (int i = 0; i < 20; i++) {
            try (Game g = new Game(5, 8)) {
                ComputerPlayer player = new ComputerPlayer(g, 60000,
                        1 + i % 4, i);
                ComputerPlayer.Result[] result = new ComputerPlayer.Result[1];
                boolean[] returned = new boolean[1];
                Thread t = new Thread(() -> {
                    result[0] = player.run();
                    returned[0] = true;
                });
                t.start();
                long until = System.nanoTime() + (i * 10 + 1) * 1_000_000L;
                while (System.nanoTime() < until) {
                    check(g.apply(Game.placement(random.nextInt(2)))
                            && g.undo(), "move while the computer searches");
                    Thread.sleep(1);
                }
                long start = System.nanoTime();
                player.cancel();
                t.join(10000);
                slowest = Math.max(slowest, System.nanoTime() - start);
                check(returned[0] && result[0] == null, "cancelled search");
            }
        }
        System.out.println("  slowest stop after cancel: "
                + slowest / 1_000_000 + " ms");
        check(slowest < 2_000_000_000L, "cancel takes effect");

        try (Game g = new Game(3, 4)) {
            ComputerPlayer early = new ComputerPlayer(g, 60000, 2, 1);
            early.cancel();
            check(early.run() == null, "cancelled before it ran");
            check(early.run() == null, "run twice");
            long start = System.nanoTime();
            ComputerPlayer.Result r = think(g, 1000, 2, 1);
            long took = (System.nanoTime() - start) / 1_000_000;
            check(r != null && took >= 990 && took < 3000, "time limit");
            System.out.println("  radius 3, 1 s, 2 threads: " + r.iterations
                    + " iterations");
        }
        try (Game g = new Game(1, 1)) {
            while (!g.isOver()) {
                int action;
                do {
                    action = random.nextInt(g.cellCount() * 7);
                } while (!g.apply(action));
            }
            check(think(g, 100, 1, 1) == null, "no search after the end");
        }
    }
}
