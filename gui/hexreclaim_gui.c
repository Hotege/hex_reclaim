/**
 * @file hexreclaim_gui.c
 * @brief Windows desktop front end for hex_reclaim, written against the Win32
 * API alone.
 *
 * Two modes: a person against the computer, with a choice of who moves first,
 * and two people at one screen. The computer searches with the Monte Carlo
 * tree search of the library, on threads of its own, so that the window stays
 * responsive; the time it may think per move is set when a game starts.
 *
 * The program is built as a GUI program (`-mwindows`, or `/SUBSYSTEM:WINDOWS`)
 * and needs Windows Vista or later. The source file must be read as UTF-8; with
 * Microsoft's compiler, pass `/utf-8`.
 *
 * Everything that is not drawing or event handling is in hrgui_core.c.
 */
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#ifndef WINVER
#define WINVER 0x0601
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <windowsx.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#include "hexreclaim_mcts.h"
#include "hexreclaim_parallel.h"
#include "hrgui_core.h"

/* ------------------------------------------------------------------------ */
/* Constants                                                                */
/* ------------------------------------------------------------------------ */

/** @brief Name of the window class. */
#define WINDOW_CLASS L"HexReclaimWindow"

/** @name Menu commands
 * @{ */
#define IDM_NEW 101
#define IDM_RESTART 102
#define IDM_UNDO 103
#define IDM_EXIT 104
#define IDM_COORDS 111
#define IDM_HINTS 112
#define IDM_RULES 121
#define IDM_ABOUT 122
/** @} */

/** @name Controls of the new-game dialog
 * @{ */
#define IDC_MODE_VS 201
#define IDC_MODE_TWO 202
#define IDC_FIRST_HUMAN 211
#define IDC_FIRST_COMPUTER 212
#define IDC_FIRST_RANDOM 213
#define IDC_RADIUS 221
#define IDC_PIECES 222
#define IDC_THINK 231
/** @} */

/** @brief Message that tells the window that a search is done; `wParam` is the
    generation of the search. */
#define WM_APP_AI_DONE (WM_APP + 1)

/** @brief Id of the timer that refreshes the status while the computer thinks. */
#define TIMER_AI 1

/** @brief Nodes of the computer's search tree (32 MiB). */
#define AI_NODES (1u << 21)

/** @brief Entries of its transposition table (8 MiB). */
#define AI_ENTRIES (AI_NODES / 4)

/** @brief Aim for the time of one batch of search iterations, in milliseconds.
    The search can be cancelled between batches. */
#define AI_BATCH_MS 25.0

/** @brief Most threads that the computer uses for one search. */
#define AI_MAX_THREADS 8

/** @brief Colors of the sides, indexed by player: the strong tone, for pieces
    and borders, and the light one, for claimed cells. */
static const COLORREF DARK[2] = {RGB(37, 99, 235), RGB(220, 70, 50)};
static const COLORREF LIGHT[2] = {RGB(150, 190, 250), RGB(247, 168, 152)};

/** @brief Other colors. */
#define COL_BACKGROUND RGB(246, 244, 239)
#define COL_EMPTY RGB(232, 229, 220)
#define COL_EDGE RGB(176, 170, 156)
#define COL_TEXT RGB(40, 40, 46)
#define COL_MUTED RGB(110, 108, 100)
#define COL_GOLD RGB(232, 168, 24)

/** @brief Names of the sides, indexed by player. */
static const wchar_t *const SIDE_NAME[2] = {L"蓝方", L"红方"};

/** @brief Names of the directions, indexed by ::hr_dir. */
static const wchar_t *const DIR_NAME[HR_DIR_COUNT] = {
    L"东", L"东北", L"西北", L"西", L"西南", L"东南"};

/** @brief Thinking times that the new-game dialog offers, in milliseconds. */
static const unsigned THINK_MS[] = {500, 1000, 2000, 5000, 10000, 30000};

/** @brief Their names in the dialog. */
static const wchar_t *const THINK_NAME[] = {
    L"0.5 秒（快速）", L"1 秒", L"2 秒", L"5 秒", L"10 秒", L"30 秒（较强）"};

/** @brief Number of thinking times. */
#define THINK_COUNT ((int)(sizeof THINK_MS / sizeof THINK_MS[0]))

/** @brief Index of the thinking time that is chosen by default. */
#define THINK_DEFAULT 2

/* ------------------------------------------------------------------------ */
/* State                                                                    */
/* ------------------------------------------------------------------------ */

/** @brief Result of a search of the computer. */
typedef struct {
    hr_action action;   /**< The chosen move. */
    uint32_t visits;    /**< Iterations that started with it. */
    uint32_t wins;      /**< Those won by the computer. */
    uint32_t iterations;/**< Iterations of the whole search. */
    hr_player proven;   /**< Proven winner, or ::HR_NOBODY. */
    bool searched;      /**< `false` if the move was drawn at random because
                             the search could not run. A search that found
                             the position proven at once counts as run. */
} ai_result;

/** @brief The computer's search and the thread that runs it. */
typedef struct {
    HANDLE thread;             /**< Search thread, or NULL. */
    volatile LONG cancel;      /**< Set to make the thread return early. */
    volatile LONG progress;    /**< Iterations run so far. */
    LONG generation;           /**< Number of the current search; messages of
                                    others are stale. Used by the UI thread. */
    LONG job_generation;       /**< The number that the thread reports. */
    const hr_board *board;     /**< Board of the game, read only. */
    hr_pos pos;                /**< Position to search. */
    uint64_t seed;             /**< Seed of the search. */
    unsigned think_ms;         /**< Thinking time. */
    unsigned threads;          /**< Threads that share the tree. */
    double started;            /**< Start time, in ms of the performance counter. */
    HWND hwnd;                 /**< Window to report to. */
    ai_result result;          /**< Written by the thread before it reports. */
    hr_mcts_node *nodes;       /**< Node array, allocated on first use. */
    hr_mcts_entry *table;      /**< Transposition table, allocated with it. */
    hr_mcts search;            /**< The search. */
} ai_state;

static HINSTANCE g_inst;          /**< Instance of the program. */
static HWND g_hwnd;               /**< Main window. */
static HMENU g_menu;              /**< Its menu. */
static HACCEL g_accel;            /**< Keyboard shortcuts. */
static int g_dpi = 96;            /**< Dots per inch of the window. */
static hrg_session g_session;     /**< The game. */
static hrg_settings g_settings = {3, 4, HRG_VS_COMPUTER, HR_P0, 2000};
static int g_first = 0;           /**< Dialog choice: 0 person, 1 computer, 2 random. */
static int g_think_index = THINK_DEFAULT; /**< Dialog choice of thinking time. */
static hrg_layout g_layout;       /**< Where the board is drawn. */
static RECT g_footer;             /**< Area of the status lines. */
static HFONT g_font_ui;           /**< Normal text. */
static HFONT g_font_bold;         /**< Bold text. */
static HFONT g_font_cell;         /**< Numbers and coordinates on the board. */
static bool g_show_coords;        /**< Draw coordinates in the cells. */
static bool g_show_hints = true;  /**< Draw the rays of the chosen piece. */
static bool g_hover_valid;        /**< The mouse is over the board. */
static hr_coord g_hover;          /**< Cell under the mouse. */
static int g_hover_dir = -1;      /**< Sweep that a click would make, or -1. */
static bool g_tracking;           /**< Mouse leaving is being tracked. */
static wchar_t g_note[320];       /**< Description of the last move. */
static wchar_t g_hint[160];       /**< Short-lived message, or empty. */
static ai_state g_ai;             /**< The computer. */

/* ------------------------------------------------------------------------ */
/* Helpers                                                                  */
/* ------------------------------------------------------------------------ */

/**
 * @brief Scales a length from 96 dpi to the dpi of the window.
 *
 * @param v Length at 96 dpi.
 * @return The length in pixels.
 */
static int S(int v)
{
    return MulDiv(v, g_dpi, 96);
}

