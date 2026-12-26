/*
 * joy_repl_tui.c - two-pane Joy REPL (PDCurses)
 *
 *   +-- Joy REPL ----------------------+-- Stack evolution -------------+
 *   | joy> 1 2 +                       | now: [3]                      |
 *   | Stack: [3]                       | ----------------------------- |
 *   | joy> dup *                       | #1 > 1 2 +                    |
 *   | Stack: [3 3]                     | [3]                           |
 *   +----------------------------------+-------------------------------+
 *    Enter:evaluate  Tab:stack pane  Up/Down:history  Ctrl+C:quit
 *
 * Left pane : transcript (commands, errors, "Stack:" lines) + line editor
 *             with history, cursor movement, Home/End, Ctrl+A/E/U/K.
 * Right pane: current stack pinned at the top, then one two-line entry
 *             per evaluated statement (or loaded file): the statement
 *             and the stack snapshot it produced. Newest entry is
 *             followed automatically; Tab moves focus so the pane can
 *             be scrolled with arrows / PgUp / PgDn / Home / End.
 *
 * Stack values are printed in the same order as the original CLI's
 * active print_stack loop (peek(depth-1) first, down to the top).
 *
 * Build (Windows 64-bit):
 *   MSVC  : cl /D_CRT_SECURE_NO_WARNINGS /I pdcurses\include joy_repl_tui.c joy.c pdcurses.lib
 *   MinGW : gcc -O2 -o joy_repl_tui.exe joy_repl_tui.c joy.c -lpdcurses
 *
 * Both the PDCurses WinCon (console) and WinGUI (own window) variants work.
 */

#define _CRT_SECURE_NO_WARNINGS
#define _CRT_NONSTDC_NO_DEPRECATE

#include "joy.h"

#include <inttypes.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <curses.h>

/* ================================================================== */
/* string buffer                                                      */
/* ================================================================== */

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} strbuf_t;

static void sb_reserve(strbuf_t *sb, size_t extra)
{
    size_t need;
    size_t ncap;
    char *p;

    need = sb->len + extra + 1;
    if (need <= sb->cap)
        return;
    ncap = sb->cap ? sb->cap : 64;
    while (ncap < need)
        ncap *= 2;
    p = (char *)realloc(sb->data, ncap);
    if (!p) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    sb->data = p;
    sb->cap = ncap;
    sb->data[sb->len] = '\0';
}

static void sb_puts(strbuf_t *sb, const char *s)
{
    size_t n;

    if (!s)
        s = "";
    n = strlen(s);
    sb_reserve(sb, n);
    memcpy(sb->data + sb->len, s, n + 1);
    sb->len += n;
}

static void sb_vprintf(strbuf_t *sb, const char *fmt, va_list ap)
{
    char tmp[512];
    int need;
    va_list ap2;

    va_copy(ap2, ap);
    need = vsnprintf(tmp, sizeof(tmp), fmt, ap);
    if (need < 0) {
        /* old MSVC returns -1 on truncation; tmp is still usable */
        size_t n = strlen(tmp);
        sb_reserve(sb, n);
        memcpy(sb->data + sb->len, tmp, n + 1);
        sb->len += n;
    } else {
        sb_reserve(sb, (size_t)need);
        if ((size_t)need < sizeof(tmp))
            memcpy(sb->data + sb->len, tmp, (size_t)need + 1);
        else
            vsnprintf(sb->data + sb->len, (size_t)need + 1, fmt, ap2);
        sb->len += (size_t)need;
    }
    va_end(ap2);
}

static void sb_printf(strbuf_t *sb, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    sb_vprintf(sb, fmt, ap);
    va_end(ap);
}

static void sb_free(strbuf_t *sb)
{
    free(sb->data);
    sb->data = NULL;
    sb->len = 0;
    sb->cap = 0;
}

static char *dupstr(const char *s)
{
    size_t n;
    char *p;

    if (!s)
        s = "";
    n = strlen(s) + 1;
    p = (char *)malloc(n);
    if (p)
        memcpy(p, s, n);
    return p;
}

/* ================================================================== */
/* value / stack formatting                                           */
/* ================================================================== */

#define STACK_SNAPSHOT_MAX 4096

