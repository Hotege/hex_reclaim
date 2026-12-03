package io.github.hotege.hexreclaim;

import android.content.Context;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Path;
import android.util.AttributeSet;
import android.view.MotionEvent;
import android.view.View;
import android.view.ViewConfiguration;

/**
 * Draws the board of a session and reports taps. While a piece is selected, the
 * cells it can sweep over are lit, and a dot at the end of each ray tells how
 * many cells that sweep claims.
 */
public final class BoardView extends View {
    interface Listener {
        /** A tap on a cell, or beside the board ({@link Session#NONE}). */
        void onCellTap(int cell);
    }

    private final Paint fill = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint line = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Paint text = new Paint(Paint.ANTI_ALIAS_FLAG);
    private final Path hexagon = new Path();
    private final int touchSlop;
    private Session session;
    private Listener listener;
    private float downX;
    private float downY;

    public BoardView(Context context, AttributeSet attributes) {
        super(context, attributes);
        line.setStyle(Paint.Style.STROKE);
        text.setTextAlign(Paint.Align.CENTER);
        text.setFakeBoldText(true);
        touchSlop = ViewConfiguration.get(context).getScaledTouchSlop();
    }

    void setListener(Listener listener) {
        this.listener = listener;
    }

    void show(Session session) {
        this.session = session;
        invalidate();
    }

    private HexLayout layout() {
        return new HexLayout(session.game().radius(), getWidth(), getHeight());
    }

    private int color(int id) {
        return getContext().getColor(id);
    }

    @Override
    protected void onDraw(Canvas canvas) {
        if (session == null) {
            return;
        }
        Game game = session.game();
        HexLayout layout = layout();
        float size = layout.size;
        int[] players = {color(R.color.player0), color(R.color.player1)};
        int selected = session.selected();

        for (int c = 0; c < game.cellCount(); c++) {
            float x = layout.x(game.q(c), game.r(c));
            float y = layout.y(game.r(c));
            outline(x, y, size * 0.94f);

            int contents = game.contents(c);
            if (contents >= Game.CLAIMED_P0) {
                fill.setColor(players[game.owner(c)]);
            } else if (session.directionTo(c) != Session.NONE) {
                fill.setColor(color(R.color.cell_ray));
            } else {
                fill.setColor(color(R.color.cell_empty));
            }
            canvas.drawPath(hexagon, fill);

            if (session.changed(c)) {
                line.setColor(color(R.color.last_move));
                line.setStrokeWidth(size * 0.13f);
                canvas.drawPath(hexagon, line);
            }
            if (contents == Game.PIECE_P0 || contents == Game.PIECE_P0 + 1) {
                fill.setColor(players[game.owner(c)]);
                canvas.drawCircle(x, y, size * 0.54f, fill);
                if (c == selected) {
                    line.setColor(color(R.color.selection));
                    line.setStrokeWidth(size * 0.14f);
                    canvas.drawCircle(x, y, size * 0.68f, line);
                }
            }
        }

        if (selected == Session.NONE) {
            return;
        }
        text.setTextSize(size * 0.62f);
        for (int dir = 0; dir < Game.DIRECTIONS; dir++) {
            int length = game.rayLength(selected, dir);
            if (length <= 0) {
                continue;
            }
            int end = game.step(selected, dir, length);
            float x = layout.x(game.q(end), game.r(end));
            float y = layout.y(game.r(end));
            fill.setColor(color(R.color.selection));
            canvas.drawCircle(x, y, size * 0.48f, fill);
            text.setColor(color(R.color.background));
            /* The sweep claims the cell of the piece as well. */
            canvas.drawText(Integer.toString(length + 1), x,
                    y - (text.ascent() + text.descent()) / 2, text);
        }
    }

    private void outline(float x, float y, float size) {
        float w = size * (float) Math.sqrt(3) / 2;
        hexagon.rewind();
        hexagon.moveTo(x, y - size);
        hexagon.lineTo(x + w, y - size / 2);
        hexagon.lineTo(x + w, y + size / 2);
        hexagon.lineTo(x, y + size);
        hexagon.lineTo(x - w, y + size / 2);
        hexagon.lineTo(x - w, y - size / 2);
        hexagon.close();
    }

    @Override
    public boolean onTouchEvent(MotionEvent event) {
        switch (event.getActionMasked()) {
        case MotionEvent.ACTION_DOWN:
            downX = event.getX();
            downY = event.getY();
            return true;
        case MotionEvent.ACTION_UP:
            if (Math.hypot(event.getX() - downX, event.getY() - downY)
                    <= touchSlop && session != null && listener != null) {
                performClick();
                listener.onCellTap(layout().cellAt(session.game(),
                        event.getX(), event.getY()));
            }
            return true;
        default:
            return true;
        }
    }

    @Override
    public boolean performClick() {
        return super.performClick();
    }
}
