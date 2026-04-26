#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <sys/stat.h>
#include <ncurses.h>

#define BLOCK      (4096 * 8)
#define ROW_BYTES  16
#define UNDO_MAX   4096

/* Column layout (zero-indexed):
 *  0-7   : "000000  "
 *  8-56  : hex bytes (16 × "HH " + 1 mid-gap after byte 7)
 *  57    : ACS_VLINE
 *  58-73 : ascii chars
 *  74    : ACS_VLINE
 *
 *  hex_x(n) = 8 + n*3 + (n>=8 ? 1 : 0)
 */
#define ASCII_SEP_L  57
#define ASCII_START  58
#define ASCII_SEP_R  74

#define PANEL_HEX   0
#define PANEL_ASCII 1

typedef enum { UNDO_EDIT, UNDO_INSERT, UNDO_DELETE } UndoKind;

typedef struct {
    UndoKind      kind;
    unsigned int  offset;
    unsigned char val;
} UndoEntry;

typedef struct {
    unsigned int  cursor;
    unsigned int  top;
    int           panel;
    int           nibble;       /* 0=high nibble, 1=low (hex panel) */
    int           dirty;
    int           quit_confirm;
    unsigned char find_pat[256];
    int           find_len;
    char          notice[64];   /* one-shot status bar message, cleared after render */
    UndoEntry     undo[UNDO_MAX];
    int           undo_top;
    int           undo_saved;   /* undo_top at last save */
} State;

static char *filename;

/* ── layout ─────────────────────────────────────────────────────── */

static int hex_x(int col)    { return 8 + col * 3 + (col >= 8 ? 1 : 0); }
static int view_rows(void)   { return LINES > 4 ? LINES - 4 : 1; }

/* ── scrolling ──────────────────────────────────────────────────── */

static void scroll_to_cursor(State *st)
{
    int          rows     = view_rows();
    unsigned int cur_line = st->cursor / ROW_BYTES;
    unsigned int top_line = st->top    / ROW_BYTES;

    if (cur_line < top_line)
        st->top = cur_line * ROW_BYTES;
    else if (cur_line >= top_line + (unsigned int)rows)
        st->top = (cur_line - (unsigned int)rows + 1) * ROW_BYTES;
}

static void clamp_cursor(State *st, unsigned int used)
{
    if (used == 0) st->cursor = 0;
    else if (st->cursor >= used) st->cursor = used - 1;
    scroll_to_cursor(st);
}

/* ── i/o ────────────────────────────────────────────────────────── */

static int save_to(char *buf, unsigned int used, const char *path)
{
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd < 0) return 0;
    int ok = ((unsigned int)write(fd, buf, used) == used);
    (void)close(fd);
    return ok;
}

/* ── find ───────────────────────────────────────────────────────── */

static int find_next(char *buf, unsigned int used, State *st, unsigned int from)
{
    if (st->find_len <= 0) return -1;
    for (unsigned int i = from; i + (unsigned int)st->find_len <= used; i++)
        if (memcmp(buf + i, st->find_pat, (size_t)st->find_len) == 0)
            return (int)i;
    return -1;
}

/* ── undo ───────────────────────────────────────────────────────── */

static void undo_push(State *st, UndoKind kind, unsigned int offset, unsigned char val)
{
    if (st->undo_top >= UNDO_MAX) return;
    st->undo[st->undo_top].kind   = kind;
    st->undo[st->undo_top].offset = offset;
    st->undo[st->undo_top].val    = val;
    st->undo_top++;
}

static void do_undo(State *st, char **pbuf, unsigned int *used, unsigned int *size)
{
    if (st->undo_top == 0) {
        mvprintw(LINES - 1, 0, " Nothing to undo. (press any key)");
        clrtoeol(); refresh(); getch();
        return;
    }

    UndoEntry e = st->undo[--st->undo_top];

    switch (e.kind) {
    case UNDO_EDIT:
        if (e.offset < *used)
            (*pbuf)[e.offset] = (char)e.val;
        st->cursor = e.offset;
        scroll_to_cursor(st);
        break;

    case UNDO_INSERT:
        if (e.offset < *used) {
            memmove(*pbuf + e.offset, *pbuf + e.offset + 1, *used - e.offset - 1);
            (*used)--;
        }
        clamp_cursor(st, *used);
        break;

    case UNDO_DELETE:
        if (*used >= *size) {
            *size += BLOCK;
            *pbuf  = realloc(*pbuf, *size);
            if (!*pbuf) { endwin(); exit(1); }
        }
        if (e.offset <= *used) {
            memmove(*pbuf + e.offset + 1, *pbuf + e.offset, *used - e.offset);
            (*pbuf)[e.offset] = (char)e.val;
            (*used)++;
            st->cursor = e.offset;
            scroll_to_cursor(st);
        }
        break;
    }

    st->nibble = 0;
    st->dirty  = (st->undo_top != st->undo_saved);
}