static void sb_put_value_depth(const joy_vm_t *vm, joy_value_t v,
                               strbuf_t *sb, int depth)
{
    if (depth > 32) {
        sb_puts(sb, "...");
        return;
    }

    switch (v.type) {
    case JOY_INT:
        sb_printf(sb, "%" PRId64, v.data.i);
        break;
    case JOY_CHAR:
        if (v.data.c == '\n')      sb_puts(sb, "'\\n'");
        else if (v.data.c == '\t') sb_puts(sb, "'\\t'");
        else if (v.data.c == '\\') sb_puts(sb, "'\\\\'");
        else if (v.data.c == '\'') sb_puts(sb, "'\\''");
        else                       sb_printf(sb, "'%c'", v.data.c);
        break;
    case JOY_STRING:
        sb_puts(sb, "\"");
        sb_puts(sb, v.data.s ? v.data.s : "");
        sb_puts(sb, "\"");
        break;
    case JOY_SYMBOL: {
        const char *nm = joy_symbol_name(vm, v.data.sym);
        sb_puts(sb, nm ? nm : "?");
        break;
    }
    case JOY_BOOLEAN:
        sb_puts(sb, v.data.b ? "true" : "false");
        break;
    case JOY_LIST: {
        joy_list_t *p;
        sb_puts(sb, "[");
        for (p = v.data.list; p; p = p->tail) {
            if (p != v.data.list)
                sb_puts(sb, " ");
            sb_put_value_depth(vm, p->head, sb, depth + 1);
        }
        sb_puts(sb, "]");
        break;
    }
    case JOY_PRIMITIVE:
        sb_puts(sb, "<primitive>");
        break;
    default:
        sb_puts(sb, "<?>");
        break;
    }
}

static void sb_put_value(const joy_vm_t *vm, joy_value_t v, strbuf_t *sb)
{
    sb_put_value_depth(vm, v, sb, 0);
}

/*
 * Returns a heap-allocated "[a b c]" string (caller owns it).
 * Order matches the original CLI's active print_stack loop:
 * peek(depth-1) first, down to peek(0) (top of stack).
 */
static char *capture_stack(const joy_vm_t *vm)
{
    strbuf_t sb = {0};
    size_t depth;
    size_t i;
    int truncated = 0;

    depth = joy_stack_depth(vm);
    sb_puts(&sb, "[");
    for (i = depth; i > 0; i--) {
        joy_value_t v;
        size_t before;
        if (joy_stack_peek(vm, i - 1, &v) != JOY_OK)
            continue;
        before = sb.len;
        sb_put_value(vm, v, &sb);
        if (sb.len > STACK_SNAPSHOT_MAX) {
            sb.len = before;
            sb.data[sb.len] = '\0';
            truncated = 1;
            break;
        }
        if (i > 1)
            sb_puts(&sb, " ");
    }
    if (truncated) {
        while (sb.len > 1 && sb.data[sb.len - 1] == ' ')
            sb.len--;
        sb.data[sb.len] = '\0';
        sb_puts(&sb, " ...");
    }
    sb_puts(&sb, "]");

    return sb.data; /* owned */
}

/* ================================================================== */
/* screen segments (wrapped visual lines)                             */
/* ================================================================== */

typedef struct {
    const char *s;
    size_t      n;
    chtype      attr;
} seg_t;

typedef struct {
    seg_t *v;
    size_t count;
    size_t cap;
} seglist_t;

static void seg_push(seglist_t *l, const char *s, size_t n, chtype attr)
{
    if (l->count == l->cap) {
        size_t ncap = l->cap ? l->cap * 2 : 128;
        seg_t *nv = (seg_t *)realloc(l->v, ncap * sizeof *nv);
        if (!nv) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        l->v = nv;
        l->cap = ncap;
    }
    l->v[l->count].s    = s;
    l->v[l->count].n    = n;
    l->v[l->count].attr = attr;
    l->count++;
}

/*
 * Split one logical line into segments of at most `width` bytes,
 * also breaking on embedded newlines.  Segments point into `text`,
 * so the caller must keep `text` alive until the frame is drawn.
 */