/**
 * @brief Formats text into a wide buffer, always terminated.
 *
 * @param buf    Buffer.
 * @param n      Size of the buffer in characters.
 * @param format Format string; `%ls` takes wide strings.
 */
static void format(wchar_t *buf, size_t n, const wchar_t *format, ...)
{
    va_list ap;

    va_start(ap, format);
    _vsnwprintf(buf, n, format, ap);
    va_end(ap);
    buf[n - 1] = L'\0';
}

/**
 * @brief Mixes two colors.
 *
 * @param a   The color for 0.
 * @param b   The color for 100.
 * @param pct Percentage of @p b.
 * @return The mix.
 */
static COLORREF blend(COLORREF a, COLORREF b, int pct)
{
    int r = (GetRValue(a) * (100 - pct) + GetRValue(b) * pct) / 100;
    int g = (GetGValue(a) * (100 - pct) + GetGValue(b) * pct) / 100;
    int bl = (GetBValue(a) * (100 - pct) + GetBValue(b) * pct) / 100;

    return RGB(r, g, bl);
}

/**
 * @brief Reads the performance counter.
 *
 * @return Milliseconds since an arbitrary start.
 */
static double now_ms(void)
{
    static double scale = 0.0;
    LARGE_INTEGER c;

    if (scale == 0.0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        scale = 1000.0 / (double)f.QuadPart;
    }
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * scale;
}

/**
 * @brief Makes the process aware of the dpi of its monitors, as far as the
 * system allows.
 *
 * A manifest does the same; this covers builds without one.
 */
static void set_dpi_awareness(void)
{
    HMODULE user = GetModuleHandleW(L"user32.dll");
    union {
        FARPROC proc;
        BOOL (WINAPI *context)(HANDLE);
        BOOL (WINAPI *plain)(void);
    } f;

    if (user == NULL)
        return;
    f.proc = GetProcAddress(user, "SetProcessDpiAwarenessContext");
    if (f.proc != NULL && f.context((HANDLE)(INT_PTR)-4)) /* per monitor v2 */
        return;
    f.proc = GetProcAddress(user, "SetProcessDPIAware");
    if (f.proc != NULL)
        f.plain();
}

/**
 * @brief Gets the dpi of a window.
 *
 * @param hwnd The window.
 * @return Dots per inch.
 */
static int window_dpi(HWND hwnd)
{
    HMODULE user = GetModuleHandleW(L"user32.dll");
    union {
        FARPROC proc;
        UINT (WINAPI *get)(HWND);
    } f;

    f.proc = user ? GetProcAddress(user, "GetDpiForWindow") : NULL;
    if (f.proc != NULL) {
        UINT dpi = f.get(hwnd);
        if (dpi != 0)
            return (int)dpi;
    }
    HDC dc = GetDC(NULL);
    int dpi = dc ? GetDeviceCaps(dc, LOGPIXELSX) : 96;
    if (dc)
        ReleaseDC(NULL, dc);
    return dpi > 0 ? dpi : 96;
}

/**
 * @brief Describes who plays a side.
 *
 * @param[out] buf Buffer.
 * @param n        Size of the buffer in characters.
 * @param p        Player, 0 or 1.
 */
static void side_label(wchar_t *buf, size_t n, int p)
{
    const wchar_t *who;

    if (g_session.settings.mode == HRG_VS_COMPUTER)
        who = hrg_is_computer(&g_session, (hr_player)p) ? L"电脑" : L"你";
    else
        who = p == 0 ? L"玩家一" : L"玩家二";
    format(buf, n, L"%ls（%ls）", SIDE_NAME[p], who);
}

/* ------------------------------------------------------------------------ */
/* The computer                                                             */
/* ------------------------------------------------------------------------ */

/**
 * @brief Chooses how many threads the computer searches with.
 *
 * @return One less than the number of processors from 3 on, so that the rest of
 *         the system stays responsive; at most ::AI_MAX_THREADS.
 */
static unsigned ai_thread_count(void)
{
    SYSTEM_INFO si;
    unsigned n;

    GetSystemInfo(&si);
    n = si.dwNumberOfProcessors;
    if (n > 2)
        n--;
    if (n > AI_MAX_THREADS)
        n = AI_MAX_THREADS;
    return n < 1 ? 1 : n;
}

/**
 * @brief Picks a legal move at random, for when no search is possible.
 *
 * @param board The board.
 * @param pos   The position, with a game in progress.
 * @param seed  Seed of the choice.
 * @return The action.
 */
static hr_action ai_random_action(const hr_board *board, const hr_pos *pos,
                                  uint64_t seed)
{
    hr_rng rng;
    hr_action action = 0;

    hr_rng_seed(&rng, seed);
    hr_pos_random_action(board, pos, &rng, &action);
    return action;
}

/**
 * @brief The thread of a search: runs batches of iterations until the time is
 * up, the position is solved or the search is cancelled.
 *
 * @param param The ::ai_state.
 * @return 0.
 */
static DWORD WINAPI ai_main(LPVOID param)
{
    ai_state *ai = (ai_state *)param;
    ai_result *res = &ai->result;
    hr_mcts *search = &ai->search;
    uint32_t batch = 64;
    double deadline = ai->started + ai->think_ms;

    memset(res, 0, sizeof *res);
    res->proven = HR_NOBODY;

    hr_status status = hr_mcts_init(search, ai->board, &ai->pos, ai->nodes,
                                    AI_NODES, ai->seed);
    if (status == HR_OK)
        status = hr_mcts_set_table(search, ai->table, AI_ENTRIES);
    if (status != HR_OK) {
        res->action = ai_random_action(ai->board, &ai->pos, ai->seed);
        goto done;
    }

    do {
        double t0 = now_ms();

        if (ai->threads > 1)
            hr_parallel_tree_run(search, ai->threads, batch);
        else
            hr_mcts_run(search, batch);
        ai->progress = (LONG)hr_mcts_iterations(search);

        if (hr_mcts_proven(search) != HR_NOBODY)
            break;
        double took = now_ms() - t0;
        if (took < AI_BATCH_MS / 2 && batch < (1u << 22))
            batch *= 2;
        else if (took > AI_BATCH_MS * 2 && batch > 16)
            batch /= 2;
    } while (!ai->cancel && now_ms() < deadline);

    hr_mcts_move best = hr_mcts_best(search);
    res->action = best.action;
    res->visits = best.visits;
    res->wins = best.wins;
    res->iterations = hr_mcts_iterations(search);
    res->proven = hr_mcts_proven(search);
    /* A position whose winner is already certain is proven without a single
       iteration: the move is valid although it has no visits. */
    res->searched = true;

done:
    if (!ai->cancel)
        PostMessageW(ai->hwnd, WM_APP_AI_DONE, (WPARAM)ai->job_generation, 0);
    return 0;
}

/**
 * @brief Stops the search, if one runs, and waits for its thread.
 *
 * Results that it has already reported are made stale.
 */
static void ai_stop(void)
{
    if (g_ai.thread != NULL) {
        InterlockedExchange(&g_ai.cancel, 1);
        WaitForSingleObject(g_ai.thread, INFINITE);
        CloseHandle(g_ai.thread);
        g_ai.thread = NULL;
    }
    g_ai.generation++;
    if (g_hwnd != NULL)
        KillTimer(g_hwnd, TIMER_AI);
}

/**
 * @brief Starts a search for the player to move.
 *
 * It reports with ::WM_APP_AI_DONE. Memory for the tree is allocated the first
 * time; if that or the thread fails, a random move is made instead.
 */
