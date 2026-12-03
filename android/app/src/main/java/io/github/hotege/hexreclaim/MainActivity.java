package io.github.hotege.hexreclaim;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.SharedPreferences;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.view.WindowManager;
import android.widget.ArrayAdapter;
import android.widget.Button;
import android.widget.EditText;
import android.widget.RadioGroup;
import android.widget.Spinner;
import android.widget.TextView;
import android.widget.Toast;

/** The only screen: the board, who is to move, and the controls. */
public final class MainActivity extends Activity {
    private static final String PREFERENCES = "game";
    /** Choices of the new-game dialog, in the order they are saved. */
    private static final int[] OPPONENTS = {R.id.you_first,
            R.id.computer_first, R.id.random_first, R.id.two_players};
    private static final int TWO_PLAYERS = 3;
    private static final int RANDOM_FIRST = 2;
    private static final int[] THINK_MILLIS = {500, 1000, 2000, 5000, 10000,
            30000};

    private static final int DEFAULT_RADIUS = 3;
    private static final int DEFAULT_PIECES = 4;
    private static final int DEFAULT_THINK = 2;

    private final Handler main = new Handler(Looper.getMainLooper());
    private Session session;
    private int choice;
    private int think = DEFAULT_THINK;
    /** The search under way, or null. */
    private ComputerPlayer thinking;
    /** What the computer said about its last move. */
    private String note = "";
    private boolean resumed;
    private AlertDialog dialog;

    private BoardView board;
    private TextView player0;
    private TextView player1;
    private TextView status;
    private TextView remark;
    private Button undo;
    private Button claim;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        setContentView(R.layout.activity_main);
        board = findViewById(R.id.board);
        player0 = findViewById(R.id.player0);
        player1 = findViewById(R.id.player1);
        status = findViewById(R.id.status);
        remark = findViewById(R.id.note);
        undo = findViewById(R.id.undo);
        claim = findViewById(R.id.claim);

        board.setListener(this::tapped);
        findViewById(R.id.new_game).setOnClickListener(v -> askNewGame());
        findViewById(R.id.rules).setOnClickListener(v -> showRules());
        undo.setOnClickListener(v -> takeBack());
        claim.setOnClickListener(v -> claimOwnCell());