static void seg_wrapped(seglist_t *l, const char *text, int width, chtype attr)
{
    size_t len;
    size_t pos;
    int first;

    if (!text)
        text = "";
    if (width < 1)
        width = 1;
    len = strlen(text);
    pos = 0;
    first = 1;
    while (first || pos < len) {
        size_t chunk = 0;
        first = 0;
        while (chunk < (size_t)width && pos + chunk < len &&
               text[pos + chunk] != '\n')
            chunk++;
        seg_push(l, text + pos, chunk, attr);
        pos += chunk;
        if (pos < len && text[pos] == '\n')
            pos++;
    }
}

/* ================================================================== */
/* colours / attributes                                               */
/* ================================================================== */

static int g_have_color = 0;

static chtype attr_pair(int pair, chtype base)
{
    if (!g_have_color)
        return base;
    return (chtype)COLOR_PAIR(pair) | base;
}

/* pair 1 = command      pair 2 = error       pair 3 = info
 * pair 4 = current      pair 5 = statement   pair 6 = bar/title
 * pair 7 = rules/dim                                              */

static chtype bar_attr(void)
{
    if (g_have_color)
        return (chtype)COLOR_PAIR(6) | A_BOLD;
    return A_REVERSE;
}

static void init_colors(void)
{
    int bg;

    if (!has_colors()) {
        g_have_color = 0;
        return;
    }
    start_color();
    bg = COLOR_BLACK;
    if (use_default_colors() == OK)
        bg = -1;
    init_pair(1, COLOR_YELLOW, bg);
    init_pair(2, COLOR_RED, bg);
    init_pair(3, COLOR_CYAN, bg);
    init_pair(4, COLOR_GREEN, bg);
    init_pair(5, COLOR_MAGENTA, bg);
    init_pair(6, COLOR_BLACK, COLOR_BLUE);
    init_pair(7, COLOR_BLUE, bg);
    g_have_color = 1;
}

/* ================================================================== */
/* persistent state                                                   */
/* ================================================================== */

typedef enum { T_NORMAL = 0, T_CMD, T_ERR, T_INFO } tkind_t;

typedef struct {
    char   *text;
    tkind_t kind;
} tline_t;

typedef struct {
    char *stmt;
    char *stack;
    int   is_error;
} evo_entry_t;

typedef struct {
    int follow;
    int scroll;
} view_t;

#define TRANSCRIPT_MAX  2000
#define TRANSCRIPT_TRIM 500
#define EVO_MAX         2000
#define EVO_TRIM        500
#define HIST_MAX        500

static tline_t *g_tr;
static size_t   g_tr_count;
static size_t   g_tr_cap;

static evo_entry_t  *g_evo;
static size_t        g_evo_count;
static size_t        g_evo_cap;
static unsigned long g_evo_next_id;

static view_t g_view_left  = { 1, 0 };
static view_t g_view_right = { 1, 0 };

static int g_focus = 0; /* 0 = input pane, 1 = stack pane */

static char   g_input[4096];
static size_t g_in_len;
static size_t g_in_cur;

static char *g_hist[HIST_MAX];
static int   g_hist_count;
static int   g_hist_pos;
static char  g_hist_stash[4096];

static seglist_t g_seg_left;
static seglist_t g_seg_right;

static size_t g_input_view_start = 0;

static int g_quit_requested = 0;
static volatile sig_atomic_t g_sigint = 0;

static struct {
    int header_row;
    int content_top;
    int content_h;
    int input_row;
    int status_row;
    int evo_top;
    int evo_h;
    int split;
    int left_text_w;
    int right_text_w;
} g_geo;

/* ================================================================== */
/* transcript                                                         */
/* ================================================================== */

static chtype transcript_attr(tkind_t k)
{
    switch (k) {
    case T_CMD:  return attr_pair(1, A_BOLD);
    case T_ERR:  return attr_pair(2, A_BOLD);
    case T_INFO: return attr_pair(3, A_NORMAL);
    default:     return A_NORMAL;
    }
}

static void trim_transcript(void)
{
    size_t drop;
    size_t i;

    drop = g_tr_count > TRANSCRIPT_TRIM ? TRANSCRIPT_TRIM : g_tr_count;
    for (i = 0; i < drop; i++)
        free(g_tr[i].text);
    memmove(g_tr, g_tr + drop, (g_tr_count - drop) * sizeof *g_tr);
    g_tr_count -= drop;
}