static void ai_start(void)
{
    ai_stop();

    if (g_ai.nodes == NULL) {
        g_ai.nodes = (hr_mcts_node *)VirtualAlloc(
            NULL, (SIZE_T)AI_NODES * sizeof *g_ai.nodes,
            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        g_ai.table = (hr_mcts_entry *)VirtualAlloc(
            NULL, (SIZE_T)AI_ENTRIES * sizeof *g_ai.table,
            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    }

    g_ai.job_generation = g_ai.generation;
    g_ai.cancel = 0;
    g_ai.progress = 0;
    g_ai.hwnd = g_hwnd;
    g_ai.board = hr_game_board(&g_session.game);
    g_ai.pos = *hr_game_position(&g_session.game);
    g_ai.seed = ((uint64_t)GetTickCount64() << 20) ^ (uint64_t)now_ms() ^
                ((uint64_t)hr_ply(&g_session.game) << 8);
    g_ai.think_ms = g_session.settings.think_ms;
    g_ai.threads = ai_thread_count();
    g_ai.started = now_ms();

    if (g_ai.nodes != NULL && g_ai.table != NULL)
        g_ai.thread = CreateThread(NULL, 8u << 20, ai_main, &g_ai,
                                   STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (g_ai.thread == NULL) {
        memset(&g_ai.result, 0, sizeof g_ai.result);
        g_ai.result.proven = HR_NOBODY;
        g_ai.result.action = ai_random_action(g_ai.board, &g_ai.pos, g_ai.seed);
        PostMessageW(g_hwnd, WM_APP_AI_DONE, (WPARAM)g_ai.job_generation, 0);
    } else {
        SetTimer(g_hwnd, TIMER_AI, 100, NULL);
    }
}

/* ------------------------------------------------------------------------ */
/* Layout and fonts                                                         */
/* ------------------------------------------------------------------------ */

/** @brief Height of the area with the two player cards, at 96 dpi. */
#define HEADER_HEIGHT 76

/** @brief Height of the status lines, at 96 dpi. */
#define FOOTER_HEIGHT 54

/**
 * @brief Makes the fonts for the current dpi and cell size.
 *
 * @param cell_size Size of the cells in pixels.
 */
static void make_fonts(double cell_size)
{
    int cell_px = (int)(cell_size * 0.42);

    if (cell_px < S(9))
        cell_px = S(9);
    if (g_font_ui) DeleteObject(g_font_ui);
    if (g_font_bold) DeleteObject(g_font_bold);
    if (g_font_cell) DeleteObject(g_font_cell);
    g_font_ui = CreateFontW(-S(15), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                            CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                            DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    g_font_bold = CreateFontW(-S(16), 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                              DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE,
                              L"Microsoft YaHei UI");
    g_font_cell = CreateFontW(-cell_px, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE,
                              FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                              CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                              DEFAULT_PITCH | FF_DONTCARE,
                              L"Microsoft YaHei UI");
}

/** @brief Recomputes the layout of the board and the areas around it. */
static void update_layout(void)
{
    RECT rc;
    int pad = S(10);

    GetClientRect(g_hwnd, &rc);
    g_footer.left = 0;
    g_footer.right = rc.right;
    g_footer.bottom = rc.bottom;
    g_footer.top = rc.bottom - S(FOOTER_HEIGHT);

    hrg_layout_fit(&g_layout, hr_radius(&g_session.game), pad,
                   S(HEADER_HEIGHT) + pad, rc.right - 2 * pad,
                   g_footer.top - S(HEADER_HEIGHT) - 2 * pad);
    make_fonts(g_layout.size);
}

/** @brief Sets the title of the window to describe the game. */
static void update_title(void)
{
    wchar_t title[160];
    const hrg_settings *s = &g_session.settings;

    format(title, 160, L"hex_reclaim — %ls · 半径 %d · 每方 %d 子",
           s->mode == HRG_VS_COMPUTER ? L"人机对弈" : L"双人对弈", s->radius,
           s->pieces);
    SetWindowTextW(g_hwnd, title);
}

/** @brief Enables or disables the menu items that depend on the game. */
static void refresh_menu(void)
{
    UINT undo = hrg_undo_target(&g_session) >= 0 ? MF_ENABLED : MF_GRAYED;

    EnableMenuItem(g_menu, IDM_UNDO, MF_BYCOMMAND | undo);
    CheckMenuItem(g_menu, IDM_COORDS,
                  MF_BYCOMMAND | (g_show_coords ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(g_menu, IDM_HINTS,
                  MF_BYCOMMAND | (g_show_hints ? MF_CHECKED : MF_UNCHECKED));
}

/* ------------------------------------------------------------------------ */
/* Text of the status lines                                                 */
/* ------------------------------------------------------------------------ */

/**
 * @brief Counts the cells the last move changed.
 *
 * @return The number; for a sweep, the cells it claimed.
 */
static int last_changed_count(void)
{
    int count = 0;

    for (int i = 0; i < hr_cell_count(&g_session.game); i++)
        count += hrg_changed_by_last_move(&g_session, i);
    return count;
}

/**
 * @brief Writes the description of the last move into ::g_note.
 *
 * @param with_estimate Add what the search of the computer found out; only
 *                      valid right after one.
 */
static void make_note(bool with_estimate)
{
    hr_move m;
    int ply = hr_ply(&g_session.game);
    wchar_t who[64], text[200];

    if (ply == 0 || hr_history_move(&g_session.game, ply - 1, &m) != HR_OK) {
        g_note[0] = L'\0';
        return;
    }
    side_label(who, 64, (ply - 1) & 1);
    if (m.type == HR_PLACE)
        format(text, 200, L"%ls 落子 (%d, %d)", who, m.at.q, m.at.r);
    else
        format(text, 200, L"%ls 从 (%d, %d) 向%ls扫掠，占 %d 格", who, m.at.q,
               m.at.r, DIR_NAME[m.dir], last_changed_count());

    if (with_estimate) {
        const ai_result *r = &g_ai.result;
        int me = (ply - 1) & 1;
        wchar_t extra[96] = L"";

        if (r->proven == (hr_player)me)
            format(extra, 96, L"　判断：必胜");
        else if (r->proven != HR_NOBODY)
            format(extra, 96, L"　判断：已处劣势");
        else if (r->searched && r->visits > 0)
            format(extra, 96, L"　胜率估计 %d%%　模拟 %u 次",
                   (int)(100.0 * r->wins / r->visits), (unsigned)r->iterations);
        format(g_note, 320, L"%ls%ls", text, extra);
    } else {
        format(g_note, 320, L"%ls", text);
    }
}

/**
 * @brief Writes the two status lines.
 *
 * @param[out] top    Receives the line about the game so far.
 * @param[out] bottom Receives the line that says what to do.
 * @param n           Size of the buffers in characters.
 */
static void make_status(wchar_t *top, wchar_t *bottom, size_t n)
{
    const hr_game *g = &g_session.game;
    const hr_pos *pos = hr_game_position(g);
    hr_player mover = hr_to_move(g);
    wchar_t who[64];

    top[0] = L'\0';
    if (g_note[0] != L'\0')
        format(top, n, L"上一步：%ls", g_note);

    if (hr_is_over(g)) {
        hr_player w = hr_winner(g);
        side_label(who, 64, (int)w);
        format(bottom, n, L"对局结束：%ls获胜，%d : %d。按 Ctrl+N 开始新对局。",
               who, hr_score(g, HR_P0), hr_score(g, HR_P1));
        return;
    }

    hr_player decided = hr_pos_decided(pos);
    if (decided != HR_NOBODY) {
        wchar_t tail[200];
        side_label(who, 64, (int)decided);
        format(tail, 200, L"　%ls已锁定过半格数，胜局已定", who);
        wcsncat(top, tail, n - wcslen(top) - 1);
    }

    side_label(who, 64, (int)mover);
    if (hrg_computer_to_move(&g_session)) {
        double left = g_ai.think_ms - (now_ms() - g_ai.started);
        int tenths = left > 0 ? (int)(left / 100.0) : 0;
        format(bottom, n, L"%ls思考中…… 已模拟 %ld 次，最多还需 %d.%d 秒", who,
               (long)g_ai.progress, tenths / 10, tenths % 10);
    } else if (g_hint[0] != L'\0') {
        format(bottom, n, L"%ls", g_hint);
    } else if (g_session.selected >= 0) {
        format(bottom, n,
               L"轮到 %ls：点击射线上的格子或数字圆点扫掠，右键 / Esc 取消选择",
               who);
    } else {
        format(bottom, n,
               L"轮到 %ls：点击空格落子，或点击己方棋子后选择方向扫掠", who);
    }
}

/* ------------------------------------------------------------------------ */
/* Painting                                                                 */
/* ------------------------------------------------------------------------ */

/**
 * @brief Draws a polygon with a fill and an outline.
 *
 * @param dc    Device context.
 * @param pts   Corners.
 * @param count Number of corners.
 * @param fill  Fill color.
 * @param line  Outline color.
 * @param width Outline width in pixels.
 */
static void draw_poly(HDC dc, const POINT *pts, int count, COLORREF fill,
                      COLORREF line, int width)
{
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, width, line);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);

    Polygon(dc, pts, count);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}

/**
 * @brief Draws a hexagon.
 *
 * @param dc    Device context.
 * @param cx    Pixel x of the center.
 * @param cy    Pixel y of the center.
 * @param size  Circumradius.
 * @param fill  Fill color, or ::CLR_INVALID for none.
 * @param line  Outline color.
 * @param width Outline width in pixels.
 */
static void draw_hex(HDC dc, double cx, double cy, double size, COLORREF fill,
                     COLORREF line, int width)
{
    double xs[6], ys[6];
    POINT pts[6];

    hrg_hex_corners(cx, cy, size, xs, ys);
    for (int i = 0; i < 6; i++) {
        pts[i].x = (LONG)(xs[i] + 0.5);
        pts[i].y = (LONG)(ys[i] + 0.5);
    }
    if (fill == CLR_INVALID) {
        HPEN pen = CreatePen(PS_SOLID, width, line);
        HGDIOBJ old_pen = SelectObject(dc, pen);
        HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Polygon(dc, pts, 6);
        SelectObject(dc, old_brush);
        SelectObject(dc, old_pen);
        DeleteObject(pen);
    } else {
        draw_poly(dc, pts, 6, fill, line, width);
    }
}

/**
 * @brief Draws a circle.
 *
 * @param dc     Device context.
 * @param cx     Pixel x of the center.
 * @param cy     Pixel y of the center.
 * @param radius Radius in pixels.
 * @param fill   Fill color, or ::CLR_INVALID for none.
 * @param line   Outline color.
 * @param width  Outline width in pixels.
 */
static void draw_disc(HDC dc, double cx, double cy, double radius,
                      COLORREF fill, COLORREF line, int width)
{
    HBRUSH brush = fill == CLR_INVALID ? (HBRUSH)GetStockObject(NULL_BRUSH)
                                       : CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, width, line);
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);

    Ellipse(dc, (int)(cx - radius + 0.5), (int)(cy - radius + 0.5),
            (int)(cx + radius + 0.5), (int)(cy + radius + 0.5));
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    if (fill != CLR_INVALID)
        DeleteObject(brush);
    DeleteObject(pen);
}

/**
 * @brief Draws text centered on a point.
 *
 * @param dc    Device context.
 * @param cx    Pixel x of the center.
 * @param cy    Pixel y of the center.
 * @param text  The text.
 * @param color Its color.
 */
static void draw_centered(HDC dc, double cx, double cy, const wchar_t *text,
                          COLORREF color)
{
    RECT rc = {(LONG)cx - 100, (LONG)cy - 50, (LONG)cx + 100, (LONG)cy + 50};

    SetTextColor(dc, color);
    DrawTextW(dc, text, -1, &rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/**
 * @brief Draws one of the two cards that show a player's figures.
 *
 * @param dc Device context.
 * @param rc Area of the card.
 * @param p  Player, 0 or 1.
 */
static void draw_card(HDC dc, RECT rc, int p)
{
    const hr_game *g = &g_session.game;
    bool turn = hr_to_move(g) == (hr_player)p;
    HBRUSH brush = CreateSolidBrush(
        turn ? blend(RGB(255, 255, 255), LIGHT[p], 30) : RGB(255, 255, 255));
    HPEN pen = CreatePen(PS_SOLID, turn ? S(3) : 1,
                         turn ? DARK[p] : RGB(208, 203, 192));
    HGDIOBJ old_brush = SelectObject(dc, brush);
    HGDIOBJ old_pen = SelectObject(dc, pen);
    wchar_t line1[96], line2[96], who[64];
    RECT text = rc;

    RoundRect(dc, rc.left, rc.top, rc.right, rc.bottom, S(12), S(12));
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);

    int mid = (rc.top + rc.bottom) / 2;
    draw_disc(dc, rc.left + S(24), mid, S(11), DARK[p], RGB(255, 255, 255), 2);

    side_label(who, 64, p);
    format(line1, 96, L"%ls%ls", who, p == 0 ? L" · 先手" : L" · 后手");
    format(line2, 96, L"已得 %d 格　手中 %d　盘上 %d", hr_score(g, (hr_player)p),
           hr_in_hand(g, (hr_player)p), hr_pieces_on_board(g, (hr_player)p));

    SetBkMode(dc, TRANSPARENT);
    text.left = rc.left + S(44);
    text.top = rc.top + S(8);
    text.bottom = mid;
    SelectObject(dc, g_font_bold);
    SetTextColor(dc, COL_TEXT);
    DrawTextW(dc, line1, -1, &text,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
    text.top = mid;
    text.bottom = rc.bottom - S(6);
    SelectObject(dc, g_font_ui);
    SetTextColor(dc, COL_MUTED);
    DrawTextW(dc, line2, -1, &text,
              DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX |
                  DT_END_ELLIPSIS);
}

/**
 * @brief Draws the board with the pieces, claims and highlights.
 *
 * @param dc Device context.
 */
static void draw_board(HDC dc)
{
    const hr_game *g = &g_session.game;
    const hr_board *b = hr_game_board(g);
    const hr_pos *pos = hr_game_position(g);
    int cells = b->cells;
    double size = g_layout.size;
    hr_player mover = hr_to_move(g);
    int me = mover == HR_P1 ? 1 : 0;
    int sel = g_session.selected;
    int ray_dir[HR_MAX_CELLS];
    int ray_len[HR_DIR_COUNT];
    int edge = size > 24 ? 2 : 1;

    for (int i = 0; i < cells; i++)
        ray_dir[i] = -1;
    if (sel >= 0) {
        for (int d = 0; d < HR_DIR_COUNT; d++) {
            hr_coord c = {b->q[sel], b->r[sel]};

            ray_len[d] = hr_pos_ray_length(b, pos, sel, (hr_dir)d);
            for (int k = 1; k <= ray_len[d]; k++) {
                c = hr_step(c, (hr_dir)d);
                ray_dir[hr_board_index(b, c)] = d;
            }
        }
    }

    /* Cells. */
    for (int i = 0; i < cells; i++) {
        hr_coord at = {b->q[i], b->r[i]};
        hr_cell contents = hr_pos_cell(pos, i);
        COLORREF fill = COL_EMPTY, line = COL_EDGE;
        double cx, cy;

        hrg_cell_center(&g_layout, at, &cx, &cy);
        if (contents == HR_CLAIMED_P0 || contents == HR_CLAIMED_P1) {
            int p = contents == HR_CLAIMED_P1;
            fill = LIGHT[p];
            line = blend(LIGHT[p], DARK[p], 35);
        } else if (contents == HR_PIECE_P0 || contents == HR_PIECE_P1) {
            int p = contents == HR_PIECE_P1;
            fill = blend(COL_EMPTY, LIGHT[p], 55);
            line = blend(COL_EDGE, DARK[p], 40);
        } else if (ray_dir[i] >= 0) {
            if (ray_dir[i] == g_hover_dir) {
                fill = blend(COL_EMPTY, LIGHT[me], 90);
                line = DARK[me];
            } else if (g_show_hints) {
                fill = blend(COL_EMPTY, LIGHT[me], 35);
                line = blend(COL_EDGE, DARK[me], 40);
            }
        }
        draw_hex(dc, cx, cy, size * 0.96, fill, line, edge);
    }

    /* Highlight of what the last move changed. */
    for (int i = 0; i < cells; i++) {
        if (!hrg_changed_by_last_move(&g_session, i))
            continue;
        double cx, cy;
        hr_coord at = {b->q[i], b->r[i]};

        hrg_cell_center(&g_layout, at, &cx, &cy);
        draw_hex(dc, cx, cy, size * 0.80, CLR_INVALID, COL_GOLD,
                 size > 24 ? 2 : 1);
    }

    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_font_cell);

    /* Pieces and, if asked, coordinates. */
    for (int i = 0; i < cells; i++) {
        hr_coord at = {b->q[i], b->r[i]};
        hr_cell contents = hr_pos_cell(pos, i);
        double cx, cy;

        hrg_cell_center(&g_layout, at, &cx, &cy);
        if (contents == HR_PIECE_P0 || contents == HR_PIECE_P1) {
            int p = contents == HR_PIECE_P1;
            draw_disc(dc, cx, cy, size * 0.52, DARK[p], RGB(255, 255, 255),
                      size > 24 ? 3 : 2);
        }
        if (g_show_coords) {
            wchar_t text[24];
            format(text, 24, L"%d,%d", at.q, at.r);
            draw_centered(dc, cx, cy + size * 0.62, text, COL_MUTED);
        }
    }

    /* Ghost of the piece a click would place. */
    if (g_hover_valid && sel < 0 && hrg_human_to_move(&g_session)) {
        int i = hr_board_index(b, g_hover);

        if (i >= 0 && hr_pos_cell(pos, i) == HR_EMPTY &&
            hr_in_hand(g, mover) > 0) {
            double cx, cy;
            hrg_cell_center(&g_layout, g_hover, &cx, &cy);
            draw_disc(dc, cx, cy, size * 0.45, blend(COL_EMPTY, LIGHT[me], 80),
                      DARK[me], size > 24 ? 2 : 1);
        }
    }

    /* The chosen piece, and the markers of its sweeps. */
    if (sel >= 0) {
        hr_coord from = {b->q[sel], b->r[sel]};
        double fx, fy;

        hrg_cell_center(&g_layout, from, &fx, &fy);
        draw_disc(dc, fx, fy, size * 0.72, CLR_INVALID, COL_GOLD,
                  size > 24 ? 4 : 2);

        for (int d = 0; d < HR_DIR_COUNT; d++) {
            bool hot = d == g_hover_dir;
            wchar_t text[16];

            format(text, 16, L"%d", ray_len[d] + 1);
            if (ray_len[d] > 0) {
                hr_coord end = from;
                double ex, ey;

                for (int k = 0; k < ray_len[d]; k++)
                    end = hr_step(end, (hr_dir)d);
                hrg_cell_center(&g_layout, end, &ex, &ey);
                draw_disc(dc, ex, ey, size * (hot ? 0.40 : 0.34), DARK[me],
                          hot ? RGB(255, 255, 255) : LIGHT[me], hot ? 3 : 2);
                draw_centered(dc, ex, ey, text, RGB(255, 255, 255));
            } else {
                double ux, uy, mx, my;

                hrg_dir_vector((hr_dir)d, &ux, &uy);
                mx = fx + ux * size * HRG_MARKER_DIST;
                my = fy + uy * size * HRG_MARKER_DIST;
                draw_disc(dc, mx, my, size * HRG_MARKER_RADIUS,
                          hot ? LIGHT[me] : RGB(255, 255, 255), DARK[me], 2);
                draw_centered(dc, mx, my, text, DARK[me]);
            }
        }
    }
}

/**
 * @brief Draws the whole window.
 *
 * @param dc Device context, usually of a bitmap in memory.
 * @param rc Client area.
 */
static void paint_window(HDC dc, const RECT *rc)
{
    HBRUSH bg = CreateSolidBrush(COL_BACKGROUND);
    int pad = S(10);
    int card_w = (rc->right - 3 * pad) / 2;
    RECT card = {pad, pad / 2 + 2, pad + card_w, S(HEADER_HEIGHT) - pad / 2};
    wchar_t top[400], bottom[400];
    RECT line;

    FillRect(dc, rc, bg);
    DeleteObject(bg);

    draw_card(dc, card, 0);
    card.left = 2 * pad + card_w;
    card.right = card.left + card_w;
    draw_card(dc, card, 1);

    draw_board(dc);

    make_status(top, bottom, 400);
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, g_font_ui);
    line = g_footer;
    line.left = pad;
    line.right -= pad;
    line.top += S(6);
    line.bottom = line.top + S(20);
    SetTextColor(dc, COL_MUTED);
    DrawTextW(dc, top, -1, &line,
              DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    line.top = line.bottom;
    line.bottom = line.top + S(22);
    SelectObject(dc, g_font_bold);
    SetTextColor(dc, COL_TEXT);
    DrawTextW(dc, bottom, -1, &line,
              DT_LEFT | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
}

/**
 * @brief Paints the window without flicker, through a bitmap in memory.
 *
 * @param hwnd The window.
 */
static void on_paint(HWND hwnd)
{
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(hwnd, &ps);
    RECT rc;
    GetClientRect(hwnd, &rc);

    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
    HGDIOBJ old = SelectObject(mem, bmp);

    paint_window(mem, &rc);
    BitBlt(dc, 0, 0, rc.right, rc.bottom, mem, 0, 0, SRCCOPY);

    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(hwnd, &ps);
}

/* ------------------------------------------------------------------------ */
/* Dialogs                                                                  */
/* ------------------------------------------------------------------------ */

/** @brief A dialog template being written to memory. */
typedef struct {
    BYTE *cur; /**< Where the next byte goes. */
} tpl;

/** @brief Pads a template to a multiple of four bytes. */
static void tpl_align(tpl *t)
{
    t->cur = (BYTE *)(((ULONG_PTR)t->cur + 3u) & ~(ULONG_PTR)3u);
}

/** @brief Writes a 16-bit value. */
static void tpl_word(tpl *t, WORD v)
{
    memcpy(t->cur, &v, sizeof v);
    t->cur += sizeof v;
}

/** @brief Writes a 32-bit value. */
static void tpl_dword(tpl *t, DWORD v)
{
    memcpy(t->cur, &v, sizeof v);
    t->cur += sizeof v;
}

/** @brief Writes a wide string with its terminator. */
static void tpl_str(tpl *t, const wchar_t *s)
{
    size_t bytes = (wcslen(s) + 1) * sizeof(wchar_t);

    memcpy(t->cur, s, bytes);
    t->cur += bytes;
}

/**
 * @brief Starts a dialog template.
 *
 * @param t      The template.
 * @param[out] count Receives where the number of controls goes.
 * @param w      Width in dialog units.
 * @param h      Height in dialog units.
 * @param title  Title.
 */
static void tpl_begin(tpl *t, WORD **count, int w, int h, const wchar_t *title)
{
    tpl_dword(t, DS_MODALFRAME | DS_CENTER | DS_SETFONT | WS_POPUP |
                     WS_CAPTION | WS_SYSMENU);
    tpl_dword(t, 0);
    *count = (WORD *)t->cur;
    tpl_word(t, 0);
    tpl_word(t, 0);
    tpl_word(t, 0);
    tpl_word(t, (WORD)w);
    tpl_word(t, (WORD)h);
    tpl_word(t, 0); /* no menu */
    tpl_word(t, 0); /* default window class */
    tpl_str(t, title);
    tpl_word(t, 9);
    tpl_str(t, L"Microsoft YaHei UI");
}

/**
 * @brief Adds a control to a dialog template.
 *
 * @param t      The template.
 * @param count  Where the number of controls is kept.
 * @param cls    Class: 0x80 button, 0x81 edit, 0x82 static, 0x85 combo box.
 * @param style  Window style, without `WS_CHILD` and `WS_VISIBLE`.
 * @param ex     Extended style.
 * @param x      Left, in dialog units.
 * @param y      Top.
 * @param w      Width.
 * @param h      Height.
 * @param id     Control id.
 * @param text   Text.
 */
static void tpl_item(tpl *t, WORD *count, WORD cls, DWORD style, DWORD ex,
                     int x, int y, int w, int h, int id, const wchar_t *text)
{
    tpl_align(t);
    tpl_dword(t, style | WS_CHILD | WS_VISIBLE);
    tpl_dword(t, ex);
    tpl_word(t, (WORD)x);
    tpl_word(t, (WORD)y);
    tpl_word(t, (WORD)w);
    tpl_word(t, (WORD)h);
    tpl_word(t, (WORD)id);
    tpl_word(t, 0xFFFF);
    tpl_word(t, cls);
    tpl_str(t, text);
    tpl_word(t, 0);
    (*count)++;
}

/** @brief What the new-game dialog reads and writes. */
typedef struct {
    hrg_settings settings; /**< Settings; `human` is not used. */
    int first;             /**< 0 person first, 1 computer first, 2 random. */
    int think_index;       /**< Index into ::THINK_MS. */
} dialog_data;

/**
 * @brief Enables the controls that only matter against the computer.
 *
 * @param dlg The dialog.
 */
static void dialog_update_enabled(HWND dlg)
{
    BOOL vs = IsDlgButtonChecked(dlg, IDC_MODE_VS) == BST_CHECKED;

    EnableWindow(GetDlgItem(dlg, IDC_FIRST_HUMAN), vs);
    EnableWindow(GetDlgItem(dlg, IDC_FIRST_COMPUTER), vs);
    EnableWindow(GetDlgItem(dlg, IDC_FIRST_RANDOM), vs);
    EnableWindow(GetDlgItem(dlg, IDC_THINK), vs);
}

/** @brief Procedure of the new-game dialog. */
static INT_PTR CALLBACK new_game_proc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_INITDIALOG: {
        dialog_data *d = (dialog_data *)lp;

        SetWindowLongPtrW(dlg, GWLP_USERDATA, (LONG_PTR)d);
        CheckRadioButton(dlg, IDC_MODE_VS, IDC_MODE_TWO,
                         d->settings.mode == HRG_VS_COMPUTER ? IDC_MODE_VS
                                                             : IDC_MODE_TWO);
        CheckRadioButton(dlg, IDC_FIRST_HUMAN, IDC_FIRST_RANDOM,
                         IDC_FIRST_HUMAN + d->first);
        SetDlgItemInt(dlg, IDC_RADIUS, (UINT)d->settings.radius, FALSE);
        SetDlgItemInt(dlg, IDC_PIECES, (UINT)d->settings.pieces, FALSE);
        SendDlgItemMessageW(dlg, IDC_RADIUS, EM_LIMITTEXT, 2, 0);
        SendDlgItemMessageW(dlg, IDC_PIECES, EM_LIMITTEXT, 3, 0);
        for (int i = 0; i < THINK_COUNT; i++)
            SendDlgItemMessageW(dlg, IDC_THINK, CB_ADDSTRING, 0,
                                (LPARAM)THINK_NAME[i]);
        SendDlgItemMessageW(dlg, IDC_THINK, CB_SETCURSEL, d->think_index, 0);
        dialog_update_enabled(dlg);
        return TRUE;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_MODE_VS:
        case IDC_MODE_TWO:
            dialog_update_enabled(dlg);
            return TRUE;
        case IDOK: {
            dialog_data *d = (dialog_data *)GetWindowLongPtrW(dlg,
                                                             GWLP_USERDATA);
            BOOL ok1, ok2;
            UINT n = GetDlgItemInt(dlg, IDC_RADIUS, &ok1, FALSE);
            UINT m = GetDlgItemInt(dlg, IDC_PIECES, &ok2, FALSE);
            wchar_t text[120];

            if (!ok1 || n < 1 || n > HR_MAX_RADIUS) {
                format(text, 120, L"棋盘半径 n 须在 1 到 %d 之间。",
                       HR_MAX_RADIUS);
                MessageBoxW(dlg, text, L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dlg, IDC_RADIUS));
                return TRUE;
            }
            if (!ok2 || m < 1 || m > HR_MAX_PIECES) {
                format(text, 120, L"每方棋子数 m 须在 1 到 %d 之间。",
                       HR_MAX_PIECES);
                MessageBoxW(dlg, text, L"输入有误", MB_OK | MB_ICONWARNING);
                SetFocus(GetDlgItem(dlg, IDC_PIECES));
                return TRUE;
            }
            d->settings.radius = (int)n;
            d->settings.pieces = (int)m;
            d->settings.mode =
                IsDlgButtonChecked(dlg, IDC_MODE_VS) == BST_CHECKED
                    ? HRG_VS_COMPUTER
                    : HRG_TWO_PLAYERS;
            d->first = IsDlgButtonChecked(dlg, IDC_FIRST_COMPUTER) ==
                               BST_CHECKED ? 1
                       : IsDlgButtonChecked(dlg, IDC_FIRST_RANDOM) ==
                               BST_CHECKED ? 2
                                           : 0;
            int sel = (int)SendDlgItemMessageW(dlg, IDC_THINK, CB_GETCURSEL, 0,
                                               0);
            d->think_index = sel >= 0 && sel < THINK_COUNT ? sel
                                                           : THINK_DEFAULT;
            EndDialog(dlg, IDOK);
            return TRUE;
        }
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            return TRUE;
        }
        break;
    }
    return FALSE;
}

/**
 * @brief Shows the new-game dialog.
 *
 * @param[in,out] d Current choices in; the person's choices out.
 * @return `true` if the person accepted.
 */
static bool run_new_game_dialog(dialog_data *d)
{
    static DWORD memory[1024]; /* aligned for a dialog template */
    tpl t = {(BYTE *)memory};
    WORD *count;
    wchar_t radius_label[64], pieces_label[64];
    const DWORD radio = BS_AUTORADIOBUTTON | WS_TABSTOP;
    const DWORD first = WS_GROUP | BS_AUTORADIOBUTTON | WS_TABSTOP;

    format(radius_label, 64, L"棋盘半径 n（1–%d）", HR_MAX_RADIUS);
    format(pieces_label, 64, L"每方棋子数 m（1–%d）", HR_MAX_PIECES);

    tpl_begin(&t, &count, 236, 212, L"新对局");

    tpl_item(&t, count, 0x80, BS_GROUPBOX, 0, 8, 6, 220, 34, -1, L"对弈模式");
    tpl_item(&t, count, 0x80, first, 0, 18, 19, 90, 12, IDC_MODE_VS,
             L"人机对弈");
    tpl_item(&t, count, 0x80, radio, 0, 122, 19, 90, 12, IDC_MODE_TWO,
             L"双人对弈");

    tpl_item(&t, count, 0x80, BS_GROUPBOX, 0, 8, 44, 220, 34, -1,
             L"先手方（人机对弈）");
    tpl_item(&t, count, 0x80, first, 0, 18, 57, 64, 12, IDC_FIRST_HUMAN,
             L"玩家先手");
    tpl_item(&t, count, 0x80, radio, 0, 88, 57, 64, 12, IDC_FIRST_COMPUTER,
             L"电脑先手");
    tpl_item(&t, count, 0x80, radio, 0, 158, 57, 56, 12, IDC_FIRST_RANDOM,
             L"随机");

    tpl_item(&t, count, 0x80, BS_GROUPBOX, 0, 8, 82, 220, 56, -1,
             L"棋盘与棋子");
    tpl_item(&t, count, 0x82, SS_LEFT, 0, 18, 97, 130, 10, -1, radius_label);
    tpl_item(&t, count, 0x81, WS_TABSTOP | WS_GROUP | ES_NUMBER | ES_AUTOHSCROLL,
             WS_EX_CLIENTEDGE, 170, 94, 44, 14, IDC_RADIUS, L"");
    tpl_item(&t, count, 0x82, SS_LEFT, 0, 18, 117, 130, 10, -1, pieces_label);
    tpl_item(&t, count, 0x81, WS_TABSTOP | ES_NUMBER | ES_AUTOHSCROLL,
             WS_EX_CLIENTEDGE, 170, 114, 44, 14, IDC_PIECES, L"");

    tpl_item(&t, count, 0x80, BS_GROUPBOX, 0, 8, 142, 220, 34, -1,
             L"电脑每步思考时间（人机对弈）");
    tpl_item(&t, count, 0x85, WS_TABSTOP | WS_GROUP | WS_VSCROLL |
                                  CBS_DROPDOWNLIST,
             0, 18, 155, 120, 90, IDC_THINK, L"");

    tpl_item(&t, count, 0x80, WS_TABSTOP | WS_GROUP | BS_DEFPUSHBUTTON, 0, 118,
             188, 52, 16, IDOK, L"开始");
    tpl_item(&t, count, 0x80, WS_TABSTOP | BS_PUSHBUTTON, 0, 176, 188, 52, 16,
             IDCANCEL, L"取消");

    return DialogBoxIndirectParamW(g_inst, (LPCDLGTEMPLATEW)memory, g_hwnd,
                                   new_game_proc, (LPARAM)d) == IDOK;
}

/** @brief Shows the rules and the controls. */
static void show_rules(void)
{
    MessageBoxW(
        g_hwnd,
        L"棋盘是六边形网格。双方各有 m 个棋子，开始时都在手中，蓝方先走。\n"
        L"\n"
        L"每回合二选一：\n"
        L"  1. 落子：把手中一个棋子放到一个空格上。这一格最终归你。\n"
        L"  2. 扫掠：选一个己方盘上棋子，从六个方向中选一个滑出去，"
        L"直到碰到边界、已占领的格子或其他棋子，停在障碍前一格。"
        L"起点和扫过的格子归你，棋子回到手中。第一格就被挡住的方向也可以选，"
        L"此时只占起点。\n"
        L"\n"
        L"占领的格子永久归属，对双方都是障碍。棋盘上没有空格时立即结束，"
        L"仍压着棋子的格子归棋子的主人，占格多者获胜（总格数为奇数，没有平局）。\n"
        L"\n"
        L"操作：\n"
        L"  · 点击空格：落子。\n"
        L"  · 点击己方棋子：选中，显示六个方向的射线；点击射线上的格子"
        L"（或末端的数字圆点）即向该方向扫掠，数字是将占的格数。\n"
        L"  · 被挡住的方向，圆点画在棋子自身的格子里。\n"
        L"  · 右键或 Esc：取消选择。  Ctrl+Z：悔棋。  Ctrl+N：新对局。",
        L"游戏规则与操作", MB_OK | MB_ICONINFORMATION);
}

/** @brief Shows the about box. */
static void show_about(void)
{
    MessageBoxW(g_hwnd,
                L"hex_reclaim 桌面版（初始版本）\n"
                L"\n"
                L"棋局与规则：hexreclaim C 库\n"
                L"电脑：蒙特卡洛树搜索（UCT + 随机模拟），多线程共享搜索树。",
                L"关于", MB_OK | MB_ICONINFORMATION);
}

/* ------------------------------------------------------------------------ */
/* Game flow                                                                */
/* ------------------------------------------------------------------------ */

/** @brief Repaints the window. */
static void redraw(void)
{
    InvalidateRect(g_hwnd, NULL, FALSE);
}

/** @brief Tells the person that the game is over. */
static void report_game_over(void)
{
    const hr_game *g = &g_session.game;
    wchar_t who[64], text[200];

    side_label(who, 64, (int)hr_winner(g));
    format(text, 200, L"%ls获胜！\n\n最终比分　%ls %d : %d %ls", who,
           SIDE_NAME[0], hr_score(g, HR_P0), hr_score(g, HR_P1), SIDE_NAME[1]);
    redraw();
    UpdateWindow(g_hwnd);
    MessageBoxW(g_hwnd, text, L"对局结束", MB_OK | MB_ICONINFORMATION);
}

/** @brief Does what follows a move: refresh, end the game or start the
    computer. */
static void after_move(void)
{
    g_hint[0] = L'\0';
    g_hover_dir = -1;
    refresh_menu();
    redraw();
    if (hr_is_over(&g_session.game))
        report_game_over();
    else if (hrg_computer_to_move(&g_session))
        ai_start();
}

/**
 * @brief Starts a new game.
 *
 * @param settings Settings of the game; `human` must already be chosen.
 */
static void new_game(const hrg_settings *settings)
{
    ai_stop();
    if (hrg_start(&g_session, settings) != HR_OK) {
        MessageBoxW(g_hwnd, L"无法开始新对局：参数超出范围。", L"错误",
                    MB_OK | MB_ICONERROR);
        return;
    }
    g_settings = *settings;
    g_note[0] = L'\0';
    g_hint[0] = L'\0';
    g_hover_valid = false;
    g_hover_dir = -1;
    update_layout();
    update_title();
    refresh_menu();
    redraw();
    if (hrg_computer_to_move(&g_session))
        ai_start();
}

/** @brief Asks for settings and starts a game with them. */
static void new_game_with_dialog(void)
{
    dialog_data d;

    d.settings = g_settings;
    d.first = g_first;
    d.think_index = g_think_index;
    if (!run_new_game_dialog(&d))
        return;

    g_first = d.first;
    g_think_index = d.think_index;
    d.settings.think_ms = THINK_MS[d.think_index];
    if (d.first == 2)
        d.settings.human = (GetTickCount() & 8) ? HR_P1 : HR_P0;
    else
        d.settings.human = d.first == 1 ? HR_P1 : HR_P0;
    new_game(&d.settings);
}

/** @brief Starts a game with the settings of the last one, the person on the
    same side. */
static void restart_game(void)
{
    hrg_settings s = g_session.settings;

    new_game(&s);
}

/** @brief Takes back moves. */
static void undo_move(void)
{
    ai_stop();
    if (hrg_undo(&g_session)) {
        if (hr_ply(&g_session.game) > 0)
            make_note(false);
        else
            g_note[0] = L'\0';
        after_move();
    } else {
        refresh_menu();
    }
}

/**
 * @brief Plays the move the computer found.
 *
 * @param generation Number of the search that reported.
 */
static void on_ai_done(LONG generation)
{
    hr_move move;
    hr_status status;

    if (generation != g_ai.generation)
        return; /* a search that was cancelled or replaced */
    if (g_ai.thread != NULL) { /* none if the move was drawn without a search */
        WaitForSingleObject(g_ai.thread, INFINITE);
        CloseHandle(g_ai.thread);
        g_ai.thread = NULL;
    }
    KillTimer(g_hwnd, TIMER_AI);

    if (!hrg_computer_to_move(&g_session))
        return;
    move = hr_action_decode(hr_game_board(&g_session.game), g_ai.result.action);
    status = hrg_play(&g_session, move);
    if (status != HR_OK) {
        /* Should not happen: fall back to any legal move. */
        hr_move legal[1];

        if (hr_legal_moves(&g_session.game, legal, 1) > 0)
            status = hrg_play(&g_session, legal[0]);
    }
    if (status == HR_OK)
        make_note(true);
    after_move();
}

/**
 * @brief Handles a click of the left mouse button.
 *
 * @param x Pixel x.
 * @param y Pixel y.
 */
static void on_click(int x, int y)
{
    hr_coord at = hrg_pixel_to_cell(&g_layout, x, y);
    double cx, cy;
    hr_move move;

    hrg_cell_center(&g_layout, at, &cx, &cy);
    if (hrg_computer_to_move(&g_session)) {
        format(g_hint, 160, L"电脑正在思考，请稍候……");
        redraw();
        return;
    }
    g_hint[0] = L'\0';
    switch (hrg_click(&g_session, at, (x - cx) / g_layout.size,
                      (y - cy) / g_layout.size, &move)) {
    case HRG_CLICK_MOVE:
        if (hrg_play(&g_session, move) == HR_OK) {
            make_note(false);
            after_move();
        }
        return;
    case HRG_CLICK_NO_PIECES:
        format(g_hint, 160,
               L"手中没有棋子了：请点击盘上的己方棋子，选择方向扫掠");
        break;
    default:
        break;
    }
    g_hover_dir = hrg_sweep_dir_at(&g_session, at, (x - cx) / g_layout.size,
                                   (y - cy) / g_layout.size);
    refresh_menu();
    redraw();
}

/**
 * @brief Follows the mouse, to highlight what a click would do.
 *
 * @param hwnd The window.
 * @param x    Pixel x.
 * @param y    Pixel y.
 */
static void on_mouse_move(HWND hwnd, int x, int y)
{
    hr_coord at = hrg_pixel_to_cell(&g_layout, x, y);
    double cx, cy;
    int dir;

    if (!g_tracking) {
        TRACKMOUSEEVENT te = {sizeof te, TME_LEAVE, hwnd, 0};
        g_tracking = TrackMouseEvent(&te) != 0;
    }
    hrg_cell_center(&g_layout, at, &cx, &cy);
    dir = hrg_sweep_dir_at(&g_session, at, (x - cx) / g_layout.size,
                           (y - cy) / g_layout.size);
    if (!g_hover_valid || at.q != g_hover.q || at.r != g_hover.r ||
        dir != g_hover_dir) {
        g_hover_valid = true;
        g_hover = at;
        g_hover_dir = dir;
        redraw();
    }
}

/* ------------------------------------------------------------------------ */
/* Window                                                                   */
/* ------------------------------------------------------------------------ */

/** @brief Builds the menu bar. */
static HMENU build_menu(void)
{
    HMENU bar = CreateMenu();
    HMENU game = CreatePopupMenu();
    HMENU view = CreatePopupMenu();
    HMENU help = CreatePopupMenu();

    AppendMenuW(game, MF_STRING, IDM_NEW, L"新对局(&N)…\tCtrl+N");
    AppendMenuW(game, MF_STRING, IDM_RESTART, L"重新开始(&R)\tCtrl+R");
    AppendMenuW(game, MF_STRING, IDM_UNDO, L"悔棋(&U)\tCtrl+Z");
    AppendMenuW(game, MF_SEPARATOR, 0, NULL);
    AppendMenuW(game, MF_STRING, IDM_EXIT, L"退出(&X)");
    AppendMenuW(view, MF_STRING, IDM_HINTS, L"显示射线提示(&H)");
    AppendMenuW(view, MF_STRING, IDM_COORDS, L"显示格子坐标(&C)");
    AppendMenuW(help, MF_STRING, IDM_RULES, L"规则与操作(&R)\tF1");
    AppendMenuW(help, MF_STRING, IDM_ABOUT, L"关于(&A)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)game, L"游戏(&G)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)view, L"视图(&V)");
    AppendMenuW(bar, MF_POPUP, (UINT_PTR)help, L"帮助(&H)");
    return bar;
}

