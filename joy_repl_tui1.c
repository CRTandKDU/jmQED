/*
 * joytui.c -- two-pane PDCurses TUI front-end for the Joy language REPL
 *
 *   left pane : JOY command lines and their output (PgUp / PgDn scrolls it)
 *   right pane: stack contents, TOP OF STACK ON THE FIRST ROW
 *               (Up / Down scrolls it; long items wrap over several rows)
 *
 * Stack indexing: joy_stack_peek(vm, 0, &v) is the top of the stack,
 *                 joy_stack_peek(vm, depth-1, &v) the bottom.
 *
 * Build (MinGW-w64 / MSYS2 + PDCurses):
 *   gcc -Wall -Wextra -std=c99 -g -O2 joytui.c -I. -lpdcurses -o joytui.exe
 *
 * Colours are controlled by the g_theme[] table in the "colour theme"
 * section: one row per visible role, each a foreground/background pair
 * plus optional attributes (A_BOLD, A_DIM, ...).
 */

#include "joy.h"

#include <curses.h>

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define INPUT_MAX       4096
#define LOG_MAX_LINES   10000
#define LIST_MAX_DEPTH  64

/* ================================================================== */
/* colour theme                                                       */
/* ================================================================== */

/* Pair numbers.  0 is the default pair and must not be redefined. */
enum {
    C_BAR = 1,        /* top status bar                */
    C_BAR_ACCENT,     /* "Stack ..." label on the bar  */
    C_LOG,            /* left pane text                */
    C_LOG_ECHO,       /* "joy> cmd" echo               */
    C_LOG_ERR,        /* "Error: ..."                  */
    C_STACK,          /* stack items (not the top one) */
    C_STACK_TOP,      /* top-most visible stack item   */
    C_STACK_EMPTY,    /* "(empty)"                     */
    C_SEP,            /* vertical divider              */
    C_SB_TRACK,       /* scrollbar track               */
    C_SB_THUMB,       /* scrollbar thumb               */
    C_HINT,           /* hint bar                      */
    C_INPUT,          /* input line text               */
    C_PROMPT,         /* "joy> " prompt                */
    C_PAIR_MAX
};

/* 1 = let a negative fg/bg mean "leave the console's default colour"
 *     (calls use_default_colors(); support varies between backends) */
#define USE_DEFAULT_COLORS 0

typedef struct {
    short fg, bg;     /* COLOR_* or -1 for the default colour   */
    int   attrs;      /* A_BOLD, A_DIM, A_UNDERLINE, ... or 0    */
} style_t;

/* Edit this table to restyle everything. */
static style_t g_theme[C_PAIR_MAX] = {
    [C_BAR]         = { COLOR_WHITE,   COLOR_BLUE,  0 },
    [C_BAR_ACCENT]  = { COLOR_YELLOW,  COLOR_BLUE,  A_BOLD },
    [C_LOG]         = { COLOR_WHITE,   COLOR_BLACK, 0 },
    [C_LOG_ECHO]    = { COLOR_CYAN,    COLOR_BLACK, 0 },
    [C_LOG_ERR]     = { COLOR_RED,     COLOR_BLACK, A_BOLD },
    [C_STACK]       = { COLOR_WHITE,   COLOR_BLACK, 0 },
    [C_STACK_TOP]   = { COLOR_YELLOW,  COLOR_BLACK, A_BOLD },
    [C_STACK_EMPTY] = { COLOR_WHITE,   COLOR_BLACK, A_DIM },
    [C_SEP]         = { COLOR_CYAN,    COLOR_BLACK, 0 },
    [C_SB_TRACK]    = { COLOR_BLACK,   COLOR_BLACK, 0 },
    [C_SB_THUMB]    = { COLOR_CYAN,    COLOR_BLACK, 0 },
    [C_HINT]        = { COLOR_BLACK,   COLOR_WHITE, 0 },
    [C_INPUT]       = { COLOR_WHITE,   COLOR_BLACK, 0 },
    [C_PROMPT]      = { COLOR_GREEN,   COLOR_BLACK, A_BOLD },
};