static void transcript_push_one(tkind_t kind, const char *text)
{
    if (g_tr_count >= TRANSCRIPT_MAX)
        trim_transcript();

    if (g_tr_count == g_tr_cap) {
        size_t ncap = g_tr_cap ? g_tr_cap * 2 : 256;
        tline_t *nv = (tline_t *)realloc(g_tr, ncap * sizeof *nv);
        if (!nv) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        g_tr = nv;
        g_tr_cap = ncap;
    }

    g_tr[g_tr_count].text = dupstr(text);
    g_tr[g_tr_count].kind = kind;
    if (!g_tr[g_tr_count].text) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    g_tr_count++;
}

static void transcript_add(tkind_t kind, const char *fmt, ...)
{
    strbuf_t sb = {0};
    va_list ap;
    char *p;
    char *nl;

    va_start(ap, fmt);
    sb_vprintf(&sb, fmt, ap);
    va_end(ap);

    if (!sb.data) {
        transcript_push_one(kind, "");
        return;
    }

    p = sb.data;
    for (;;) {
        nl = strchr(p, '\n');
        if (!nl) {
            transcript_push_one(kind, p);
            break;
        }
        *nl = '\0';
        transcript_push_one(kind, p);
        p = nl + 1;
    }
    sb_free(&sb);
}

static void build_transcript_segs(int width)
{
    size_t i;

    g_seg_left.count = 0;
    for (i = 0; i < g_tr_count; i++)
        seg_wrapped(&g_seg_left, g_tr[i].text, width,
                    transcript_attr(g_tr[i].kind));
    if (g_seg_left.count == 0)
        seg_push(&g_seg_left, "", 0, A_NORMAL);
}

/* ================================================================== */
/* stack evolution entries                                            */
/* ================================================================== */

static void trim_evo(void)
{
    size_t drop;
    size_t i;

    drop = g_evo_count > EVO_TRIM ? EVO_TRIM : g_evo_count;
    for (i = 0; i < drop; i++) {
        free(g_evo[i].stmt);
        free(g_evo[i].stack);
    }
    memmove(g_evo, g_evo + drop, (g_evo_count - drop) * sizeof *g_evo);
    g_evo_count -= drop;
}

static void evo_add(const char *prefix, const char *text, const char *stack,
                    int is_error)
{
    strbuf_t sb = {0};
    evo_entry_t *e;

    if (g_evo_count >= EVO_MAX)
        trim_evo();

    g_evo_next_id++;
    sb_printf(&sb, "#%lu %s%s", g_evo_next_id,
              prefix ? prefix : "", text ? text : "");

    if (g_evo_count == g_evo_cap) {
        size_t ncap = g_evo_cap ? g_evo_cap * 2 : 128;
        evo_entry_t *nv = (evo_entry_t *)realloc(g_evo, ncap * sizeof *nv);
        if (!nv) {
            fprintf(stderr, "out of memory\n");
            exit(1);
        }
        g_evo = nv;
        g_evo_cap = ncap;
    }

    e = &g_evo[g_evo_count];
    e->stmt = sb.data; /* takes ownership of the buffer */
    e->stack = dupstr(stack ? stack : "");
    e->is_error = is_error;
    if (!e->stack) {
        fprintf(stderr, "out of memory\n");
        exit(1);
    }
    g_evo_count++;
}

static void build_evo_segs(int width)
{
    size_t i;

    g_seg_right.count = 0;
    for (i = 0; i < g_evo_count; i++) {
        chtype sattr = g_evo[i].is_error ? attr_pair(2, A_BOLD)
                                         : attr_pair(5, A_BOLD);
        seg_wrapped(&g_seg_right, g_evo[i].stmt, width, sattr);
        seg_wrapped(&g_seg_right, g_evo[i].stack, width, A_NORMAL);
    }
    if (g_seg_right.count == 0)
        seg_push(&g_seg_right, "(no statements yet)", 19, A_NORMAL);
}

/* ================================================================== */
/* line editor / history                                              */
/* ================================================================== */

static void set_input(const char *s)
{
    size_t n;

    n = strlen(s);
    if (n > sizeof(g_input) - 1)
        n = sizeof(g_input) - 1;
    memcpy(g_input, s, n);
    g_input[n] = '\0';
    g_in_len = n;
    g_in_cur = n;
}

