/* terminal.c -- the Editor's terminal panel. See terminal.h.
 *
 * THE COMMAND BACKEND
 *
 * The commands are the kernel's own: ss_run_command() from
 * kernel/apps/strangeshell/ss_cmds.c, which is the same entry point the
 * StrangeShell window uses. Every command in the scrollback really ran --
 * `uname`, `now`, `peek`, `absorb`, `enter`, `help`, the lot. Nothing here
 * pretends to be a shell.
 *
 * THE ONE THING THIS FILE NEEDS FROM THE SHELL, AND WHY IT IS A PROBLEM
 *
 * ss_cmds.c has exactly ONE output sink: a file-static g_out that ss_init()
 * installs. A command's output goes there and nowhere else. There is no
 * second sink, no way to give a command its own, and no way to read what a
 * command printed without taking the sink away from whoever has it.
 *
 * So this panel takes the sink. It does so lazily -- the first time a command
 * is actually run -- and it gives the sink back to the StrangeShell window
 * whenever that window opens, because the shell claims it in shell_open().
 * The consequence, stated plainly: a command run from HERE prints HERE, and
 * the StrangeShell window stops showing output for commands run from its own
 * prompt until it is reopened.
 *
 * The clean fix is three lines in ss_cmds.c that this agent does not own:
 * a second sink, or a ss_run_command_sink(line, fn) entry point that swaps
 * g_out for the duration of one command and puts it back afterwards. That is
 * the change to make, and it is reported rather than done.
 *
 * What is NOT done here, deliberately: a terminal that prints a fake prompt
 * and ignores what you type. That is worse than one that admits it is not
 * wired, because the first is a lie you only find out after typing a command
 * into it.
 */

#include "terminal.h"
#include "../strangeshell/ss_cmds.h"    
#include "../../lib/gfx/gfx.h"
#include "../../lib/libc/string.h"      /* strlen, strcmp */
#include "../../hw/kbd.h"               /* kbd_mod_ctrl */

 
static EdTerm *g_sink;

static void ed_term_out(const char *line) {
    if (g_sink) ed_term_push(g_sink, line);
}

static void ed_term_cpy(char *dst, int max, const char *src) {
    int i = 0;
    if (max <= 0) return;
    for (; src[i] && i < max - 1; i++) dst[i] = src[i];
    dst[i] = 0;
}

void ed_term_init(EdTerm *t) {
    if (!t) return;
    t->n = 0;
    t->top = 0;
    t->view = 0;
    t->focused = 0;
    t->claimed = 0;
    t->input[0] = 0;
    t->input_len = 0;
    t->hist_n = 0;
    t->hist_pos = -1;
    t->draft[0] = 0;
    t->draft_len = 0;
}

void ed_term_push(EdTerm *t, const char *line) {
    if (!t || !line) return;

    /* A control line. The shell's "clear" command emits one, and a terminal
     * that ignored it would leave the old scrollback on screen with a fresh
     * prompt under it. */
    if (line[0] == '\x01') {
        const char *cmd = line + 1;
        if (cmd[0] == 'C' || cmd[0] == 'c') {
            t->n = 0;
            t->top = 0;
        }
        return;
    }

     
    if (t->n >= ED_TERM_LINES) {
        for (int i = 1; i < ED_TERM_LINES; i++)
            for (int j = 0; j < ED_TERM_COLS; j++) t->lines[i - 1][j] = t->lines[i][j];
        t->n = ED_TERM_LINES - 1;
    }
    ed_term_cpy(t->lines[t->n], ED_TERM_COLS, line);
    t->n++;

     
    if (t->top >= t->n - 1) t->top = 0;
}

/* ---- running a command ---- */

int ed_term_run(EdTerm *t, const char *cmd) {
    if (!t || !cmd) return 0;

     
    while (*cmd == ' ' || *cmd == '\t') cmd++;
    if (!*cmd) return 0;

     
    char echo[ED_TERM_COLS];
    int k = 0;
    for (const char *p = "strange> "; *p && k < ED_TERM_COLS - 1; p++) echo[k++] = *p;
    for (const char *p = cmd; *p && k < ED_TERM_COLS - 1; p++) echo[k++] = *p;
    echo[k] = 0;
    ed_term_push(t, echo);

     
    g_sink = t;
    ss_init(ed_term_out);
    t->claimed = 1;

    int before = t->n;
    ss_run_command(cmd);
    return t->n - before;
}

/* ---- the history ---- */

static void ed_term_hist_push(EdTerm *t, const char *cmd) {
    if (!cmd[0]) return;
     
    if (t->hist_n > 0 && strcmp(t->hist[t->hist_n - 1], cmd) == 0) return;
    if (t->hist_n >= ED_TERM_HIST) {
        for (int i = 1; i < ED_TERM_HIST; i++)
            for (int j = 0; j < ED_TERM_INPUT; j++) t->hist[i - 1][j] = t->hist[i][j];
        t->hist_n = ED_TERM_HIST - 1;
    }
    ed_term_cpy(t->hist[t->hist_n], ED_TERM_INPUT, cmd);
    t->hist_n++;
}