static int g_colors = 0;

static void init_theme(void)
{
    int i;

    g_colors = has_colors() ? 1 : 0;

    if (g_colors) {
        start_color();
#if USE_DEFAULT_COLORS
        use_default_colors();
#endif
    }

    for (i = 1; i < C_PAIR_MAX; i++) {
        short fg = g_theme[i].fg;
        short bg = g_theme[i].bg;

        if (!g_colors) continue;

        if (fg < 0) fg = USE_DEFAULT_COLORS ? (short)-1 : (short)COLOR_WHITE;
        if (bg < 0) bg = USE_DEFAULT_COLORS ? (short)-1 : (short)COLOR_BLACK;

        /* console builds may report fewer than 16 colours */
        if (fg >= COLORS) fg = (short)(fg % COLORS);
        if (bg >= COLORS) bg = (short)(bg % COLORS);

        if (i >= COLOR_PAIRS) break;
        init_pair((short)i, fg, bg);
    }
}

/* the attribute to draw text of a given role with */
static chtype attr_of(int role)
{
    chtype a = (chtype)g_theme[role].attrs;

    if (g_colors) a |= COLOR_PAIR(role);
    return a;
}

/* fill a rectangle with blanks carrying 'attr' (gives a pane its bg) */
static void fill_rect(int y, int x, int h, int w, chtype attr)
{
    int r;

    if (h <= 0 || w <= 0) return;
    if (x >= COLS || y >= LINES) return;
    if (x + w > COLS) w = COLS - x;
    if (y + h > LINES) h = LINES - y;

    attrset(attr);
    for (r = 0; r < h; r++)
        mvhline(y + r, x, ' ', w);
    attrset(A_NORMAL);
}

/* ================================================================== */
/* tiny helpers                                                       */
/* ================================================================== */

static char *xstrdup(const char *s)
{
    size_t n;
    char *p;

    if (!s) s = "";
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (!p) return NULL;
    memcpy(p, s, n);
    return p;
}

static char *xstrndup(const char *s, size_t n)
{
    char *p = (char *)malloc(n + 1);
    if (!p) return NULL;
    memcpy(p, s, n);
    p[n] = '\0';
    return p;
}

/* ------------------------------------------------------------------ */
/* growable string buffer                                             */
/* ------------------------------------------------------------------ */

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} sbuf_t;

static void sb_init(sbuf_t *sb)
{
    sb->data = NULL;
    sb->len  = 0;
    sb->cap  = 0;
}

static void sb_free(sbuf_t *sb)
{
    free(sb->data);
    sb_init(sb);
}

static int sb_reserve(sbuf_t *sb, size_t extra)
{
    size_t need = sb->len + extra + 1;
    size_t ncap;
    char *n;

    if (need <= sb->cap) return 1;

    ncap = sb->cap ? sb->cap : 64;
    while (ncap < need) ncap *= 2;

    n = (char *)realloc(sb->data, ncap);
    if (!n) return 0;

    sb->data = n;
    sb->cap  = ncap;
    return 1;
}

static void sb_addc(sbuf_t *sb, char c)
{
    if (!sb_reserve(sb, 1)) return;
    sb->data[sb->len++] = c;
    sb->data[sb->len]   = '\0';
}

static void sb_adds(sbuf_t *sb, const char *s)
{
    size_t n;

    if (!s) return;
    n = strlen(s);
    if (!sb_reserve(sb, n)) return;
    memcpy(sb->data + sb->len, s, n);
    sb->len += n;
    sb->data[sb->len] = '\0';
}