        load();
        update();
    }

    @Override
    protected void onResume() {
        super.onResume();
        resumed = true;
        startThinking();
        update();
    }

    @Override
    protected void onPause() {
        resumed = false;
        stopThinking();
        save();
        super.onPause();
    }

    @Override
    protected void onDestroy() {
        if (dialog != null) {
            dialog.dismiss();
        }
        session.close();
        super.onDestroy();
    }

    /* ------------------------------------------------------------- Playing */

    private void tapped(int cell) {
        Session.Tap tap = session.tap(cell);
        if (tap == Session.Tap.NO_PIECE_IN_HAND) {
            Toast.makeText(this, R.string.no_piece_in_hand, Toast.LENGTH_SHORT)
                    .show();
        }
        if (tap == Session.Tap.MOVED) {
            note = "";
        }
        /* Also retries a search that could not be started before. */
        startThinking();
        update();
    }

    private void claimOwnCell() {
        if (session.claimOwnCell()) {
            note = "";
            startThinking();
            update();
        }
    }

    private void takeBack() {
        if (session.undoTarget() == Session.NONE) {
            return;
        }
        stopThinking();
        session.undo();
        note = "";
        startThinking();
        update();
    }

    private void startThinking() {
        if (!resumed || thinking != null || !session.isComputerTurn()) {
            return;
        }
        ComputerPlayer player = new ComputerPlayer(session.game(),
                THINK_MILLIS[think], ComputerPlayer.defaultThreads(),
                System.nanoTime());
        thinking = player;
        new Thread(null, () -> {
            ComputerPlayer.Result result = player.run();
            main.post(() -> thought(player, result));
        }, "computer", 2 << 20).start();
        getWindow().addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void stopThinking() {
        if (thinking != null) {
            thinking.cancel();
            thinking = null;
        }
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
    }

    private void thought(ComputerPlayer player, ComputerPlayer.Result result) {
        if (player != thinking) {
            return; /* stopped meanwhile */
        }
        thinking = null;
        getWindow().clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON);
        int computer = session.game().toMove();
        if (result == null || !session.move(result.action)) {
            note = getString(R.string.search_failed);
        } else if (result.provenWinner != Game.NOBODY) {
            note = getString(result.provenWinner == computer
                    ? R.string.computer_wins_for_sure
                    : R.string.you_can_force_a_win);
        } else if (result.visits > 0) {
            note = getString(R.string.estimate,
                    Math.round(100.0 * result.wins / result.visits),
                    result.iterations);
        } else {
            note = "";
        }
        update();
    }

    /* ------------------------------------------------------------ Showing */

    private void update() {
        Game game = session.game();
        board.show(session);
        player0.setText(describe(0));
        player1.setText(describe(1));
        if (game.isOver()) {
            int winner = game.winner();
            status.setText(getString(R.string.wins, name(winner),
                    game.score(winner), game.score(1 - winner)));
        } else if (session.mode() == Session.Mode.TWO_PLAYERS) {
            status.setText(getString(R.string.to_move, name(game.toMove())));
        } else if (!session.isComputerTurn()) {
            status.setText(R.string.your_turn);
        } else if (thinking != null) {
            status.setText(R.string.thinking);
        } else {
            status.setText(R.string.computer_turn);
        }
        remark.setText(note);
        undo.setEnabled(session.undoTarget() != Session.NONE);
        claim.setEnabled(!game.isOver() && !session.isComputerTurn()
                && session.blockedDirection() != Session.NONE);
    }

    private String name(int player) {
        String color = getString(player == 0 ? R.string.player0
                : R.string.player1);
        if (session.mode() == Session.Mode.TWO_PLAYERS) {
            return color;
        }
        return getString(player == session.human() ? R.string.name_you
                : R.string.name_computer, color);
    }

    private String describe(int player) {
        Game game = session.game();
        return getString(R.string.player_summary, name(player),
                game.score(player), game.inHand(player));
    }

    private void showRules() {
        dialog = new AlertDialog.Builder(this)
                .setTitle(R.string.rules)
                .setMessage(R.string.rules_text)
                .setPositiveButton(android.R.string.ok, null)
                .show();
    }

    /* ------------------------------------------------------------ New game */

    private void askNewGame() {
        View view = getLayoutInflater().inflate(R.layout.dialog_new_game, null);
        RadioGroup opponent = view.findViewById(R.id.opponent);
        Spinner radius = view.findViewById(R.id.radius);
        EditText pieces = view.findViewById(R.id.pieces);
        Spinner time = view.findViewById(R.id.think_time);

        opponent.check(OPPONENTS[choice]);
        String[] radii = new String[Game.maxRadius()];
        for (int n = 1; n <= radii.length; n++) {
            radii[n - 1] = getString(R.string.radius_item, n,
                    3 * n * (n + 1) + 1);
        }
        fillSpinner(radius, radii, session.game().radius() - 1);
        pieces.setText(Integer.toString(session.game().pieces()));
        String[] times = new String[THINK_MILLIS.length];
        for (int i = 0; i < times.length; i++) {
            times[i] = getString(R.string.seconds_item,
                    THINK_MILLIS[i] % 1000 == 0
                            ? Integer.toString(THINK_MILLIS[i] / 1000)
                            : Float.toString(THINK_MILLIS[i] / 1000f));
        }
        fillSpinner(time, times, think);

        dialog = new AlertDialog.Builder(this)
                .setTitle(R.string.new_game)
                .setView(view)
                .setNegativeButton(android.R.string.cancel, null)
                .setPositiveButton(R.string.start, (d, which) -> {
                    for (int i = 0; i < OPPONENTS.length; i++) {
                        if (opponent.getCheckedRadioButtonId()
                                == OPPONENTS[i]) {
                            choice = i;
                        }
                    }
                    think = time.getSelectedItemPosition();
                    newGame(radius.getSelectedItemPosition() + 1,
                            parsePieces(pieces.getText().toString()));
                })
                .show();
    }

    private void fillSpinner(Spinner spinner, String[] items, int selected) {
        ArrayAdapter<String> adapter = new ArrayAdapter<>(this,
                android.R.layout.simple_spinner_item, items);
        adapter.setDropDownViewResource(
                android.R.layout.simple_spinner_dropdown_item);
        spinner.setAdapter(adapter);
        spinner.setSelection(selected);
    }

    private static int parsePieces(String text) {
        try {
            int value = Integer.parseInt(text.trim());
            return Math.max(1, Math.min(Game.maxPieces(), value));
        } catch (NumberFormatException e) {
            return DEFAULT_PIECES;
        }
    }

    private void newGame(int radius, int pieces) {
        stopThinking();
        session.close();
        session = createSession(radius, pieces);
        note = "";
        startThinking();
        update();
    }

    private Session createSession(int radius, int pieces) {
        if (choice == TWO_PLAYERS) {
            return new Session(radius, pieces, Session.Mode.TWO_PLAYERS, 0);
        }
        int human = choice == RANDOM_FIRST ? (int) (System.nanoTime() / 1000 & 1)
                : choice;
        return new Session(radius, pieces, Session.Mode.VERSUS_COMPUTER, human);
    }

    /* ------------------------------------------------------------- Saving */

    private void save() {
        getSharedPreferences(PREFERENCES, MODE_PRIVATE).edit()
                .putInt("choice", choice)
                .putInt("think", think)
                .putInt("radius", session.game().radius())
                .putInt("pieces", session.game().pieces())
                .putInt("human", session.human())
                .putString("history", session.saveHistory())
                .apply();
    }

    private void load() {
        SharedPreferences saved = getSharedPreferences(PREFERENCES,
                MODE_PRIVATE);
        choice = saved.getInt("choice", 0);
        if (choice < 0 || choice >= OPPONENTS.length) {
            choice = 0;
        }
        think = saved.getInt("think", DEFAULT_THINK);
        if (think < 0 || think >= THINK_MILLIS.length) {
            think = DEFAULT_THINK;
        }
        session = Session.restore(
                saved.getInt("radius", DEFAULT_RADIUS),
                saved.getInt("pieces", DEFAULT_PIECES),
                choice == TWO_PLAYERS ? Session.Mode.TWO_PLAYERS
                        : Session.Mode.VERSUS_COMPUTER,
                saved.getInt("human", 0),
                saved.getString("history", ""));
        if (session == null) {
            session = createSession(DEFAULT_RADIUS, DEFAULT_PIECES);
        }
    }
}
