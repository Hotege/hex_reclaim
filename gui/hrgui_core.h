/**
 * @file hrgui_core.h
 * @brief Platform-independent logic of the hex_reclaim GUI.
 *
 * Everything the Windows front end needs that is not drawing or event handling
 * lives here, so that it can be tested on any system: the geometry of the board
 * on the screen, the translation of mouse clicks into moves, and the session
 * of a game with its mode, sides and undo rules.
 *
 * Like the library, this module performs no I/O and no dynamic allocation. It
 * is not thread safe: the front end must not change a session while a search
 * that was started from it is running.
 */
#ifndef HRGUI_CORE_H
#define HRGUI_CORE_H

#include <stdbool.h>
#include <stdint.h>

#include "hexreclaim.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @name Screen geometry
 *
 * Cells are pointy-top hexagons whose circumradius is the layout's `size`. The
 * pixel position of cell `(q, r)` is `size * (sqrt(3) * (q + r / 2), 1.5 * r)`
 * from that of the center cell.
 * @{
 */

/** @brief Where and how large the board is drawn. */
typedef struct {
    double size; /**< Circumradius of a cell, in pixels. */
    double ox;   /**< Pixel x of the center of cell `(0, 0)`. */
    double oy;   /**< Pixel y of the center of cell `(0, 0)`. */
} hrg_layout;

/**
 * @brief Chooses the largest cells that let a board fit into a rectangle.
 *
 * The board is centered in the rectangle.
 *
 * @param[out] layout The layout.
 * @param[in]  radius Board radius.
 * @param[in]  left   Left edge of the rectangle.
 * @param[in]  top    Top edge of the rectangle.
 * @param[in]  width  Width of the rectangle.
 * @param[in]  height Height of the rectangle.
 */
void hrg_layout_fit(hrg_layout *layout, int radius, double left, double top,
                    double width, double height);

/**
 * @brief Gets the pixel position of the center of a cell.
 *
 * @param layout The layout.
 * @param at     Coordinates of the cell; they need not be on the board.
 * @param[out] x Receives the pixel x.
 * @param[out] y Receives the pixel y.
 */
void hrg_cell_center(const hrg_layout *layout, hr_coord at, double *x,
                     double *y);

/**
 * @brief Gets the cell that a pixel belongs to.
 *
 * The result may be outside the board; test it with hr_board_index().
 *
 * @param layout The layout.
 * @param x      Pixel x.
 * @param y      Pixel y.
 * @return The coordinates of the cell whose hexagon contains the pixel.
 */
hr_coord hrg_pixel_to_cell(const hrg_layout *layout, double x, double y);

/**
 * @brief Gets the corners of a hexagon.
 *
 * @param[in]  cx   Pixel x of the center.
 * @param[in]  cy   Pixel y of the center.
 * @param[in]  size Circumradius.
 * @param[out] xs   Receives the x of the six corners, clockwise from the upper
 *                  right one.
 * @param[out] ys   Receives the y of the six corners.
 */
void hrg_hex_corners(double cx, double cy, double size, double xs[6],
                     double ys[6]);

/**
 * @brief Gets the unit vector on the screen that points in a direction.
 *
 * @param[in]  dir Direction.
 * @param[out] dx  Receives the x part, which grows to the right.
 * @param[out] dy  Receives the y part, which grows downwards.
 */
void hrg_dir_vector(hr_dir dir, double *dx, double *dy);

/** @} */

/**
 * @name Game session
 * @{
 */

/** @brief Who plays the two sides. */
typedef enum {
    HRG_VS_COMPUTER = 0, /**< A person against the computer. */
    HRG_TWO_PLAYERS      /**< Two people at one screen. */
} hrg_mode;

/** @brief Settings of a game. */
typedef struct {
    int radius;          /**< Board radius `n`. */
    int pieces;          /**< Pieces per player `m`. */
    hrg_mode mode;       /**< Who plays. */
    hr_player human;     /**< Side of the person in ::HRG_VS_COMPUTER: ::HR_P0
                              moves first. Ignored in the other mode. */
    unsigned think_ms;   /**< Thinking time of the computer per move, in
                              milliseconds. Kept for the front end; this module
                              does not use it. */
} hrg_settings;

/**
 * @brief A game in progress, with what the screen needs to show it.
 *
 * Only the front end's single UI thread may change it.
 */
typedef struct {
    hrg_settings settings; /**< Settings of this game. */
    hr_game game;          /**< The game itself. */
    int selected;          /**< Cell index of the piece chosen for a sweep, or
                                -1. */
    /** Cells changed by each move, indexed by ply, as bit sets. */
    uint64_t changed[HR_MAX_PLIES][HR_SET_WORDS];
} hrg_session;

/**
 * @brief Starts a new game.
 *
 * @param[out] session  The session.
 * @param[in]  settings Settings; they are copied.
 * @retval HR_OK      Success.
 * @retval HR_ERR_ARG A pointer is NULL or a setting is out of range; the session
 *                    is left unmodified.
 */
hr_status hrg_start(hrg_session *session, const hrg_settings *settings);

/**
 * @brief Tells whether a player is played by the computer.
 *
 * @param session The session.
 * @param player  ::HR_P0 or ::HR_P1.
 * @return `true` in ::HRG_VS_COMPUTER for the side that is not the person's.
 */
bool hrg_is_computer(const hrg_session *session, hr_player player);

/**
 * @brief Tells whether it is the computer's turn.
 *
 * @param session The session.
 * @return `true` if the game is in progress and the computer is to move.
 */
bool hrg_computer_to_move(const hrg_session *session);

/**
 * @brief Tells whether a person is to move.
 *
 * @param session The session.
 * @return `true` if the game is in progress and the computer is not to move.
 */
bool hrg_human_to_move(const hrg_session *session);

/**
 * @brief Makes a move for the player to move.
 *
 * Records which cells the move changed, and clears the selection.
 *
 * @param session The session.
 * @param move    The move.
 * @return ::HR_OK, or the error of hr_apply(), in which case nothing changes.
 */
hr_status hrg_play(hrg_session *session, hr_move move);

/**
 * @brief Tells whether the last move changed a cell.
 *
 * @param session The session.
 * @param cell    Cell index.
 * @return `true` if the cell was changed by the most recent move.
 */
bool hrg_changed_by_last_move(const hrg_session *session, int cell);

/**
 * @brief Gets the number of moves that have been made.
 *
 * @param session The session.
 * @return The ply, which is also the index of the side to move: even for
 *         ::HR_P0, odd for ::HR_P1.
 */
int hrg_ply(const hrg_session *session);

/**
 * @brief Finds the position that undo returns to.
 *
 * Against the computer, undo goes back to the last earlier moment at which the
 * person was to move, so that a person's move and the answer to it are taken
 * back together, and so that taking back the person's move while the computer
 * is thinking leaves the person to move. With two players, a single move is
 * taken back.
 *
 * @param session The session.
 * @return The number of moves that remain after an undo, or -1 if there is
 *         nothing to take back.
 */
int hrg_undo_target(const hrg_session *session);

/**
 * @brief Takes moves back as hrg_undo_target() says, and clears the selection.
 *
 * @param session The session.
 * @return `true` if moves were taken back.
 */
bool hrg_undo(hrg_session *session);

/** @} */

/**
 * @name Mouse input
 *
 * A move is made in one or two clicks. An empty cell is clicked to place a piece
 * on it. A piece of the player to move is clicked to choose it; then a click on
 * a cell of one of its rays, or on the marker of a direction that is blocked at
 * the first cell, sweeps in that direction. Any other click lets go of the
 * piece.
 * @{
 */

/** @brief Radius of the marker that stands for a blocked direction, in units of
    the cell size. */
#define HRG_MARKER_RADIUS 0.24

/** @brief Distance of such a marker from the center of its cell, in units of
    the cell size. */
#define HRG_MARKER_DIST 0.60

/** @brief What a click did. */
typedef enum {
    HRG_CLICK_IGNORED = 0, /**< Nothing happened. */
    HRG_CLICK_SELECTED,    /**< A piece was chosen. */
    HRG_CLICK_DESELECTED,  /**< The chosen piece was let go. */
    HRG_CLICK_MOVE,        /**< A move was made up; the caller plays it. */
    HRG_CLICK_NO_PIECES    /**< A placement was meant but the hand is empty. */
} hrg_click_result;

/**
 * @brief Tells which sweep a click at a place would make.
 *
 * Needs a chosen piece. Also tells which direction to highlight under the mouse.
 *
 * @param session The session.
 * @param at      Cell under the mouse.
 * @param dx      Horizontal offset of the mouse from the center of that cell, in
 *                units of the cell size, growing to the right.
 * @param dy      Vertical offset, growing downwards.
 * @return The direction, or -1 if there is no chosen piece or the place does not
 *         belong to a ray of it.
 */
int hrg_sweep_dir_at(const hrg_session *session, hr_coord at, double dx,
                     double dy);

/**
 * @brief Handles a click on a cell.
 *
 * Does nothing unless a person is to move.
 *
 * @param session  The session; its selection may change.
 * @param at       Cell under the mouse; it may be off the board.
 * @param dx       Horizontal offset of the mouse from the center of that cell, in
 *                 units of the cell size.
 * @param dy       Vertical offset.
 * @param[out] move Receives the move for ::HRG_CLICK_MOVE; not otherwise.
 * @return What the click did.
 */
hrg_click_result hrg_click(hrg_session *session, hr_coord at, double dx,
                           double dy, hr_move *move);

/**
 * @brief Lets go of the chosen piece.
 *
 * @param session The session.
 * @return `true` if there was one.
 */
bool hrg_deselect(hrg_session *session);

/** @} */

#ifdef __cplusplus
}
#endif

#endif /* HRGUI_CORE_H */
