package io.github.hotege.hexreclaim;

import java.util.concurrent.atomic.AtomicBoolean;

/**
 * One search for a move of the computer. Create it on the thread that owns the
 * game; it copies the position, so {@link #run()} may then work on another
 * thread while the game goes on being used.
 */
final class ComputerPlayer {
    static final class Result {
        final int action;
        final long visits;
        final long wins;
        final long iterations;
        /** The winner with best play, or {@link Game#NOBODY} if unknown. */
        final int provenWinner;

        private Result(long[] raw) {
            action = (int) raw[0];
            visits = raw[1];
            wins = raw[2];
            iterations = raw[4];
            int proven = (int) raw[5];
            provenWinner = proven != Game.NOBODY ? proven : (int) raw[3];
        }
    }

    /** Aim for batches of about this length, between which a stop is seen. */
    private static final long BATCH_NANOS = 25_000_000L;
    private static final int MIN_BATCH = 64;
    private static final int MAX_BATCH = 1 << 20;

    private final AtomicBoolean cancelled = new AtomicBoolean();
    private final long millis;
    private final int threads;
    private long search;

    ComputerPlayer(Game game, long millis, int threads, long seed) {
        this.millis = millis;
        this.threads = Math.max(1, threads);
        search = NativeLib.searchNew(game.handle(), seed);
    }

    /** One processor is left to the interface; phones heat up with many. */
    static int defaultThreads() {
        int processors = Runtime.getRuntime().availableProcessors();
        return Math.max(1, Math.min(4, processors >= 3 ? processors - 1
                : processors));
    }

    void cancel() {
        cancelled.set(true);
    }

    boolean isCancelled() {
        return cancelled.get();
    }

    /**
     * Searches until the time is up, the position is proven or cancel() is
     * called, and frees the search. May be called once. Returns null if it was
     * cancelled or there was no memory for the search.
     */
    Result run() {
        if (search == 0) {
            return null;
        }
        try {
            long deadline = System.nanoTime() + millis * 1_000_000L;
            long[] raw = new long[6];
            int batch = MIN_BATCH * 4;
            long start;
            do {
                if (cancelled.get()) {
                    return null;
                }
                start = System.nanoTime();
                NativeLib.searchRun(search, threads, batch);
                long took = System.nanoTime() - start;
                if (took < BATCH_NANOS / 2 && batch < MAX_BATCH) {
                    batch *= 2;
                } else if (took > BATCH_NANOS * 2 && batch > MIN_BATCH) {
                    batch /= 2;
                }
                NativeLib.searchResult(search, raw);
                /* A position already decided is proven without iterations. */
            } while (raw[5] == Game.NOBODY && System.nanoTime() < deadline);
            return cancelled.get() ? null : new Result(raw);
        } finally {
            NativeLib.searchFree(search);
            search = 0;
        }
    }
}
