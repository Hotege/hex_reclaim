/**
 * @file hrgui_core.c
 * @brief Platform-independent logic of the hex_reclaim GUI.
 */
#include "hrgui_core.h"

#include <math.h>
#include <string.h>

/** @brief Square root of 3. */
#define SQRT3 1.7320508075688772

/** @brief Pi. */
#define PI 3.14159265358979323846

/** @brief Horizontal parts of the unit vectors of the directions. */
static const double DIR_DX[HR_DIR_COUNT] = {1.0, 0.5, -0.5, -1.0, -0.5, 0.5};

/** @brief Vertical parts of the unit vectors of the directions. */
static const double DIR_DY[HR_DIR_COUNT] = {
    0.0, -SQRT3 / 2, -SQRT3 / 2, 0.0, SQRT3 / 2, SQRT3 / 2};

void hrg_layout_fit(hrg_layout *layout, int radius, double left, double top,
                    double width, double height)
{
    double by_width = width / (SQRT3 * (2 * radius + 1));
    double by_height = height / (3.0 * radius + 2);

    layout->size = by_width < by_height ? by_width : by_height;
    if (layout->size < 1.0)
        layout->size = 1.0;
    layout->ox = left + width / 2;
    layout->oy = top + height / 2;
}

void hrg_cell_center(const hrg_layout *layout, hr_coord at, double *x,
                     double *y)
{
    *x = layout->ox + layout->size * SQRT3 * (at.q + at.r / 2.0);
    *y = layout->oy + layout->size * 1.5 * at.r;
}

hr_coord hrg_pixel_to_cell(const hrg_layout *layout, double x, double y)
{
    double px = (x - layout->ox) / layout->size;
    double py = (y - layout->oy) / layout->size;
    double fx = SQRT3 / 3.0 * px - py / 3.0; /* cube coordinates */
    double fz = 2.0 / 3.0 * py;
    double fy = -fx - fz;
    double rx = round(fx), ry = round(fy), rz = round(fz);
    double ex = fabs(rx - fx), ey = fabs(ry - fy), ez = fabs(rz - fz);
    hr_coord at;

    if (ex > ey && ex > ez)
        rx = -ry - rz;
    else if (ey > ez)
        ry = -rx - rz;
    else
        rz = -rx - ry;
    at.q = (int)rx;
    at.r = (int)rz;
    return at;
}

void hrg_hex_corners(double cx, double cy, double size, double xs[6],
                     double ys[6])
{
    for (int i = 0; i < 6; i++) {
        double angle = (60.0 * i - 30.0) * PI / 180.0;
        xs[i] = cx + size * cos(angle);
        ys[i] = cy + size * sin(angle);
    }
}

void hrg_dir_vector(hr_dir dir, double *dx, double *dy)
{
    *dx = DIR_DX[dir];
    *dy = DIR_DY[dir];
}

hr_status hrg_start(hrg_session *session, const hrg_settings *settings)
{
    if (session == NULL || settings == NULL)
        return HR_ERR_ARG;
    if (settings->human != HR_P0 && settings->human != HR_P1)
        return HR_ERR_ARG;
    if (settings->mode != HRG_VS_COMPUTER && settings->mode != HRG_TWO_PLAYERS)
        return HR_ERR_ARG;

    hr_status status = hr_init(&session->game, settings->radius,
                               settings->pieces);
    if (status != HR_OK)
        return status;
    session->settings = *settings;
    session->selected = -1;
    memset(session->changed, 0, sizeof session->changed);
    return HR_OK;
}

bool hrg_is_computer(const hrg_session *session, hr_player player)
{
    return session->settings.mode == HRG_VS_COMPUTER &&
           player != session->settings.human;
}

bool hrg_computer_to_move(const hrg_session *session)
{
    hr_player mover = hr_to_move(&session->game);

    return mover != HR_NOBODY && hrg_is_computer(session, mover);
}

bool hrg_human_to_move(const hrg_session *session)
{
    return !hr_is_over(&session->game) && !hrg_computer_to_move(session);
}

hr_status hrg_play(hrg_session *session, hr_move move)
{
    const hr_pos *pos = hr_game_position(&session->game);
    int cells = hr_cell_count(&session->game);
    hr_cell before[HR_MAX_CELLS];

    for (int i = 0; i < cells; i++)
        before[i] = hr_pos_cell(pos, i);

    hr_status status = hr_apply(&session->game, move);
    if (status != HR_OK)
        return status;

    uint64_t *set = session->changed[hr_ply(&session->game) - 1];
    memset(set, 0, sizeof session->changed[0]);
    pos = hr_game_position(&session->game);
    for (int i = 0; i < cells; i++)
        if (hr_pos_cell(pos, i) != before[i])
            set[i >> 6] |= (uint64_t)1 << (i & 63);
    session->selected = -1;
    return HR_OK;
}