/* ── status-bar prompt ──────────────────────────────────────────── */

static int status_prompt(const char *prompt, char *out, int outmax)
{
    int plen = (int)strlen(prompt);
    int len  = 0;
    out[0]   = '\0';

    curs_set(1);
    move(LINES - 1, 0);
    clrtoeol();
    printw("%s", prompt);
    refresh();

    for (;;) {
        int ch = getch();
        if (ch == '\n' || ch == '\r') { out[len] = '\0'; curs_set(0); return len; }
        if (ch == 27)                 { curs_set(0); return -1; }
        if ((ch == KEY_BACKSPACE || ch == 127) && len > 0) {
            len--;
            out[len] = '\0';
            move(LINES - 1, plen + len);
            addch(' ');
            move(LINES - 1, plen + len);
        } else if (ch >= 32 && ch < 127 && len < outmax - 1) {
            out[len++] = (char)ch;
            out[len]   = '\0';
            addch((chtype)ch);
        }
        refresh();
    }
}

/* ── find / goto helpers ────────────────────────────────────────── */

static void parse_find_pattern(State *st, char *tmp)
{
    st->find_len = 0;
    char *tok = strtok(tmp, " ");
    while (tok && st->find_len < 256) {
        st->find_pat[st->find_len++] = (unsigned char)strtoul(tok, NULL, 16);
        tok = strtok(NULL, " ");
    }
}

static void show_not_found(void)
{
    mvprintw(LINES - 1, 0, " Not found. (press any key)");
    clrtoeol(); refresh(); getch();
}

static void do_find(char *buf, unsigned int used, State *st, char *tmp)
{
    if (status_prompt("Find (hex bytes, e.g. ff 0a): ", tmp, 512) > 0)
        parse_find_pattern(st, tmp);
    if (st->find_len > 0) {
        int found = find_next(buf, used, st, st->cursor);
        if (found < 0 && st->cursor > 0) {
            found = find_next(buf, used, st, 0);
            if (found >= 0) strcpy(st->notice, "(wrapped)");
        }
        if (found >= 0) { st->cursor = (unsigned int)found; st->nibble = 0; scroll_to_cursor(st); }
        else show_not_found();
    }
}

static void do_find_next(char *buf, unsigned int used, State *st)
{
    int found = find_next(buf, used, st, st->cursor + 1);
    if (found < 0) {
        found = find_next(buf, used, st, 0);
        if (found >= 0) strcpy(st->notice, "(wrapped)");
    }
    if (found >= 0) { st->cursor = (unsigned int)found; st->nibble = 0; scroll_to_cursor(st); }
    else show_not_found();
}

static void do_goto(State *st, unsigned int used, char *tmp)
{
    if (status_prompt("Go to offset (0x… or decimal): ", tmp, 512) > 0) {
        unsigned long off = (tmp[0] == '0' && (tmp[1] == 'x' || tmp[1] == 'X'))
            ? strtoul(tmp, NULL, 16) : strtoul(tmp, NULL, 10);
        if (used == 0 || off < used) {
            st->cursor = (unsigned int)off;
            st->nibble = 0;
            scroll_to_cursor(st);
        }
    }
}

/* ── save helpers ───────────────────────────────────────────────── */

static void save_commit(State *st, const char *path)
{
    /* called after a successful save: update filename and dirty state */
    if (path != filename) {
        free(filename);
        filename = strdup(path);
    }
    st->dirty      = 0;
    st->undo_saved = st->undo_top;
}

static void do_save(State *st, char **pbuf, unsigned int *used)
{
    char tmp[512];
    const char *path = filename;

    if (!path || !path[0]) {
        if (status_prompt("Save as: ", tmp, sizeof(tmp)) <= 0 || !tmp[0]) return;
        path = tmp;
    }
    if (save_to(*pbuf, *used, path))
        save_commit(st, path);
    else {
        mvprintw(LINES - 1, 0, " Save failed. (press any key)");
        clrtoeol(); refresh(); getch();
    }
}