static void ed_term_input_set(EdTerm *t, const char *s) {
    ed_term_cpy(t->input, ED_TERM_INPUT, s);
    t->input_len = (int)strlen(t->input);
}

static void ed_term_hist_prev(EdTerm *t) {
    if (t->hist_n == 0) return;
    if (t->hist_pos == -1) {
         
        ed_term_cpy(t->draft, ED_TERM_INPUT, t->input);
        t->draft_len = t->input_len;
        t->hist_pos = t->hist_n;
    }
    if (t->hist_pos > 0) t->hist_pos--;
    ed_term_input_set(t, t->hist[t->hist_pos]);
}

static void ed_term_hist_next(EdTerm *t) {
    if (t->hist_pos < 0) return;
    t->hist_pos++;
    if (t->hist_pos >= t->hist_n) {
        t->hist_pos = -1;
        ed_term_input_set(t, t->draft);
        return;
    }
    ed_term_input_set(t, t->hist[t->hist_pos]);
}

/* ---- drawing ---- */

#define ED_TERM_HEAD 16      /* the panel's header strip */

void ed_term_draw(EdTerm *t, int cx, int cy, int cw, int ch,
                  UINT32 bg, UINT32 fg, UINT32 dim, UINT32 accent) {
    if (!t) return;

    gfx_fill_rect(cx, cy, cw, ch, bg);

    /* The header. */
    gfx_fill_rect(cx, cy, cw, ED_TERM_HEAD, dim);
    gfx_draw_string("TERMINAL", cx + 6, cy + 4, accent);

    /* The scrollback. */
    int row_h = 12;
    int rows = (ch - ED_TERM_HEAD - row_h - 4) / row_h;
    if (rows < 1) rows = 1;
    t->view = rows;

    if (t->top > t->n - rows) t->top = t->n - rows;
    if (t->top < 0) t->top = 0;

    int y = cy + ED_TERM_HEAD + 2;
    for (int i = 0; i < rows; i++) {
        int idx = t->top + i;
        if (idx >= t->n) break;
        gfx_draw_string(t->lines[idx], cx + 6, y, fg);
        y += row_h;
    }

    if (t->n == 0) {
        gfx_draw_string("type a command and press Enter -- help lists them",
                        cx + 6, cy + ED_TERM_HEAD + 2, dim);
    }

     
    int iy = cy + ch - row_h - 2;
    gfx_fill_rect(cx, iy - 1, cw, row_h + 2, bg);
    gfx_draw_string("strange>", cx + 6, iy, accent);
    gfx_draw_string(t->input, cx + 6 + 8 * 9, iy, fg);

     
    static int blink = 0;
    blink = (blink + 1) % 40;
    if (blink < 22) {
        int cxp = cx + 6 + 8 * 9 + (int)strlen(t->input) * 9;
        gfx_fill_rect(cxp, iy, 7, 8, fg);
    }
}

/* ---- keys ---- */

int ed_term_key(EdTerm *t, EFI_INPUT_KEY *key) {
    if (!t || !key) return 0;

    if (key->UnicodeChar == 13) {
        char cmd[ED_TERM_INPUT];
        ed_term_cpy(cmd, ED_TERM_INPUT, t->input);
        ed_term_hist_push(t, cmd);
        t->input[0] = 0;
        t->input_len = 0;
        t->hist_pos = -1;
        t->draft[0] = 0;
        t->draft_len = 0;
        if (cmd[0]) ed_term_run(t, cmd);
        return 1;
    }

    if (key->UnicodeChar == 8) {
        if (t->input_len > 0) {
            t->input_len--;
            t->input[t->input_len] = 0;
        }
        return 1;
    }

    if (key->UnicodeChar == 0) {
        switch (key->ScanCode) {
        case 0x01: ed_term_hist_prev(t); return 1;      /* Up   */
        case 0x02: ed_term_hist_next(t); return 1;      /* Down */
        case 0x07:                                     /* PgUp */
            t->top -= 5;
            if (t->top < 0) t->top = 0;
            return 1;
        case 0x08:                                     /* PgDn */
            t->top += 5;
            if (t->top > t->n - 1) t->top = t->n - 1;
            if (t->top < 0) t->top = 0;
            return 1;
        default: return 1;
        }
    }

    if (key->UnicodeChar >= 32 && key->UnicodeChar < 127 &&
        t->input_len < ED_TERM_INPUT - 1) {
        t->input[t->input_len++] = (char)key->UnicodeChar;
        t->input[t->input_len] = 0;
        return 1;
    }
    return 1;
}