static void sb_addf(sbuf_t *sb, const char *fmt, ...)
{
    char tmp[512];
    va_list ap;
    int n;

    va_start(ap, fmt);
    n = vsnprintf(tmp, sizeof tmp, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if ((size_t)n >= sizeof tmp) n = (int)sizeof tmp - 1;
    tmp[n] = '\0';
    sb_adds(sb, tmp);
}

/* ------------------------------------------------------------------ */
/* value -> text                                                      */
/* ------------------------------------------------------------------ */

static void value_to_buf(const joy_vm_t *vm, joy_value_t v, sbuf_t *sb, int depth)
{
    switch (v.type) {
    case JOY_INT:
        sb_addf(sb, "%" PRId64, v.data.i);
        break;

    case JOY_CHAR:
        if (v.data.c == '\n')      sb_adds(sb, "'\\n'");
        else if (v.data.c == '\t') sb_adds(sb, "'\\t'");
        else if (v.data.c == '\\') sb_adds(sb, "'\\\\'");
        else if (v.data.c == '\'') sb_adds(sb, "'\\''");
        else                       sb_addf(sb, "'%c'", (int)(unsigned char)v.data.c);
        break;

    case JOY_STRING:
        sb_addc(sb, '"');
        sb_adds(sb, v.data.s ? v.data.s : "");
        sb_addc(sb, '"');
        break;

    case JOY_SYMBOL: {
        const char *nm = joy_symbol_name(vm, v.data.sym);
        sb_adds(sb, nm ? nm : "?");
        break;
    }

    case JOY_BOOLEAN:
        sb_adds(sb, v.data.b ? "true" : "false");
        break;

    case JOY_LIST: {
        const joy_list_t *p;
        if (depth > LIST_MAX_DEPTH) {
            sb_adds(sb, "[...]");
            break;
        }
        sb_addc(sb, '[');
        for (p = v.data.list; p; p = p->tail) {
            if (p != v.data.list) sb_addc(sb, ' ');
            value_to_buf(vm, p->head, sb, depth + 1);
        }
        sb_addc(sb, ']');
        break;
    }

    case JOY_PRIMITIVE:
        sb_adds(sb, "<primitive>");
        break;

    default:
        sb_adds(sb, "<value>");
        break;
    }
}

/* ================================================================== */
/* line log (left pane scrollback, and temporary wrapping buffers)    */
/* ================================================================== */

typedef struct {
    char  **lines;
    int    *roles;      /* theme role per line (C_LOG, C_LOG_ERR, ...) */
    size_t  count;
    size_t  cap;
    size_t  scroll;     /* lines scrolled back from the tail (0 = follow) */
} log_t;

static void log_init(log_t *log)
{
    log->lines  = NULL;
    log->roles  = NULL;
    log->count  = 0;
    log->cap    = 0;
    log->scroll = 0;
}

static void log_free(log_t *log)
{
    size_t i;

    for (i = 0; i < log->count; i++) free(log->lines[i]);
    free(log->lines);
    free(log->roles);
    log_init(log);
}

static void log_add_line(log_t *log, const char *s, int role)
{
    char *copy;

    if (log->count == log->cap) {
        size_t ncap = log->cap ? log->cap * 2 : 64;
        char **nl = (char **)realloc(log->lines, ncap * sizeof *nl);
        int   *nr = (int *)realloc(log->roles, ncap * sizeof *nr);

        if (!nl || !nr) { free(nl); free(nr); return; }

        log->lines = nl;
        log->roles = nr;
        log->cap   = ncap;
    }

    copy = xstrdup(s);
    if (!copy) return;

    log->lines[log->count] = copy;
    log->roles[log->count] = role;
    log->count++;
    log->scroll = 0;

    if (log->count > LOG_MAX_LINES) {
        free(log->lines[0]);
        memmove(log->lines, log->lines + 1,
                (log->count - 1) * sizeof *log->lines);
        memmove(log->roles, log->roles + 1,
                (log->count - 1) * sizeof *log->roles);
        log->count--;
    }
}

/* append 'text' to the log, wrapped at 'width' columns, honouring '\n' */
static void log_add_wrapped(log_t *log, const char *text, int width, int role)
{
    const char *p;

    if (!text) text = "";
    if (width < 4) width = 4;

    p = text;
    if (*p == '\0') {           /* empty text still occupies one row */
        log_add_line(log, "", role);
        return;
    }

    while (*p) {
        const char *nl;
        size_t avail;

        nl = strchr(p, '\n');
        if (nl == p) {
            log_add_line(log, "", role);
            p++;
            continue;
        }

        avail = nl ? (size_t)(nl - p) : strlen(p);

        if ((int)avail <= width) {
            char *seg = xstrndup(p, avail);
            log_add_line(log, seg ? seg : "", role);
            free(seg);
            p += avail;
            if (*p == '\n') p++;
            continue;
        }

        {
            /* break: prefer the last blank inside the window */
            size_t cut = (size_t)width;
            size_t k;
            char *seg;

            for (k = cut; k > 0; k--) {
                if (p[k] == ' ') { cut = k; break; }
            }

            seg = xstrndup(p, cut);
            log_add_line(log, seg ? seg : "", role);
            free(seg);

            p += cut;
            if (*p == ' ') p++;     /* swallow the blank we broke on */
        }
    }
}

/* ================================================================== */
/* global state                                                       */
/* ================================================================== */

static joy_vm_t *g_vm = NULL;
static log_t     g_log;                 /* left pane scrollback          */
static size_t    g_stack_scroll = 0;    /* items down from the top       */
static int       g_quit = 0;

static char  g_input[INPUT_MAX];
static int   g_input_len = 0;
static int   g_input_cur = 0;

static char **g_hist = NULL;
static size_t g_hist_count = 0;
static size_t g_hist_cap = 0;
static size_t g_hist_pos = 0;           /* == g_hist_count: editing a new line */
static char   g_hist_draft[INPUT_MAX];

static int g_left_w = 0;
static int g_left_text_w = 0;
static int g_sep_col = 0;
static int g_right_x = 0;
static int g_right_text_w = 0;
static int g_content_y = 0;
static int g_content_h = 0;

/* ================================================================== */
/* layout                                                             */
/* ================================================================== */

static void compute_layout(void)
{
    int left_w, right_w;

    left_w  = (COLS * 45) / 100;
    if (left_w < 16) left_w = COLS / 2;

    right_w = COLS - left_w - 1;
    if (right_w < 16) {
        right_w = 16;
        left_w  = COLS - right_w - 1;
    }

    if (left_w  < 4) left_w  = 4;
    if (right_w < 4) right_w = 4;

    g_left_w      = left_w;
    g_sep_col     = left_w;
    g_left_text_w = left_w - 1;
    if (g_left_text_w < 1) g_left_text_w = 1;

    g_right_x      = left_w + 1;
    g_right_text_w = COLS - g_right_x - 1;     /* last column = scrollbar */
    if (g_right_text_w < 1) g_right_text_w = 1;
    if (g_right_x >= COLS) { g_right_x = COLS - 1; g_right_text_w = 1; }
    if (g_right_x + g_right_text_w > COLS - 1)
        g_right_text_w = COLS - 1 - g_right_x;

    g_content_y = 1;
    g_content_h = LINES - 3;                   /* header, hint, input line */
    if (g_content_h < 1) g_content_h = 1;
    if (g_content_y + g_content_h > LINES - 2)
        g_content_h = LINES - 2 - g_content_y;
    if (g_content_h < 1) g_content_h = 1;

    if (g_left_text_w > COLS - 1) g_left_text_w = COLS - 1;
}

/* ================================================================== */
/* history                                                            */
/* ================================================================== */

static void hist_add(const char *line)
{
    if (g_hist_count == g_hist_cap) {
        size_t nc = g_hist_cap ? g_hist_cap * 2 : 32;
        char **nh = (char **)realloc(g_hist, nc * sizeof *nh);
        if (!nh) return;
        g_hist = nh;
        g_hist_cap = nc;
    }

    g_hist[g_hist_count] = xstrdup(line);
    if (g_hist[g_hist_count]) g_hist_count++;
}

static void hist_free(void)
{
    size_t i;

    for (i = 0; i < g_hist_count; i++) free(g_hist[i]);
    free(g_hist);
    g_hist = NULL;
    g_hist_count = 0;
    g_hist_cap = 0;
}

static void hist_show(size_t pos)
{
    const char *s;

    if (pos >= g_hist_count) {
        g_hist_pos = g_hist_count;
        s = g_hist_draft;
    } else {
        g_hist_pos = pos;
        s = g_hist[pos];
    }

    if (!s) s = "";
    g_input_len = (int)strlen(s);
    if (g_input_len > INPUT_MAX - 1) g_input_len = INPUT_MAX - 1;
    memcpy(g_input, s, (size_t)g_input_len);
    g_input[g_input_len] = '\0';
    g_input_cur = g_input_len;
}

static void hist_prev(void)
{
    if (g_hist_count == 0) return;
    if (g_hist_pos == 0) return;
    if (g_hist_pos == g_hist_count)
        memcpy(g_hist_draft, g_input, (size_t)g_input_len + 1);
    hist_show(g_hist_pos - 1);
}

static void hist_next(void)
{
    if (g_hist_count == 0) return;
    if (g_hist_pos >= g_hist_count) return;
    hist_show(g_hist_pos + 1);
}

static void hist_reset(void)
{
    g_hist_pos = g_hist_count;
    g_hist_draft[0] = '\0';
}

/* ================================================================== */
/* input line editing                                                 */
/* ================================================================== */

static void input_insert(char c)
{
    if (g_input_len + 1 >= INPUT_MAX) return;

    memmove(g_input + g_input_cur + 1,
            g_input + g_input_cur,
            (size_t)(g_input_len - g_input_cur + 1));

    g_input[g_input_cur] = c;
    g_input_len++;
    g_input_cur++;
}

static void input_backspace(void)
{
    if (g_input_cur == 0) return;

    memmove(g_input + g_input_cur - 1,
            g_input + g_input_cur,
            (size_t)(g_input_len - g_input_cur + 1));

    g_input_len--;
    g_input_cur--;
}

static void input_delete(void)
{
    if (g_input_cur >= g_input_len) return;

    memmove(g_input + g_input_cur,
            g_input + g_input_cur + 1,
            (size_t)(g_input_len - g_input_cur));

    g_input_len--;
}

/* ================================================================== */
/* drawing: header                                                    */
/* ================================================================== */

static void draw_header(void)
{
    char buf[160];

    fill_rect(0, 0, 1, COLS, attr_of(C_BAR));

    snprintf(buf, sizeof buf, " JOY REPL   stack depth: %lu ",
             (unsigned long)joy_stack_depth(g_vm));
    attrset(attr_of(C_BAR));
    mvaddnstr(0, 0, buf, g_left_text_w);

    if (g_stack_scroll > 0)
        snprintf(buf, sizeof buf, " Stack (top first)  +%lu ",
                 (unsigned long)g_stack_scroll);
    else
        snprintf(buf, sizeof buf, " Stack (top first) ");

    attrset(attr_of(C_BAR_ACCENT));
    mvaddnstr(0, g_right_x, buf, g_right_text_w);

    attrset(A_NORMAL);
}

/* ================================================================== */
/* drawing: left pane                                                 */
/* ================================================================== */

static void draw_log_panel(void)
{
    size_t total = g_log.count;
    size_t start;
    int r;

    fill_rect(g_content_y, 0, g_content_h, g_left_text_w, attr_of(C_LOG));

    if (total > (size_t)g_content_h) {
        size_t maxscroll = total - (size_t)g_content_h;
        if (g_log.scroll > maxscroll) g_log.scroll = maxscroll;
        start = maxscroll - g_log.scroll;
    } else {
        g_log.scroll = 0;
        start = 0;
    }

    for (r = 0; r < g_content_h; r++) {
        size_t li = start + (size_t)r;
        if (li >= total) break;
        attrset(attr_of(g_log.roles[li]));
        mvaddnstr(g_content_y + r, 0, g_log.lines[li], g_left_text_w);
    }

    attrset(A_NORMAL);
}

/* ================================================================== */
/* drawing: stack pane                                                */
/* ================================================================== */

/* Build one entry per stack item, top of stack first, each item wrapped
 * over as many rows as it needs.  starts[k] is the index into lines[]
 * where item k begins. */
static void stack_build(char ***plines, size_t *pnlines,
                        size_t **pstarts, size_t *pnitems)
{
    size_t  depth = joy_stack_depth(g_vm);
    char  **lines  = NULL;
    size_t  nlines = 0, lcap = 0;
    size_t *starts = NULL;
    size_t  nitems = 0, scap = 0;
    size_t  k;

    for (k = 0; k < depth; k++) {
        joy_value_t v;
        sbuf_t sb;
        log_t tmp;
        size_t j;

        if (joy_stack_peek(g_vm, k, &v) != JOY_OK) continue;   /* 0 = top */

        sb_init(&sb);
        value_to_buf(g_vm, v, &sb, 0);

        log_init(&tmp);
        log_add_wrapped(&tmp, sb.data ? sb.data : "", g_right_text_w, C_STACK);
        sb_free(&sb);

        if (nitems == scap) {
            size_t nc = scap ? scap * 2 : 16;
            size_t *ns = (size_t *)realloc(starts, nc * sizeof *ns);
            if (!ns) { log_free(&tmp); break; }
            starts = ns;
            scap   = nc;
        }
        starts[nitems++] = nlines;

        if (nlines + tmp.count > lcap) {
            size_t nc = lcap ? lcap * 2 : 32;
            char **nl;
            while (nc < nlines + tmp.count) nc *= 2;
            nl = (char **)realloc(lines, nc * sizeof *nl);
            if (!nl) { log_free(&tmp); break; }
            lines = nl;
            lcap  = nc;
        }

        for (j = 0; j < tmp.count; j++) lines[nlines++] = tmp.lines[j];
        free(tmp.lines);
        free(tmp.roles);
        /* the line strings now belong to 'lines' */
    }

    *plines   = lines;
    *pnlines  = nlines;
    *pstarts  = starts;
    *pnitems  = nitems;
}

static void draw_scrollbar(int x, int y0, int h, size_t first, size_t total)
{
    int bar_h, pos, i;
    size_t denom;

    if (total <= (size_t)h) return;

    bar_h = (int)(((size_t)h * (size_t)h) / total);
    if (bar_h < 1) bar_h = 1;
    if (bar_h > h) bar_h = h;

    denom = total - (size_t)h;
    if (denom == 0) denom = 1;
    if (first > denom) first = denom;
    pos = (int)(((size_t)(h - bar_h) * first) / denom);

    for (i = 0; i < h; i++) {
        int thumb = (i >= pos && i < pos + bar_h);
        attrset(attr_of(thumb ? C_SB_THUMB : C_SB_TRACK));
        mvaddch(y0 + i, x, thumb ? ACS_BLOCK : ACS_VLINE);
    }

    attrset(A_NORMAL);
}

static void draw_stack_panel(void)
{
    char  **lines  = NULL;
    size_t *starts = NULL;
    size_t  nlines = 0, nitems = 0;
    size_t  top_item, first, last;
    int     r;

    fill_rect(g_content_y, g_right_x, g_content_h, g_right_text_w,
              attr_of(C_STACK));

    stack_build(&lines, &nlines, &starts, &nitems);

    if (nitems == 0) {
        attrset(attr_of(C_STACK_EMPTY));
        mvaddnstr(g_content_y, g_right_x, "(empty)", g_right_text_w);
        attrset(A_NORMAL);
    } else {
        if (g_stack_scroll > nitems - 1) g_stack_scroll = nitems - 1;

        top_item = g_stack_scroll;                 /* 0 = top item */
        first    = starts[top_item];
        last     = (top_item + 1 < nitems) ? starts[top_item + 1] : nlines;

        for (r = 0; r < g_content_h; r++) {
            size_t li = first + (size_t)r;
            int is_top;

            if (li >= nlines) break;
            is_top = (li < last);                  /* rows of the top item */

            attrset(attr_of(is_top ? C_STACK_TOP : C_STACK));
            mvaddnstr(g_content_y + r, g_right_x, lines[li], g_right_text_w);
        }

        attrset(A_NORMAL);

        draw_scrollbar(COLS - 1, g_content_y, g_content_h, first, nlines);
    }

    free(starts);
    if (lines) {
        size_t i;
        for (i = 0; i < nlines; i++) free(lines[i]);
        free(lines);
    }
}

/* ================================================================== */
/* drawing: hint line and input line                                  */
/* ================================================================== */

static void draw_hint(void)
{
    int y = LINES - 2;
    const char *hint =
        " Enter run   ^P/^N history   Up/Down: stack   PgUp/PgDn: log   F10/^C: quit ";

    fill_rect(y, 0, 1, COLS, attr_of(C_HINT));
    attrset(attr_of(C_HINT));
    mvaddnstr(y, 0, hint, COLS - 1);
    attrset(A_NORMAL);
}

static void draw_input(void)
{
    int y = LINES - 1;
    int avail = COLS - 6;
    int off = 0;

    if (avail < 4) avail = 4;
    if (g_input_cur > avail) off = g_input_cur - avail;

    fill_rect(y, 0, 1, COLS, attr_of(C_INPUT));

    attrset(attr_of(C_PROMPT));
    mvaddnstr(y, 0, "joy> ", 5);

    attrset(attr_of(C_INPUT));
    if (g_input_len > off)
        mvaddnstr(y, 5, g_input + off, avail);

    attrset(A_NORMAL);
    move(y, 5 + (g_input_cur - off));
}

/* ================================================================== */
/* drawing: everything                                                */
/* ================================================================== */

static void draw_all(void)
{
    int y;

    compute_layout();

    /* give the whole screen the left pane's background so that a repaint
     * does not flash the default colours */
    wbkgd(stdscr, attr_of(C_LOG) | ' ');
    erase();

    draw_header();

    if (g_sep_col > 0 && g_sep_col < COLS) {
        attrset(attr_of(C_SEP));
        for (y = g_content_y; y < g_content_y + g_content_h; y++)
            mvaddch(y, g_sep_col, ACS_VLINE);
        attrset(A_NORMAL);
    }

    draw_log_panel();
    draw_stack_panel();
    draw_hint();
    draw_input();

    refresh();
}

/* ================================================================== */
/* executing Joy code                                                 */
/* ================================================================== */

static void log_stack_summary(void)
{
    size_t depth = joy_stack_depth(g_vm);
    sbuf_t sb;
    size_t i;
    int first = 1;

    if (depth == 0) {
        log_add_line(&g_log, "Stack: (empty)", C_LOG);
        return;
    }

    sb_init(&sb);
    sb_adds(&sb, "Stack: ");

    for (i = 0; i < depth; i++) {
        joy_value_t v;
        if (joy_stack_peek(g_vm, i, &v) == JOY_OK) {
            if (!first) sb_addc(&sb, ' ');
            value_to_buf(g_vm, v, &sb, 0);
            first = 0;
        }
    }

    log_add_wrapped(&g_log, sb.data ? sb.data : "Stack:", g_left_text_w, C_LOG);
    sb_free(&sb);
}

static void execute_line(const char *line)
{
    sbuf_t sb;
    joy_status_t st;

    sb_init(&sb);
    sb_adds(&sb, "joy> ");
    sb_adds(&sb, line);
    log_add_wrapped(&g_log, sb.data ? sb.data : "joy> ", g_left_text_w,
                    C_LOG_ECHO);
    sb_free(&sb);

    st = joy_execute_string(g_vm, line);

    if (st != JOY_OK) {
        const char *msg = joy_error_string(g_vm);
        sbuf_t eb;

        sb_init(&eb);
        sb_adds(&eb, "Error: ");
        sb_adds(&eb, msg ? msg : "unknown error");
        log_add_wrapped(&g_log, eb.data ? eb.data : "Error", g_left_text_w,
                        C_LOG_ERR);
        sb_free(&eb);
    }

    log_stack_summary();

    g_stack_scroll = 0;         /* jump back to the top of the stack */
}

static void submit_line(void)
{
    char cmd[INPUT_MAX];

    memcpy(cmd, g_input, (size_t)g_input_len + 1);

    g_input_len = 0;
    g_input_cur = 0;
    g_input[0]  = '\0';

    if (cmd[0] == '\0') return;

    if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "exit") == 0) {
        g_quit = 1;
        return;
    }

    hist_add(cmd);
    hist_reset();

    execute_line(cmd);
}