static void do_save_as(State *st, char **pbuf, unsigned int *used)
{
    char tmp[512];
    if (status_prompt("Save as: ", tmp, sizeof(tmp)) <= 0 || !tmp[0]) return;
    if (save_to(*pbuf, *used, tmp))
        save_commit(st, tmp);
    else {
        mvprintw(LINES - 1, 0, " Save failed. (press any key)");
        clrtoeol(); refresh(); getch();
    }
}

/* ── render ─────────────────────────────────────────────────────── */

static const char HEX_CHARS[] = "0123456789abcdef";

static void render(State *st, char *buf, unsigned int used)
{
    int rows = view_rows();

    /* header */
    attron(A_BOLD);
    mvprintw(0, 0, " hexfriend \xe2\x80\x94 %s%s",
        filename ? filename : "(new)", st->dirty ? " [*]" : "");
    attroff(A_BOLD);
    {
        char sz[32];
        snprintf(sz, sizeof(sz), " %u bytes ", used);
        mvprintw(0, COLS - (int)strlen(sz), "%s", sz);
    }
    clrtoeol();

    /* separators */
    mvhline(1,         0, ACS_HLINE, COLS);
    mvhline(LINES - 2, 0, ACS_HLINE, COLS);

    /* hex / ascii rows */
    for (int row = 0; row < rows; row++) {
        unsigned int row_start = st->top + (unsigned int)(row * ROW_BYTES);
        move(row + 2, 0);
        clrtoeol();
        if (row_start >= used) continue;

        printw("%06x  ", row_start);

        for (int col = 0; col < ROW_BYTES; col++) {
            unsigned int off = row_start + (unsigned int)col;
            move(row + 2, hex_x(col));

            if (off >= used) {
                addch(' '); addch(' '); addch(' ');
            } else {
                unsigned char byte    = (unsigned char)buf[off];
                int           is_cur  = (off == st->cursor);
                int           hex_act = is_cur && st->panel == PANEL_HEX;
                int           hex_dim = is_cur && st->panel == PANEL_ASCII;

                if (hex_act && st->nibble == 0) attron(A_REVERSE);
                else if (hex_dim)               attron(A_UNDERLINE);
                addch((chtype)HEX_CHARS[(byte >> 4) & 0xf]);
                if (hex_act && st->nibble == 0) attroff(A_REVERSE);
                else if (hex_dim)               attroff(A_UNDERLINE);

                if (hex_act && st->nibble == 1) attron(A_REVERSE);
                else if (hex_dim)               attron(A_UNDERLINE);
                addch((chtype)HEX_CHARS[byte & 0xf]);
                if (hex_act && st->nibble == 1) attroff(A_REVERSE);
                else if (hex_dim)               attroff(A_UNDERLINE);

                addch(' ');
            }
            if (col == 7) addch(' '); /* mid-gap */
        }

        /* ascii panel */
        move(row + 2, ASCII_SEP_L);
        addch(ACS_VLINE);
        for (int col = 0; col < ROW_BYTES; col++) {
            unsigned int off    = row_start + (unsigned int)col;
            move(row + 2, ASCII_START + col);
            if (off >= used) { addch(' '); continue; }

            unsigned char byte    = (unsigned char)buf[off];
            int           is_cur  = (off == st->cursor);
            int           asc_act = is_cur && st->panel == PANEL_ASCII;
            int           asc_dim = is_cur && st->panel == PANEL_HEX;
            chtype        glyph   = isprint(byte) ? (chtype)byte : (chtype)'.';

            if (asc_act)      attron(A_REVERSE);
            else if (asc_dim) attron(A_UNDERLINE);
            addch(glyph);
            if (asc_act)      attroff(A_REVERSE);
            else if (asc_dim) attroff(A_UNDERLINE);
        }
        move(row + 2, ASCII_SEP_R);
        addch(ACS_VLINE);
    }

    /* status bar */
    if (!st->quit_confirm) {
        const char *hint = (st->panel == PANEL_HEX)
            ? "af:edit  i:ins  x:del  u:undo  /:find  n:next  g:goto  s:save  S:as  tab  q:quit"
            : "type:edit  del:del  ^Z:undo  ^F:find  ^N:next  ^G:goto  ^S:save  tab  ^Q:quit";
        mvprintw(LINES - 1, 0, " %s | 0x%06x | %s",
            st->panel == PANEL_HEX ? "HEX" : "ASC", st->cursor, hint);
        clrtoeol();
        if (st->notice[0]) {
            mvprintw(LINES - 1, COLS - (int)strlen(st->notice) - 1, "%s", st->notice);
            st->notice[0] = '\0';
        }
    }

    refresh();
}