static void history_push(const char *line)
{
    char *copy;

    if (!line || line[0] == '\0')
        return;
    if (g_hist_count > 0 && strcmp(g_hist[g_hist_count - 1], line) == 0)
        return;

    if (g_hist_count >= HIST_MAX) {
        int i;
        free(g_hist[0]);
        for (i = 1; i < HIST_MAX; i++)
            g_hist[i - 1] = g_hist[i];
        g_hist_count = HIST_MAX - 1;
        g_hist[g_hist_count] = NULL;
    }

    copy = dupstr(line);
    if (!copy)
        return;
    g_hist[g_hist_count++] = copy;
}

static void history_prev(void)
{
    if (g_hist_count == 0)
        return;
    if (g_hist_pos == g_hist_count) {
        strncpy(g_hist_stash, g_input, sizeof(g_hist_stash) - 1);
        g_hist_stash[sizeof(g_hist_stash) - 1] = '\0';
    }
    if (g_hist_pos > 0) {
        g_hist_pos--;
        set_input(g_hist[g_hist_pos]);
    }
}

static void history_next(void)
{
    if (g_hist_pos < g_hist_count) {
        g_hist_pos++;
        if (g_hist_pos == g_hist_count)
            set_input(g_hist_stash);
        else
            set_input(g_hist[g_hist_pos]);
    }
}

static void input_insert(int ch)
{
    if (g_in_len + 1 >= sizeof(g_input))
        return;
    memmove(&g_input[g_in_cur + 1], &g_input[g_in_cur],
            g_in_len - g_in_cur + 1);
    g_input[g_in_cur] = (char)ch;
    g_in_len++;
    g_in_cur++;
}

static void input_backspace(void)
{
    if (g_in_cur == 0)
        return;
    memmove(&g_input[g_in_cur - 1], &g_input[g_in_cur],
            g_in_len - g_in_cur + 1);
    g_in_len--;
    g_in_cur--;
}

static void input_delete(void)
{
    if (g_in_cur >= g_in_len)
        return;
    memmove(&g_input[g_in_cur], &g_input[g_in_cur + 1],
            g_in_len - g_in_cur);
    g_in_len--;
}

/* ================================================================== */
/* layout and drawing                                                 */
/* ================================================================== */

static void layout(int rows, int cols)
{
    int split;

    g_geo.header_row = 0;
    g_geo.content_top = 1;
    g_geo.status_row = rows - 1;
    g_geo.input_row = rows - 2;
    g_geo.content_h = rows - 3; /* rows 1 .. rows-3 */
    if (g_geo.content_h < 1)
        g_geo.content_h = 1;

    g_geo.evo_top = 3; /* content_top + 2 (now line + rule) */
    g_geo.evo_h = g_geo.status_row - g_geo.evo_top;
    if (g_geo.evo_h < 1)
        g_geo.evo_h = 1;

    split = cols * 58 / 100;
    if (split < 26)
        split = 26;
    if (split > cols - 26)
        split = cols - 26;
    if (split < 12)
        split = cols / 2;
    if (split < 2)
        split = 2;
    if (split > cols - 2)
        split = cols - 2;

    g_geo.split = split;
    g_geo.left_text_w = split - 2;
    g_geo.right_text_w = cols - split - 1;
    if (g_geo.left_text_w < 1)
        g_geo.left_text_w = 1;
    if (g_geo.right_text_w < 1)
        g_geo.right_text_w = 1;
}

static void draw_text(int row, int col, int width, const char *s, size_t n,
                      chtype attr)
{
    size_t i;
    int limit;

    if (!s)
        return;
    limit = (int)n;
    if (limit > width)
        limit = width;
    for (i = 0; i < (size_t)limit; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c < 32 || c == 127)
            c = '?';
        mvaddch(row, col + (int)i, (chtype)c | attr);
    }
}

static void draw_cstr(int row, int col, int width, const char *s, chtype attr)
{
    draw_text(row, col, width, s, s ? strlen(s) : 0, attr);
}