/* ================================================================== */
/* keyboard                                                           */
/* ================================================================== */

static void handle_key(int ch)
{
    switch (ch) {
    case 3:                 /* Ctrl-C */
    case 17:                /* Ctrl-Q */
    case KEY_F(10):
        g_quit = 1;
        return;

    case '\n':
    case '\r':
    case KEY_ENTER:
        submit_line();
        return;

    case KEY_LEFT:
        if (g_input_cur > 0) g_input_cur--;
        return;

    case KEY_RIGHT:
        if (g_input_cur < g_input_len) g_input_cur++;
        return;

    case KEY_HOME:
        g_input_cur = 0;
        return;

    case KEY_END:
        g_input_cur = g_input_len;
        return;

    case KEY_BACKSPACE:
    case 8:
    case 127:
        input_backspace();
        return;

    case KEY_DC:
        input_delete();
        return;

    case KEY_UP:            /* toward the top of the stack */
        if (g_stack_scroll > 0) g_stack_scroll--;
        return;

    case KEY_DOWN: {        /* deeper into the stack */
        size_t depth = joy_stack_depth(g_vm);
        if (depth > 0 && g_stack_scroll < depth - 1) g_stack_scroll++;
        return;
    }

    case KEY_PPAGE:
        g_log.scroll += (size_t)g_content_h;
        return;

    case KEY_NPAGE:
        if (g_log.scroll > (size_t)g_content_h)
            g_log.scroll -= (size_t)g_content_h;
        else
            g_log.scroll = 0;
        return;

    case 16:                /* Ctrl-P: older history entry */
        hist_prev();
        return;

    case 14:                /* Ctrl-N: newer history entry */
        hist_next();
        return;

    case KEY_RESIZE:
        return;

    default:
        if (ch >= 32 && ch < 256) input_insert((char)ch);
        return;
    }
}