bool hrg_changed_by_last_move(const hrg_session *session, int cell)
{
    int ply = hr_ply(&session->game);

    if (ply == 0 || cell < 0 || cell >= hr_cell_count(&session->game))
        return false;
    return hr_set_has(session->changed[ply - 1], cell);
}

int hrg_ply(const hrg_session *session)
{
    return hr_ply(&session->game);
}

int hrg_undo_target(const hrg_session *session)
{
    int ply = hr_ply(&session->game);
    int target;

    if (ply == 0)
        return -1;
    target = ply - 1;
    if (session->settings.mode == HRG_VS_COMPUTER &&
        (target & 1) != (int)session->settings.human)
        target--; /* the move before was the computer's: take it back too */
    return target >= 0 ? target : -1;
}

bool hrg_undo(hrg_session *session)
{
    int target = hrg_undo_target(session);

    if (target < 0)
        return false;
    while (hr_ply(&session->game) > target)
        if (hr_undo(&session->game) != HR_OK)
            return false;
    session->selected = -1;
    return true;
}

/**
 * @brief Gets the contents that a piece of the player to move has.
 *
 * @param session The session.
 * @return ::HR_PIECE_P0 or ::HR_PIECE_P1.
 */
static hr_cell own_piece(const hrg_session *session)
{
    return hr_to_move(&session->game) == HR_P0 ? HR_PIECE_P0 : HR_PIECE_P1;
}

int hrg_sweep_dir_at(const hrg_session *session, hr_coord at, double dx,
                     double dy)
{
    const hr_board *board = hr_game_board(&session->game);
    const hr_pos *pos = hr_game_position(&session->game);
    int cell = hr_board_index(board, at);
    int from = session->selected;

    if (from < 0 || cell < 0)
        return -1;

    if (cell == from) {
        for (int d = 0; d < HR_DIR_COUNT; d++) {
            if (hr_pos_ray_length(board, pos, from, (hr_dir)d) != 0)
                continue;
            double ex = dx - HRG_MARKER_DIST * DIR_DX[d];
            double ey = dy - HRG_MARKER_DIST * DIR_DY[d];
            if (ex * ex + ey * ey <= HRG_MARKER_RADIUS * HRG_MARKER_RADIUS)
                return d;
        }
        return -1;
    }

    for (int d = 0; d < HR_DIR_COUNT; d++) {
        int length = hr_pos_ray_length(board, pos, from, (hr_dir)d);
        hr_coord c = {board->q[from], board->r[from]};

        for (int k = 1; k <= length; k++) {
            c = hr_step(c, (hr_dir)d);
            if (c.q == at.q && c.r == at.r)
                return d;
        }
    }
    return -1;
}

hrg_click_result hrg_click(hrg_session *session, hr_coord at, double dx,
                           double dy, hr_move *move)
{
    const hr_board *board = hr_game_board(&session->game);
    const hr_pos *pos = hr_game_position(&session->game);
    int cell = hr_board_index(board, at);

    if (!hrg_human_to_move(session))
        return HRG_CLICK_IGNORED;

    if (cell < 0) {
        if (!hrg_deselect(session))
            return HRG_CLICK_IGNORED;
        return HRG_CLICK_DESELECTED;
    }

    hr_cell contents = hr_pos_cell(pos, cell);

    if (session->selected >= 0) {
        int dir = hrg_sweep_dir_at(session, at, dx, dy);

        if (dir >= 0) {
            int from = session->selected;

            *move = hr_sweep(board->q[from], board->r[from], (hr_dir)dir);
            return HRG_CLICK_MOVE;
        }
        if (cell != session->selected && contents == own_piece(session)) {
            session->selected = cell;
            return HRG_CLICK_SELECTED;
        }
        session->selected = -1;
        return HRG_CLICK_DESELECTED;
    }

    if (contents == HR_EMPTY) {
        if (hr_in_hand(&session->game, hr_to_move(&session->game)) <= 0)
            return HRG_CLICK_NO_PIECES;
        *move = hr_place(at.q, at.r);
        return HRG_CLICK_MOVE;
    }
    if (contents == own_piece(session)) {
        session->selected = cell;
        return HRG_CLICK_SELECTED;
    }
    return HRG_CLICK_IGNORED;
}

bool hrg_deselect(hrg_session *session)
{
    bool had = session->selected >= 0;

    session->selected = -1;
    return had;
}