static void draw_segs(int row0, int col0, int height, int width,
                      seglist_t *l, view_t *v)
{
    int total;
    int max_scroll;
    int r;

    total = (int)l->count;
    max_scroll = total - height;
    if (max_scroll < 0)
        max_scroll = 0;

    if (v->follow)
        v->scroll = max_scroll;
    if (v->scroll > max_scroll)
        v->scroll = max_scroll;
    if (v->scroll < 0)
        v->scroll = 0;

    for (r = 0; r < height; r++) {
        int idx = v->scroll + r;
        seg_t *sg;
        if (idx < 0 || idx >= total)
            break;
        sg = &l->v[idx];
        draw_text(row0 + r, col0, width, sg->s, sg->n, sg->attr);
    }
}

static void draw_input(void)
{
    int avail;
    size_t vs;
    size_t i;

    avail = g_geo.left_text_w - 5;
    if (avail < 1)
        avail = 1;

    vs = 0;
    if (g_in_cur >= (size_t)avail)
        vs = g_in_cur - (size_t)avail + 1;
    if (vs > g_in_len)
        vs = g_in_len;
    g_input_view_start = vs;

    if (g_geo.left_text_w >= 5)
        draw_cstr(g_geo.input_row, 1, 5, "joy> ", attr_pair(1, A_BOLD));

    if (g_geo.left_text_w > 5) {
        for (i = 0; i < (size_t)avail; i++) {
            size_t idx = vs + i;
            unsigned char c;
            if (idx >= g_in_len)
                break;
            c = (unsigned char)g_input[idx];
            if (c < 32 || c == 127)
                c = '?';
            mvaddch(g_geo.input_row, 1 + 5 + (int)i, (chtype)c | A_NORMAL);
        }
    }
}

static void draw_all(joy_vm_t *vm)
{
    int rows;
    int cols;
    int i;
    int r;
    char *cur;

    erase();
    getmaxyx(stdscr, rows, cols);

    if (rows < 8 || cols < 40) {
        mvaddstr(0, 0, "Terminal too small (need at least 40x8)");
        refresh();
        return;
    }

    layout(rows, cols);

    /* title bar */
    for (i = 0; i < cols; i++)
        mvaddch(0, i, (chtype)' ' | bar_attr());
    draw_cstr(0, 0, cols, " Joy REPL", bar_attr());
    if (g_geo.split < cols)
        draw_cstr(0, g_geo.split, cols - g_geo.split, " Stack evolution",
                  bar_attr());

    /* left pane: transcript */
    build_transcript_segs(g_geo.left_text_w);
    draw_segs(g_geo.content_top, 1, g_geo.content_h, g_geo.left_text_w,
              &g_seg_left, &g_view_left);

    /* left pane: input line */
    draw_input();

    /* right pane: current stack, pinned */
    cur = capture_stack(vm);
    if (g_geo.right_text_w > 7) {
        draw_cstr(g_geo.content_top, g_geo.split + 1, 5, "now: ",
                  attr_pair(3, A_BOLD));
        draw_cstr(g_geo.content_top, g_geo.split + 6, g_geo.right_text_w - 5,
                  cur, attr_pair(4, A_BOLD));
    } else {
        draw_cstr(g_geo.content_top, g_geo.split + 1, g_geo.right_text_w,
                  cur, attr_pair(4, A_BOLD));
    }
    free(cur);

    /* right pane: rule under the current stack */
    for (i = 0; i < g_geo.right_text_w; i++)
        mvaddch(g_geo.content_top + 1, g_geo.split + 1 + i,
                ACS_HLINE | attr_pair(7, A_NORMAL));

    /* right pane: evolution list */
    build_evo_segs(g_geo.right_text_w);
    draw_segs(g_geo.evo_top, g_geo.split + 1, g_geo.evo_h,
              g_geo.right_text_w, &g_seg_right, &g_view_right);

    /* vertical pane separator */
    for (r = g_geo.content_top; r <= g_geo.status_row; r++)
        mvaddch(r, g_geo.split - 1, ACS_VLINE | attr_pair(7, A_NORMAL));

    /* status bar */
    for (i = 0; i < cols; i++)
        mvaddch(g_geo.status_row, i, (chtype)' ' | bar_attr());
    if (g_focus == 0) {
        draw_cstr(g_geo.status_row, 0, cols,
                  " Enter:evaluate  Tab:stack pane  Up/Down:history"
                  "  PgUp/PgDn:scroll stack  Ctrl+C:quit",
                  bar_attr());
    } else {
        draw_cstr(g_geo.status_row, 0, cols,
                  " STACK PANE  Up/Down/PgUp/PgDn:scroll  Home/End:top/bottom"
                  "  Tab:input  Ctrl+C:quit",
                  bar_attr());
    }

    /* cursor */
    if (g_focus == 0) {
        int col = 1 + 5 + (int)(g_in_cur - g_input_view_start);
        int maxc = g_geo.left_text_w;
        if (col > maxc)
            col = maxc;
        if (col < 0)
            col = 0;
        move(g_geo.input_row, col);
        curs_set(1);
    } else {
        curs_set(0);
    }

    refresh();
}