/* ================================================================== */
/* main                                                               */
/* ================================================================== */

int main(int argc, char **argv)
{
    jipc_mm_t *mm;
    int i;
    int ch;

    initscr();
    cbreak();
    noecho();
    raw();                      /* Ctrl-C arrives as key 3, we handle it */
    keypad(stdscr, TRUE);
    curs_set(1);

    init_theme();

    log_init(&g_log);
    hist_reset();
    compute_layout();

    mm = jipc_mm_create_default();
    if (!mm) {
        endwin();
        fprintf(stderr, "Failed to create memory manager\n");
        return 1;
    }

    g_vm = joy_create(mm);
    if (!g_vm) {
        endwin();
        fprintf(stderr, "Failed to create Joy VM\n");
        jipc_mm_destroy(mm);
        return 1;
    }

    /* load files given on the command line, reporting into the log */
    for (i = 1; i < argc; i++) {
        joy_status_t st = joy_load_file(g_vm, argv[i]);

        if (st != JOY_OK) {
            sbuf_t sb;
            sb_init(&sb);
            sb_addf(&sb, "Error loading %s: %s", argv[i], joy_error_string(g_vm));
            log_add_wrapped(&g_log, sb.data ? sb.data : "Error loading file",
                            g_left_text_w, C_LOG_ERR);
            sb_free(&sb);
            break;
        }

        log_stack_summary();
    }

    log_add_line(&g_log, "Joy REPL - type 'quit' to exit", C_LOG);
    log_add_line(&g_log, "", C_LOG);

    while (!g_quit) {
        draw_all();
        ch = getch();
        if (ch == ERR) continue;
        handle_key(ch);
    }

    endwin();

    log_free(&g_log);
    hist_free();
    joy_destroy(g_vm);
    jipc_mm_destroy(mm);

    printf("Goodbye!\n");
    return 0;
}
