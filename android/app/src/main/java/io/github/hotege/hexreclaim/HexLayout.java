package io.github.hotege.hexreclaim;

/**
 * Where the cells of a board are in a rectangle: pointy-top hexagons, with r
 * increasing downwards.
 */
final class HexLayout {
    private static final float SQRT3 = (float) Math.sqrt(3);

    private final int radius;
    /** Distance from the center of a cell to its corners. */
    final float size;
    private final float centerX;
    private final float centerY;

    HexLayout(int radius, float width, float height) {
        this.radius = radius;
        float across = SQRT3 * (2 * radius + 1);
        float down = 1.5f * (2 * radius) + 2;
        size = Math.max(0, Math.min(width / across, height / down));
        centerX = width / 2;
        centerY = height / 2;
    }

    float x(int q, int r) {
        return centerX + size * SQRT3 * (q + r / 2f);
    }

    float y(int r) {
        return centerY + size * 1.5f * r;
    }

    /**
     * The cell of a game that contains a point, or {@link Session#NONE}
     * beside the board.
     */
    int cellAt(Game game, float px, float py) {
        if (size <= 0 || game.radius() != radius) {
            return Session.NONE;
        }
        float r = (py - centerY) / (1.5f * size);
        float q = (px - centerX) / (SQRT3 * size) - r / 2;
        float s = -q - r;
        int rq = Math.round(q);
        int rr = Math.round(r);
        int rs = Math.round(s);
        float dq = Math.abs(rq - q);
        float dr = Math.abs(rr - r);
        float ds = Math.abs(rs - s);
        if (dq > dr && dq > ds) {
            rq = -rr - rs;
        } else if (dr > ds) {
            rr = -rq - rs;
        }
        return game.cellAt(rq, rr);
    }
}