/* ================================================================== */
/* evaluation                                                         */
/* ================================================================== */

static void submit_line(joy_vm_t *vm)
{
    char line[4096];
    joy_status_t st;
    char *snap;

    g_input[g_in_len] = '\0';
    if (g_in_len == 0)
        return;

    strncpy(line, g_input, sizeof(line) - 1);
    line[sizeof(line) - 1] = '\0';

    /* reset input line */
    g_in_len = 0;
    g_in_cur = 0;
    g_input[0] = '\0';

    transcript_add(T_CMD, "joy> %s", line);

    if (strcmp(line, "quit") == 0 || strcmp(line, "exit") == 0) {
        g_quit_requested = 1;
        return;
    }

    history_push(line);
    g_hist_pos = g_hist_count;

    st = joy_execute_string(vm, line);
    snap = capture_stack(vm);

    if (st != JOY_OK) {
        transcript_add(T_ERR, "Error: %s", joy_error_string(vm));
        /* transcript_add(T_NORMAL, "Stack: %s", snap); */
        evo_add("! ", line, snap, 1);
    } else {
        /* transcript_add(T_NORMAL, "Stack: %s", snap); */
        evo_add("> ", line, snap, 0);
    }
    free(snap);

    g_view_left.follow = 1;
    g_view_right.follow = 1;
}

static void handle_key(joy_vm_t *vm, int ch, int *quit)
{
    /* global keys */
    if (ch == 3) { /* Ctrl+C */
        *quit = 1;
        return;
    }
    if (ch == KEY_RESIZE)
        return;

    /* stack-pane navigation */
    if (g_focus == 1) {
        int page = g_geo.evo_h > 1 ? g_geo.evo_h : 1;
        if (ch == '\t') {
            g_focus = 0;
            return;
        }
        if (ch == KEY_UP) {
            g_view_right.follow = 0;
            g_view_right.scroll--;
            return;
        }
        if (ch == KEY_DOWN) {
            g_view_right.follow = 0;
            g_view_right.scroll++;
            return;
        }
        if (ch == KEY_PPAGE) {
            g_view_right.follow = 0;
            g_view_right.scroll -= page;
            return;
        }
        if (ch == KEY_NPAGE) {
            g_view_right.follow = 0;
            g_view_right.scroll += page;
            return;
        }
        if (ch == KEY_HOME) {
            g_view_right.follow = 0;
            g_view_right.scroll = 0;
            return;
        }
        if (ch == KEY_END) {
            g_view_right.follow = 1;
            return;
        }
        return;
    }

    /* input pane */
    if (ch == '\n' || ch == '\r' || ch == KEY_ENTER) {
        submit_line(vm);
        return;
    }
    if (ch == '\t') {
        g_focus = 1;
        return;
    }
    if (ch == KEY_BACKSPACE || ch == 8 || ch == 127) {
        input_backspace();
        return;
    }
    if (ch == KEY_DC || ch == 4) { /* Delete / Ctrl+D */
        input_delete();
        return;
    }
    if (ch == KEY_LEFT) {
        if (g_in_cur > 0)
            g_in_cur--;
        return;
    }
    if (ch == KEY_RIGHT) {
        if (g_in_cur < g_in_len)
            g_in_cur++;
        return;
    }
    if (ch == KEY_HOME || ch == 1) { /* Home / Ctrl+A */
        g_in_cur = 0;
        return;
    }
    if (ch == KEY_END || ch == 5) { /* End / Ctrl+E */
        g_in_cur = g_in_len;
        return;
    }
    if (ch == 21) { /* Ctrl+U: kill to start */
        memmove(&g_input[0], &g_input[g_in_cur], g_in_len - g_in_cur + 1);
        g_in_len -= g_in_cur;
        g_in_cur = 0;
        return;
    }
    if (ch == 11) { /* Ctrl+K: kill to end */
        g_in_len = g_in_cur;
        g_input[g_in_len] = '\0';
        return;
    }
    if (ch == KEY_UP) {
        history_prev();
        return;
    }
    if (ch == KEY_DOWN) {
        history_next();
        return;
    }
    if (ch == KEY_PPAGE) {
        g_view_right.follow = 0;
        g_view_right.scroll -= (g_geo.evo_h > 1 ? g_geo.evo_h : 1);
        return;
    }
    if (ch == KEY_NPAGE) {
        g_view_right.follow = 0;
        g_view_right.scroll += (g_geo.evo_h > 1 ? g_geo.evo_h : 1);
        return;
    }

    /* printable characters */
    if ((ch >= 32 && ch < 127) || (ch >= 128 && ch < KEY_MIN))
        input_insert(ch);
}