/** @brief Creates the keyboard shortcuts. */
static HACCEL build_accelerators(void)
{
    ACCEL keys[] = {
        {FCONTROL | FVIRTKEY, 'N', IDM_NEW},
        {FCONTROL | FVIRTKEY, 'R', IDM_RESTART},
        {FCONTROL | FVIRTKEY, 'Z', IDM_UNDO},
        {FVIRTKEY, VK_F1, IDM_RULES},
    };

    return CreateAcceleratorTableW(keys, (int)(sizeof keys / sizeof keys[0]));
}

/** @brief Procedure of the main window. */
static LRESULT CALLBACK window_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDM_NEW: new_game_with_dialog(); break;
        case IDM_RESTART: restart_game(); break;
        case IDM_UNDO: undo_move(); break;
        case IDM_EXIT: DestroyWindow(hwnd); break;
        case IDM_COORDS:
            g_show_coords = !g_show_coords;
            refresh_menu();
            redraw();
            break;
        case IDM_HINTS:
            g_show_hints = !g_show_hints;
            refresh_menu();
            redraw();
            break;
        case IDM_RULES: show_rules(); break;
        case IDM_ABOUT: show_about(); break;
        }
        return 0;

    case WM_SIZE:
        if (wp != SIZE_MINIMIZED && g_font_ui != NULL) {
            update_layout();
            redraw();
        }
        return 0;

    case WM_DPICHANGED: {
        const RECT *r = (const RECT *)lp;

        g_dpi = HIWORD(wp);
        SetWindowPos(hwnd, NULL, r->left, r->top, r->right - r->left,
                     r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE);
        update_layout();
        redraw();
        return 0;
    }

    case WM_GETMINMAXINFO: {
        MINMAXINFO *mm = (MINMAXINFO *)lp;

        mm->ptMinTrackSize.x = S(520);
        mm->ptMinTrackSize.y = S(560);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_PAINT:
        on_paint(hwnd);
        return 0;

    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        on_click(GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;

    case WM_RBUTTONDOWN:
        if (hrg_deselect(&g_session)) {
            g_hover_dir = -1;
            redraw();
        }
        return 0;

    case WM_KEYDOWN:
        if (wp == VK_ESCAPE && hrg_deselect(&g_session)) {
            g_hover_dir = -1;
            redraw();
        }
        return 0;

    case WM_MOUSEMOVE:
        on_mouse_move(hwnd, GET_X_LPARAM(lp), GET_Y_LPARAM(lp));
        return 0;

    case WM_MOUSELEAVE:
        g_tracking = false;
        g_hover_valid = false;
        g_hover_dir = -1;
        redraw();
        return 0;

    case WM_TIMER:
        if (wp == TIMER_AI)
            InvalidateRect(hwnd, &g_footer, FALSE);
        return 0;

    case WM_APP_AI_DONE:
        on_ai_done((LONG)wp);
        return 0;

    case WM_DESTROY:
        ai_stop();
        if (g_ai.nodes)
            VirtualFree(g_ai.nodes, 0, MEM_RELEASE);
        if (g_ai.table)
            VirtualFree(g_ai.table, 0, MEM_RELEASE);
        g_ai.nodes = NULL;
        g_ai.table = NULL;
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

/**
 * @brief Entry point of the program.
 *
 * @param inst Instance of the program.
 * @return The exit code.
 */
int WINAPI WinMain(HINSTANCE inst, HINSTANCE prev, LPSTR cmd, int show)
{
    WNDCLASSEXW wc;
    RECT rc;
    MSG msg;

    (void)prev;
    (void)cmd;
    g_inst = inst;
    set_dpi_awareness();
    g_dpi = window_dpi(NULL);

    memset(&wc, 0, sizeof wc);
    wc.cbSize = sizeof wc;
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = window_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, IDC_ARROW);
    wc.lpszClassName = WINDOW_CLASS;
    wc.hIcon = LoadIconW(NULL, IDI_APPLICATION);
    wc.hIconSm = wc.hIcon;
    if (!RegisterClassExW(&wc))
        return 1;

    g_menu = build_menu();
    g_accel = build_accelerators();

    rc.left = 0;
    rc.top = 0;
    rc.right = S(920);
    rc.bottom = S(800);
    AdjustWindowRect(&rc, WS_OVERLAPPEDWINDOW, TRUE);
    g_hwnd = CreateWindowExW(0, WINDOW_CLASS, L"hex_reclaim", WS_OVERLAPPEDWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, rc.right - rc.left,
                             rc.bottom - rc.top, NULL, g_menu, inst, NULL);
    if (g_hwnd == NULL)
        return 1;
    g_dpi = window_dpi(g_hwnd);

    g_settings.think_ms = THINK_MS[g_think_index];
    new_game(&g_settings);
    ShowWindow(g_hwnd, show);
    UpdateWindow(g_hwnd);

    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!TranslateAcceleratorW(g_hwnd, g_accel, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DestroyAcceleratorTable(g_accel);
    return (int)msg.wParam;
}