/* ── tui main loop ──────────────────────────────────────────────── */

static void tui(char **pbuf, unsigned int *used, unsigned int *size)
{
    State st  = {0};
    char  tmp[512];

    initscr();
    noecho();
    cbreak();
    keypad(stdscr, TRUE);
    curs_set(0);

    for (;;) {
        render(&st, *pbuf, *used);
        int ch = getch();

        /* terminal resize */
        if (ch == KEY_RESIZE) {
            clear();
            scroll_to_cursor(&st);
            continue;
        }

        /* quit-confirm: any key except repeat-quit cancels */
        if (st.quit_confirm) {
            if (ch == 'q' || ch == 'Q' || ch == ('q' & 0x1f)) break;
            st.quit_confirm = 0;
            continue;
        }

        /* ── navigation: both panels ── */
        if (ch == KEY_LEFT) {
            if (st.panel == PANEL_HEX && st.nibble == 1) { st.nibble = 0; }
            else { st.nibble = 0; if (st.cursor > 0) st.cursor--; }
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_RIGHT) {
            if (st.panel == PANEL_HEX && st.nibble == 0) { st.nibble = 1; }
            else { st.nibble = 0; if (*used > 0 && st.cursor + 1 < *used) st.cursor++; }
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_UP) {
            st.nibble = 0;
            if (st.cursor >= (unsigned int)ROW_BYTES) st.cursor -= (unsigned int)ROW_BYTES;
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_DOWN) {
            st.nibble = 0;
            if (*used > 0 && st.cursor + ROW_BYTES < *used) st.cursor += ROW_BYTES;
            else if (*used > 0) st.cursor = *used - 1;
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_PPAGE) {
            st.nibble = 0;
            unsigned int step = (unsigned int)(view_rows() * ROW_BYTES);
            st.cursor = (st.cursor >= step) ? st.cursor - step : 0;
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_NPAGE) {
            st.nibble = 0;
            unsigned int step = (unsigned int)(view_rows() * ROW_BYTES);
            if (*used > 0 && st.cursor + step < *used) st.cursor += step;
            else if (*used > 0) st.cursor = *used - 1;
            scroll_to_cursor(&st); continue;
        }
        if (ch == KEY_HOME) { st.cursor = 0; st.top = 0; st.nibble = 0; continue; }
        if (ch == KEY_END)  {
            if (*used > 0) st.cursor = *used - 1;
            st.nibble = 0; scroll_to_cursor(&st); continue;
        }
        if (ch == '\t') {
            st.panel = (st.panel == PANEL_HEX) ? PANEL_ASCII : PANEL_HEX;
            st.nibble = 0; continue;
        }

        /* ── hex panel ── */
        if (st.panel == PANEL_HEX) {

            if (ch == 'q' || ch == 'Q') {
                if (st.dirty) {
                    mvprintw(LINES-1, 0, " Unsaved changes — press q again to quit.");
                    clrtoeol(); refresh(); st.quit_confirm = 1;
                } else break;

            } else if (ch == 's') {
                do_save(&st, pbuf, used);

            } else if (ch == 'S') {
                do_save_as(&st, pbuf, used);

            } else if (ch == 'u') {
                do_undo(&st, pbuf, used, size);

            } else if (ch == 'i') {
                if (*used >= *size) {
                    *size += BLOCK;
                    *pbuf  = realloc(*pbuf, *size);
                    if (!*pbuf) { endwin(); exit(1); }
                }
                undo_push(&st, UNDO_INSERT, st.cursor, 0);
                memmove(*pbuf + st.cursor + 1, *pbuf + st.cursor, *used - st.cursor);
                (*pbuf)[st.cursor] = 0;
                (*used)++;
                st.dirty = 1;

            } else if (ch == 'x' || ch == KEY_DC) {
                if (*used > 0) {
                    undo_push(&st, UNDO_DELETE, st.cursor, (unsigned char)(*pbuf)[st.cursor]);
                    memmove(*pbuf + st.cursor, *pbuf + st.cursor + 1, *used - st.cursor - 1);
                    (*used)--;
                    clamp_cursor(&st, *used);
                    st.dirty = 1;
                }

            } else if (ch == '/') {
                do_find(*pbuf, *used, &st, tmp);

            } else if (ch == 'n') {
                do_find_next(*pbuf, *used, &st);

            } else if (ch == 'g') {
                do_goto(&st, *used, tmp);

            } else if (ch == 'G') {
                if (*used > 0) st.cursor = *used - 1;
                st.nibble = 0; scroll_to_cursor(&st);

            } else {
                int digit = -1;
                if      (ch >= '0' && ch <= '9') digit = ch - '0';
                else if (ch >= 'a' && ch <= 'f') digit = ch - 'a' + 10;
                else if (ch >= 'A' && ch <= 'F') digit = ch - 'A' + 10;

                if (digit >= 0 && *used > 0) {
                    unsigned char *b = (unsigned char *)(*pbuf + st.cursor);
                    if (st.nibble == 0) {
                        undo_push(&st, UNDO_EDIT, st.cursor, *b);
                        *b = (unsigned char)((*b & 0x0f) | ((unsigned)digit << 4));
                        st.nibble = 1;
                    } else {
                        *b = (unsigned char)((*b & 0xf0) | (unsigned)digit);
                        st.nibble = 0;
                        if (st.cursor + 1 < *used) st.cursor++;
                        scroll_to_cursor(&st);
                    }
                    st.dirty = 1;
                }
            }

        /* ── ascii panel ── */
        } else {

            if (ch == ('q' & 0x1f)) {               /* Ctrl-Q */
                if (st.dirty) {
                    mvprintw(LINES-1, 0, " Unsaved changes — press Ctrl-Q again to quit.");
                    clrtoeol(); refresh(); st.quit_confirm = 1;
                } else break;

            } else if (ch == ('s' & 0x1f)) {         /* Ctrl-S */
                do_save(&st, pbuf, used);

            } else if (ch == ('z' & 0x1f)) {         /* Ctrl-Z */
                do_undo(&st, pbuf, used, size);

            } else if (ch == ('f' & 0x1f)) {         /* Ctrl-F */
                do_find(*pbuf, *used, &st, tmp);

            } else if (ch == ('n' & 0x1f)) {         /* Ctrl-N */
                do_find_next(*pbuf, *used, &st);

            } else if (ch == ('g' & 0x1f)) {         /* Ctrl-G */
                do_goto(&st, *used, tmp);

            } else if (ch == KEY_DC || ch == 127) {
                if (*used > 0) {
                    undo_push(&st, UNDO_DELETE, st.cursor, (unsigned char)(*pbuf)[st.cursor]);
                    memmove(*pbuf + st.cursor, *pbuf + st.cursor + 1, *used - st.cursor - 1);
                    (*used)--;
                    clamp_cursor(&st, *used);
                    st.dirty = 1;
                }

            } else if (ch >= 32 && ch < 127 && *used > 0) {
                undo_push(&st, UNDO_EDIT, st.cursor, (unsigned char)(*pbuf)[st.cursor]);
                (*pbuf)[st.cursor] = (char)ch;
                if (st.cursor + 1 < *used) st.cursor++;
                scroll_to_cursor(&st);
                st.dirty = 1;
            }
        }
    }

    endwin();
}