static void on_sigint(int sig)
{
    (void)sig;
    g_sigint = 1;
}

static void init_ui(void)
{
    initscr();
    cbreak();
    noecho();
    keypad(stdscr, TRUE);
    curs_set(1);
    init_colors();
    timeout(-1);
    signal(SIGINT, on_sigint);
}

static void shutdown_ui(void)
{
    if (!isendwin())
        endwin();
}

static void free_state(void)
{
    size_t i;

    for (i = 0; i < g_tr_count; i++)
        free(g_tr[i].text);
    free(g_tr);
    g_tr = NULL;
    g_tr_count = g_tr_cap = 0;

    for (i = 0; i < g_evo_count; i++) {
        free(g_evo[i].stmt);
        free(g_evo[i].stack);
    }
    free(g_evo);
    g_evo = NULL;
    g_evo_count = g_evo_cap = 0;

    for (i = 0; i < (size_t)g_hist_count; i++)
        free(g_hist[i]);
    g_hist_count = 0;

    free(g_seg_left.v);
    g_seg_left.v = NULL;
    g_seg_left.count = g_seg_left.cap = 0;
    free(g_seg_right.v);
    g_seg_right.v = NULL;
    g_seg_right.count = g_seg_right.cap = 0;
}

static void repl_loop(joy_vm_t *vm)
{
    int quit = 0;

    while (!quit && !g_sigint && !g_quit_requested) {
        int ch;

        draw_all(vm);
        ch = getch();
        if (ch == ERR) {
            if (g_sigint)
                break;
            continue;
        }
        handle_key(vm, ch, &quit);
    }
}

/* ================================================================== */
/* main                                                               */
/* ================================================================== */

int main(int argc, char **argv)
{
    jipc_mm_t *mm;
    joy_vm_t *vm;
    int i;

    mm = jipc_mm_create_default();
    if (!mm) {
        fprintf(stderr, "Failed to create memory manager\n");
        return 1;
    }

    vm = joy_create(mm);
    if (!vm) {
        fprintf(stderr, "Failed to create Joy VM\n");
        jipc_mm_destroy(mm);
        return 1;
    }

    init_ui();

    /* Load files from the command line, as the original CLI did */
    for (i = 1; i < argc; i++) {
        joy_status_t st = joy_load_file(vm, argv[i]);
        char *snap;

        if (st != JOY_OK) {
            char err[512];
            snprintf(err, sizeof(err), "Error loading %s: %s\n",
                     argv[i], joy_error_string(vm));
            shutdown_ui();
            fprintf(stderr, "%s", err);
            free_state();
            joy_destroy(vm);
            jipc_mm_destroy(mm);
            return 1;
        }

        snap = capture_stack(vm);
        transcript_add(T_INFO, "Loaded %s", argv[i]);
        /* transcript_add(T_NORMAL, "Stack: %s", snap); */
        evo_add("load ", argv[i], snap, 0);
        free(snap);
    }

    transcript_add(T_INFO, "Joy REPL - Type 'quit' to exit");
    transcript_add(T_INFO, "Enter Joy expressions to evaluate");
    transcript_add(T_NORMAL, "");

    repl_loop(vm);

    shutdown_ui();
    free_state();
    joy_destroy(vm);
    jipc_mm_destroy(mm);

    printf("Goodbye!\n");
    return 0;
}
