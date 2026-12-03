package io.github.hotege.hexreclaim;

/**
 * The native functions, implemented in hexreclaim_jni.c. Use {@link Game} and
 * {@link ComputerPlayer} instead of calling them directly: handles are not
 * checked.
 */
final class NativeLib {
    static {
        System.loadLibrary("hexreclaim_jni");
    }

    private NativeLib() {
    }

    static native int maxRadius();

    static native int maxPieces();

    static native long gameNew(int radius, int pieces);

    static native void gameFree(long game);

    static native int gameApply(long game, int action);

    static native int gameUndo(long game);

    static native void gameState(long game, int[] out);

    static native void gameCoords(long game, int[] q, int[] r);

    static native void gameCells(long game, int[] out);

    static native int gameRayLength(long game, int cell, int dir);

    static native int gameHistory(long game, int index);

    static native long searchNew(long game, long seed);

    static native void searchFree(long search);

    static native int searchRun(long search, int threads, int iterations);

    static native void searchResult(long search, long[] out);
}