/* ── main ───────────────────────────────────────────────────────── */

static void fatal(const char *s)
{
    fprintf(stderr, "%s\n", s);
    exit(1);
}

int main(int argc, char *argv[])
{
    char         s[256];
    int          fd;
    char        *buffer;
    unsigned int size;
    unsigned int used;
    ssize_t      n = 0;
    int          new_file = 0;

    size   = BLOCK;
    used   = 0;
    buffer = malloc(size);
    if (!buffer) fatal("Out of memory.");

    if (argc > 1) {
        strncpy(s, argv[1], sizeof(s) - 1);
        s[sizeof(s) - 1] = '\0';
        new_file = (strcmp(s, "--new") == 0 || strcmp(s, "-n") == 0);
    } else {
        printf("File (Enter for new): ");
        if (fgets(s, sizeof(s), stdin) == NULL) fatal("No input.");
        s[strcspn(s, "\n")] = '\0';
        new_file = (s[0] == '\0');
    }

    if (new_file) {
        filename = NULL;
    } else {
        fd = open(s, O_RDONLY);
        if (fd == -1) fatal("Could not open file.");

        for (;;) {
            if (used == size) {
                size  += BLOCK;
                buffer = realloc(buffer, size);
                if (!buffer) fatal("Out of memory.");
            }
            n = read(fd, buffer + used, size - used);
            if (n <= 0) break;
            used += (unsigned int)n;
        }
        (void)close(fd);

        if (n < 0) fatal("Failed on read().");

        filename = strdup(s);
    }

    tui(&buffer, &used, &size);

    free(buffer);
    free(filename);
    return 0;
}
