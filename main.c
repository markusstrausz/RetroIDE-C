#define _CRT_SECURE_NO_WARNINGS
#define _WIN32_WINNT 0x0601
#define PDC_NCMOUSE 1

#include <curses.h>
#include <ctype.h>
#include <errno.h>
#include <io.h>
#include <math.h>
#include <process.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define MAX_DOCUMENTS 32
#define MAX_PATH_TEXT 4096
#define MAX_OUTPUT 24000
#define MAX_UNDO 32
#define MAX_DIAGNOSTICS 128
#define MAX_TREE_ROWS 512

enum {
    PAIR_EDITOR = 1,
    PAIR_KW = 2,
    PAIR_STR = 3,
    PAIR_COM = 4,
    PAIR_PRE = 5,
    PAIR_NUM = 6,
    PAIR_HEADER = 7,
    PAIR_MENU = 8,
    PAIR_TAB_ACT = 9,
    PAIR_TREE_ROOT = 10,
    PAIR_SHADOW = 11,
    PAIR_OUTPUT = 12,
    PAIR_SEP = 13,
    PAIR_ED_BORDER = 14,
    PAIR_ED_CTRL = 15,
    PAIR_SCROLLBAR = 16,
    PAIR_MENU_HOT = 17,
    PAIR_MENU_SEL = 18,
    PAIR_DLG_BORDER = 19,
    PAIR_DLG_CTRL = 20,
    PAIR_MENU_HOT_SEL = 21,
    PAIR_DLG_BTN = 22
};

enum {
    PANE_EDITOR = 0,
    PANE_OUTPUT = 1,
    PANE_PROJECT = 2
};

typedef struct {
    char *text;
    char *saved_text;
    size_t cursor;
    size_t selection_anchor;
    int selection_active;
    char *path;
    char *undo[MAX_UNDO];
    int undo_count;
    int undo_at;
} Document;

typedef struct {
    char *name;
    bool directory;
} FileEntry;

typedef struct {
    char path[MAX_PATH_TEXT];
    char name[256];
    int depth;
    int directory;
    int expanded;
} TreeRow;

typedef struct {
    int y, x, w, h;
    int min_x0, min_x1;
    int max_x0, max_x1;
    int cls_x0, cls_x1;
} PaneBox;

typedef struct {
    PaneBox project;
    PaneBox editor;
    PaneBox editor_left;
    PaneBox editor_right;
    PaneBox output;
    int sep_proj_x, sep_proj_y0, sep_proj_y1;
    int sep_split_x, sep_split_y0, sep_split_y1;
    int sep_out_y, sep_out_x0, sep_out_x1;
    int tab_x0[MAX_DOCUMENTS], tab_x1[MAX_DOCUMENTS];
    int menu_x0[4], menu_x1[4];
} LayoutGeom;

typedef struct {
    char path[MAX_PATH_TEXT];
    int line;
    int column;
    char severity[32];
    char message[512];
} BuildDiagnostic;

typedef struct {
    char path[MAX_PATH_TEXT];
    char label[MAX_PATH_TEXT];
} ExampleEntry;

typedef struct {
    Document documents[MAX_DOCUMENTS];
    int count;
    int active;
    int split;
    int split_left;
    int active_pane;
    int focus_area;
    int project_visible;
    int output_visible;
    int output_focus;
    int min_project;
    int min_editor;
    int min_output;
    int maximized_pane;
    int project_width;
    int split_width;
    int output_height;
    int output_scroll;
    int drag_mode;
    int active_menu;
    char project_root[MAX_PATH_TEXT];
    char expanded_dirs[128][MAX_PATH_TEXT];
    int expanded_count;
    TreeRow tree_rows[MAX_TREE_ROWS];
    int tree_count;
    int tree_selected;
    int tree_scroll;
    LayoutGeom geom;
    char output[MAX_OUTPUT];
    char fqbn[256];
    char port[128];
    int baud;
    int build_mode;
    char search[256];
    char replacement[256];
    char last_build[MAX_OUTPUT];
    BuildDiagnostic diagnostics[MAX_DIAGNOSTICS];
    int diagnostic_count;
} App;

static void set_message(App *app, const char *format, ...);
static int save_document(App *app, int save_as);
static int open_path(App *app, const char *path);

static char *duplicate_text(const char *text)
{
    size_t length = strlen(text) + 1;
    char *copy = (char *)malloc(length);
    if (copy)
        memcpy(copy, text, length);
    return copy;
}

static void set_message(App *app, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    vsnprintf(app->output, sizeof(app->output), format, args);
    va_end(args);
    app->output_scroll = 0;
}

static Document *active_document(App *app)
{
    return &app->documents[app->active];
}

static int is_dirty(const Document *doc)
{
    return strcmp(doc->text, doc->saved_text ? doc->saved_text : "") != 0;
}

static void init_document(Document *doc)
{
    memset(doc, 0, sizeof(*doc));
    doc->text = duplicate_text("");
    doc->saved_text = duplicate_text("");
    doc->undo[0] = duplicate_text("");
    doc->undo_count = 1;
    doc->undo_at = 0;
}

static void free_document(Document *doc)
{
    int i;
    free(doc->text);
    free(doc->saved_text);
    free(doc->path);
    for (i = 0; i < doc->undo_count; ++i)
        free(doc->undo[i]);
    memset(doc, 0, sizeof(*doc));
}

static void store_undo(Document *doc)
{
    int i;
    if (doc->undo_at + 1 < doc->undo_count) {
        for (i = doc->undo_at + 1; i < doc->undo_count; ++i)
            free(doc->undo[i]);
        doc->undo_count = doc->undo_at + 1;
    }
    if (doc->undo_count == MAX_UNDO) {
        free(doc->undo[0]);
        for (i = 1; i < doc->undo_count; ++i)
            doc->undo[i - 1] = doc->undo[i];
        --doc->undo_count;
        --doc->undo_at;
    }
    doc->undo[doc->undo_count] = duplicate_text(doc->text);
    if (doc->undo[doc->undo_count]) {
        doc->undo_at = doc->undo_count;
        ++doc->undo_count;
    }
}

static void restore_undo(Document *doc, int direction)
{
    int target = doc->undo_at + direction;
    char *copy;
    if (target < 0 || target >= doc->undo_count)
        return;
    copy = duplicate_text(doc->undo[target]);
    if (!copy)
        return;
    free(doc->text);
    doc->text = copy;
    doc->undo_at = target;
    doc->selection_active = 0;
    if (doc->cursor > strlen(doc->text))
        doc->cursor = strlen(doc->text);
}

static int replace_text(Document *doc, const char *text, size_t cursor)
{
    char *copy = duplicate_text(text);
    if (!copy)
        return 0;
    free(doc->text);
    doc->text = copy;
    doc->cursor = cursor <= strlen(copy) ? cursor : strlen(copy);
    return 1;
}

static int insert_bytes(Document *doc, const char *insert, size_t length)
{
    size_t old_length = strlen(doc->text);
    char *next = (char *)malloc(old_length + length + 1);
    if (!next)
        return 0;
    memcpy(next, doc->text, doc->cursor);
    memcpy(next + doc->cursor, insert, length);
    memcpy(next + doc->cursor + length, doc->text + doc->cursor,
           old_length - doc->cursor + 1);
    free(doc->text);
    doc->text = next;
    doc->cursor += length;
    return 1;
}

static void erase_range(Document *doc, size_t from, size_t to)
{
    size_t length = strlen(doc->text);
    if (from > to || to > length)
        return;
    memmove(doc->text + from, doc->text + to, length - to + 1);
    doc->cursor = from;
}

static chtype text_attribute(const Document *doc, size_t position, int pair)
{
    chtype attributes = pair ? COLOR_PAIR(pair) : 0;
    if (doc->selection_active) {
        size_t start = doc->selection_anchor < doc->cursor
            ? doc->selection_anchor : doc->cursor;
        size_t end = doc->selection_anchor > doc->cursor
            ? doc->selection_anchor : doc->cursor;
        if (position >= start && position < end)
            attributes |= A_REVERSE;
    }
    return attributes;
}

static void filename_only(const char *path, char *out, size_t size)
{
    const char *slash = strrchr(path, '\\');
    const char *other = strrchr(path, '/');
    const char *name = slash;
    if (!name || (other && other > name))
        name = other;
    snprintf(out, size, "%s", name ? name + 1 : path);
}

static int path_is_absolute(const char *path)
{
    return (isalpha((unsigned char)path[0]) && path[1] == ':')
        || (path[0] == '\\' && path[1] == '\\');
}

static char *absolute_path(const char *path)
{
    char *full = (char *)malloc(MAX_PATH_TEXT);
    DWORD length;
    if (!full)
        return NULL;
    length = GetFullPathNameA(path, MAX_PATH_TEXT, full, NULL);
    if (!length || length >= MAX_PATH_TEXT) {
        free(full);
        return NULL;
    }
    return full;
}

static void draw_shadow_rect(int y, int x, int height, int width)
{
    int max_y, max_x;
    getmaxyx(stdscr, max_y, max_x);
    attron(COLOR_PAIR(PAIR_SHADOW));
    for (int col = 0; col < 2; ++col) {
        if (x + width + col < max_x) {
            for (int r = 1; r <= height && y + r < max_y; ++r)
                mvaddch(y + r, x + width + col, ' ');
        }
    }
    if (y + height < max_y) {
        for (int c = 2; c <= width + 1 && x + c < max_x; ++c)
            mvaddch(y + height, x + c, ' ');
    }
    attroff(COLOR_PAIR(PAIR_SHADOW));
}

static void draw_green_button(WINDOW *win, int y, int x, const char *label)
{
    int len = (int)strlen(label);
    wattron(win, COLOR_PAIR(PAIR_DLG_BTN) | A_BOLD);
    mvwaddstr(win, y, x, label);
    wattroff(win, COLOR_PAIR(PAIR_DLG_BTN) | A_BOLD);
    wattron(win, COLOR_PAIR(PAIR_SHADOW));
    mvwaddch(win, y, x + len, ' ');
    for (int i = 1; i <= len; ++i)
        mvwaddch(win, y + 1, x + i, ' ');
    wattroff(win, COLOR_PAIR(PAIR_SHADOW));
}

static void draw_double_box_win(WINDOW *win, int height, int width, int border_pair,
                                int ctrl_pair, const char *title)
{
    wattron(win, COLOR_PAIR(border_pair) | A_BOLD);
    mvwaddstr(win, 0, 0, "\xE2\x95\x94"); /* ╔ */
    for (int i = 1; i < width - 1; ++i)
        mvwaddstr(win, 0, i, "\xE2\x95\x90"); /* ═ */
    mvwaddstr(win, 0, width - 1, "\xE2\x95\x97"); /* ╗ */
    for (int r = 1; r < height - 1; ++r) {
        mvwaddstr(win, r, 0, "\xE2\x95\x91"); /* ║ */
        mvwaddstr(win, r, width - 1, "\xE2\x95\x91");
    }
    mvwaddstr(win, height - 1, 0, "\xE2\x95\x9A"); /* ╚ */
    for (int i = 1; i < width - 1; ++i)
        mvwaddstr(win, height - 1, i, "\xE2\x95\x90");
    mvwaddstr(win, height - 1, width - 1, "\xE2\x95\x9D"); /* ╝ */

    if (width >= 8) {
        mvwaddstr(win, 0, 2, "[");
        wattroff(win, COLOR_PAIR(border_pair) | A_BOLD);
        wattron(win, COLOR_PAIR(ctrl_pair) | A_BOLD);
        mvwaddstr(win, 0, 3, "\xE2\x96\xA0"); /* ■ */
        wattroff(win, COLOR_PAIR(ctrl_pair) | A_BOLD);
        wattron(win, COLOR_PAIR(border_pair) | A_BOLD);
        mvwaddstr(win, 0, 4, "]");
    }
    if (title && title[0] && width > 14) {
        char centered[256];
        int max_t = width - 12;
        int tlen = (int)strlen(title);
        if (tlen > max_t) tlen = max_t;
        snprintf(centered, sizeof(centered), " %.*s ", tlen, title);
        int tx = (width - (int)strlen(centered)) / 2;
        if (tx < 6) tx = 6;
        mvwaddstr(win, 0, tx, centered);
    }
    wattroff(win, COLOR_PAIR(border_pair) | A_BOLD);
}

static void style_popup_window(WINDOW *popup, int y, int x, int height, int width, const char *title)
{
    wbkgd(popup, COLOR_PAIR(PAIR_MENU));
    werase(popup);
    draw_double_box_win(popup, height, width, PAIR_DLG_BORDER, PAIR_DLG_CTRL, title);
    draw_shadow_rect(y, x, height, width);
    wnoutrefresh(stdscr);
}

static void ascii_box(WINDOW *window)
{
    int rows, cols;
    getmaxyx(window, rows, cols);
    if (rows < 2 || cols < 2)
        return;
    mvwaddch(window, 0, 0, '+');
    mvwaddch(window, 0, cols - 1, '+');
    mvwaddch(window, rows - 1, 0, '+');
    mvwaddch(window, rows - 1, cols - 1, '+');
    mvwhline(window, 0, 1, '-', cols - 2);
    mvwhline(window, rows - 1, 1, '-', cols - 2);
    mvwvline(window, 1, 0, '|', rows - 2);
    mvwvline(window, 1, cols - 1, '|', rows - 2);
}

static void parent_directory(char *path)
{
    char *slash = strrchr(path, '\\');
    if (!slash)
        return;
    if (slash == path + 2 && isalpha((unsigned char)path[0]) && path[1] == ':')
        slash[1] = '\0';
    else
        *slash = '\0';
}

static int confirm_discard(Document *doc)
{
    int key;
    char title[256];
    char filename[200];
    filename_only(doc->path ? doc->path : "Unbenannt", filename, sizeof(filename));
    snprintf(title, sizeof(title), "%s wurde geaendert. Speichern?", filename);
    for (;;) {
        int rows, cols;
        getmaxyx(stdscr, rows, cols);
        int width = (int)strlen(title) + 8;
        int height = 7;
        int x, y;
        WINDOW *popup;
        if (width < 56)
            width = 56;
        if (width > cols - 3)
            width = cols - 3;
        x = (cols - width) / 2;
        y = (rows - height) / 2;
        popup = newwin(height, width, y, x);
        if (!popup)
            return 0;
        keypad(popup, TRUE);
        style_popup_window(popup, y, x, height, width, "Ungespeicherte Aenderungen");
        mvwaddnstr(popup, 2, 2, title, width - 4);
        draw_green_button(popup, 4, 2, " [J] Speichern ");
        draw_green_button(popup, 4, 19, " [N] Verwerfen ");
        draw_green_button(popup, 4, 36, " [Esc] Abbruch ");
        wnoutrefresh(popup);
        doupdate();
        key = wgetch(popup);
        if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK) {
                if (ev.y == y && ev.x >= x + 2 && ev.x <= x + 4) {
                    delwin(popup);
                    return 0;
                }
                if (ev.y == y + 4) {
                    if (ev.x >= x + 2 && ev.x <= x + 16) { delwin(popup); return 1; }
                    if (ev.x >= x + 19 && ev.x <= x + 33) { delwin(popup); return 2; }
                    if (ev.x >= x + 36 && ev.x <= x + 50) { delwin(popup); return 0; }
                }
            }
            delwin(popup);
            continue;
        }
        delwin(popup);
        if (key == 'j' || key == 'J' || key == 's' || key == 'S')
            return 1;
        if (key == 'n' || key == 'N' || key == 'v' || key == 'V')
            return 2;
        return 0;
    }
}

static int ask_line(const char *title, const char *initial, char *result, size_t capacity)
{
    int rows, cols, key, pos, length;
    WINDOW *popup;
    int width, y, x;
    getmaxyx(stdscr, rows, cols);
    width = cols < 74 ? cols - 3 : 72;
    if (width < 24)
        width = cols;
    y = (rows - 7) / 2;
    x = (cols - width) / 2;
    length = (int)strlen(initial);
    if ((size_t)length >= capacity)
        length = (int)capacity - 1;
    memcpy(result, initial, (size_t)length);
    result[length] = '\0';
    pos = length;
    popup = newwin(7, width, y, x);
    if (!popup)
        return 0;
    keypad(popup, TRUE);
    curs_set(1);
    for (;;) {
        int field_width = width - 4;
        int start = pos >= field_width ? pos - field_width + 1 : 0;
        style_popup_window(popup, y, x, 7, width, title);
        wattron(popup, COLOR_PAIR(PAIR_TAB_ACT));
        mvwhline(popup, 2, 2, ' ', field_width);
        mvwaddnstr(popup, 2, 2, result + start, field_width);
        wattroff(popup, COLOR_PAIR(PAIR_TAB_ACT));
        draw_green_button(popup, 4, 2, "  OK  ");
        draw_green_button(popup, 4, 12, " Abbruch ");
        wmove(popup, 2, 2 + pos - start);
        wnoutrefresh(popup);
        doupdate();
        key = wgetch(popup);
        if (key == 27 || key == 7) {
            delwin(popup);
            curs_set(0);
            return 0;
        }
        if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK) {
                if (ev.y == y && ev.x >= x + 2 && ev.x <= x + 4) {
                    delwin(popup); curs_set(0); return 0;
                }
                if (ev.y == y + 4 && ev.x >= x + 2 && ev.x <= x + 7) {
                    delwin(popup); curs_set(0); return 1;
                }
                if (ev.y == y + 4 && ev.x >= x + 12 && ev.x <= x + 20) {
                    delwin(popup); curs_set(0); return 0;
                }
            }
            continue;
        }
        if (key == '\n' || key == KEY_ENTER) {
            delwin(popup);
            curs_set(0);
            return 1;
        }
        if (key == KEY_LEFT && pos > 0)
            --pos;
        else if (key == KEY_RIGHT && pos < length)
            ++pos;
        else if (key == KEY_HOME)
            pos = 0;
        else if (key == KEY_END)
            pos = length;
        else if ((key == KEY_BACKSPACE || key == 8 || key == 127) && pos > 0) {
            memmove(result + pos - 1, result + pos, (size_t)(length - pos + 1));
            --pos;
            --length;
        } else if (key >= 32 && key <= 255 && (size_t)length + 1 < capacity) {
            memmove(result + pos + 1, result + pos, (size_t)(length - pos + 1));
            result[pos++] = (char)key;
            ++length;
        }
    }
}

static int choose_item(const char *title, char **items, int count)
{
    int rows, cols, selected = 0, key, offset = 0;
    int height, width, y, x;
    WINDOW *popup;
    if (count <= 0)
        return -1;
    getmaxyx(stdscr, rows, cols);
    height = rows < 20 ? rows - 3 : 18;
    width = cols < 76 ? cols - 3 : 72;
    if (height < 6 || width < 24)
        return -1;
    y = (rows - height) / 2;
    x = (cols - width) / 2;
    popup = newwin(height, width, y, x);
    if (!popup)
        return -1;
    keypad(popup, TRUE);
    for (;;) {
        int i, visible = height - 5;
        style_popup_window(popup, y, x, height, width, title);
        if (selected < offset)
            offset = selected;
        if (selected >= offset + visible)
            offset = selected - visible + 1;
        for (i = 0; i < visible && offset + i < count; ++i) {
            int row = i + 1;
            if (offset + i == selected)
                wattron(popup, COLOR_PAIR(PAIR_MENU_SEL) | A_BOLD);
            mvwhline(popup, row, 2, ' ', width - 4);
            mvwaddnstr(popup, row, 2, items[offset + i], width - 4);
            if (offset + i == selected)
                wattroff(popup, COLOR_PAIR(PAIR_MENU_SEL) | A_BOLD);
        }
        draw_green_button(popup, height - 3, 2, "  OK  ");
        draw_green_button(popup, height - 3, 12, " Abbruch ");
        mvwaddnstr(popup, height - 3, 25, "Pfeile/Maus  Enter  Esc", width - 27);
        wnoutrefresh(popup);
        doupdate();
        key = wgetch(popup);
        if (key == 27 || key == 7) {
            delwin(popup);
            return -1;
        }
        if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK) {
                if (ev.y == y && ev.x >= x + 2 && ev.x <= x + 4) {
                    delwin(popup); return -1;
                }
                if (ev.bstate & BUTTON4_PRESSED) {
                    if (selected > 0) --selected;
                } else if (ev.bstate & BUTTON5_PRESSED) {
                    if (selected + 1 < count) ++selected;
                } else if (ev.y == y + height - 3) {
                    if (ev.x >= x + 2 && ev.x <= x + 7) { delwin(popup); return selected; }
                    if (ev.x >= x + 12 && ev.x <= x + 20) { delwin(popup); return -1; }
                } else if (ev.y >= y + 1 && ev.y < y + 1 + visible && ev.x > x && ev.x < x + width - 1) {
                    int idx = offset + (ev.y - (y + 1));
                    if (idx < count) {
                        if (idx == selected && (ev.bstate & (BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED | BUTTON1_RELEASED))) {
                            delwin(popup);
                            return selected;
                        }
                        selected = idx;
                    }
                }
            }
            continue;
        }
        if (key == KEY_UP && selected > 0)
            --selected;
        else if (key == KEY_DOWN && selected + 1 < count)
            ++selected;
        else if (key == KEY_PPAGE)
            selected = selected > visible ? selected - visible : 0;
        else if (key == KEY_NPAGE)
            selected = selected + visible < count ? selected + visible : count - 1;
        else if (key == '\n' || key == KEY_ENTER) {
            delwin(popup);
            return selected;
        }
    }
}

static void about_popup_c(void)
{
    int rows, cols, width = 68, height = 14, y, x, key;
    WINDOW *popup;
    getmaxyx(stdscr, rows, cols);
    if (width > cols - 3) width = cols - 3;
    if (height > rows - 3) height = rows - 3;
    y = (rows - height) / 2;
    x = (cols - width) / 2;
    popup = newwin(height, width, y, x);
    if (!popup)
        return;
    keypad(popup, TRUE);
    style_popup_window(popup, y, x, height, width, "About");
    mvwaddnstr(popup, 2, 2, "RetroIDE-C verbindet den textbasierten Stil klassischer", width - 4);
    mvwaddnstr(popup, 3, 2, "Entwicklungsumgebungen mit moderner Arduino-/C++-Entwicklung.", width - 4);
    mvwaddnstr(popup, 5, 2, "C/C++ und Arduino-Sketches bearbeiten, kompilieren, hochladen", width - 4);
    mvwaddnstr(popup, 6, 2, "und serielle Daten anzeigen - alles in einem Terminal.", width - 4);
    mvwaddnstr(popup, 8, 2, "Direkter Compiler-Aufruf (avr-gcc/avrdude, gcc/clang)", width - 4);
    mvwaddnstr(popup, 9, 2, "ohne Arduino CLI oder optional ueber die Arduino CLI.", width - 4);
    draw_green_button(popup, height - 3, (width - 10) / 2, "    OK    ");
    wnoutrefresh(popup);
    doupdate();
    for (;;) {
        key = wgetch(popup);
        if (key == '\n' || key == KEY_ENTER || key == 27 || key == ' ')
            break;
        if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK)
                break;
        }
    }
    delwin(popup);
}

static int list_directory(const char *directory, FileEntry **entries_out)
{
    WIN32_FIND_DATAA data;
    char pattern[MAX_PATH_TEXT];
    HANDLE search;
    FileEntry *entries = NULL;
    int count = 0, capacity = 0;
    snprintf(pattern, sizeof(pattern), "%s\\*", directory);
    search = FindFirstFileA(pattern, &data);
    if (search == INVALID_HANDLE_VALUE)
        return -1;
    do {
        FileEntry *next;
        if (strcmp(data.cFileName, ".") == 0 || strcmp(data.cFileName, "..") == 0)
            continue;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)
            continue;
        if (count == capacity) {
            capacity = capacity ? capacity * 2 : 32;
            next = (FileEntry *)realloc(entries, (size_t)capacity * sizeof(*entries));
            if (!next)
                break;
            entries = next;
        }
        entries[count].name = duplicate_text(data.cFileName);
        entries[count].directory = (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (entries[count].name)
            ++count;
    } while (FindNextFileA(search, &data));
    FindClose(search);
    *entries_out = entries;
    return count;
}

static void free_entries(FileEntry *entries, int count)
{
    int i;
    for (i = 0; i < count; ++i)
        free(entries[i].name);
    free(entries);
}

static int compare_entry(const void *left, const void *right)
{
    const FileEntry *a = (const FileEntry *)left;
    const FileEntry *b = (const FileEntry *)right;
    if (a->directory != b->directory)
        return b->directory - a->directory;
    return _stricmp(a->name, b->name);
}

static char *file_picker(const char *start_directory, int save_as, const char *initial)
{
    char current[MAX_PATH_TEXT];
    char title[80];
    FileEntry *entries = NULL;
    int count = 0, i, selected = 0, offset = 0, key;
    int rows, cols, height, width, y, x;
    WINDOW *popup;
    char *result = NULL;
    char **labels = NULL;
    snprintf(current, sizeof(current), "%s", start_directory);
    snprintf(title, sizeof(title), "%s", save_as ? "Speichern unter" : "Datei oeffnen");
    getmaxyx(stdscr, rows, cols);
    height = rows < 23 ? rows - 3 : 20;
    width = cols < 72 ? cols - 3 : 68;
    if (height < 10 || width < 32)
        return NULL;
    y = (rows - height) / 2;
    x = (cols - width) / 2;
    popup = newwin(height, width, y, x);
    if (!popup)
        return NULL;
    keypad(popup, TRUE);
    for (;;) {
        char chosen[MAX_PATH_TEXT];
        int visible = height - 9;
        free_entries(entries, count > 0 ? count : 0);
        count = list_directory(current, &entries);
        if (count < 0) {
            beep();
            delwin(popup);
            return NULL;
        }
        if (count > 1)
            qsort(entries, (size_t)count, sizeof(*entries), compare_entry);
        labels = (char **)calloc((size_t)count + 1, sizeof(char *));
        if (!labels) {
            free_entries(entries, count);
            delwin(popup);
            return NULL;
        }
        labels[0] = duplicate_text("`-- [..] ..");
        for (i = 0; i < count; ++i) {
            size_t length = strlen(entries[i].name) + 12;
            labels[i + 1] = (char *)malloc(length);
            if (labels[i + 1])
                snprintf(labels[i + 1], length, "%s%s", entries[i].directory ? "[+] " : "    ",
                         entries[i].name);
        }
        style_popup_window(popup, y, x, height, width, title);
        wattron(popup, COLOR_PAIR(PAIR_MENU_HOT) | A_BOLD);
        mvwaddnstr(popup, 1, 2, current, width - 4);
        wattroff(popup, COLOR_PAIR(PAIR_MENU_HOT) | A_BOLD);
        if (selected > count)
            selected = count;
        if (selected < offset)
            offset = selected;
        if (selected >= offset + visible)
            offset = selected - visible + 1;
        for (i = 0; i < visible && offset + i <= count; ++i) {
            int item = offset + i;
            if (item == selected)
                wattron(popup, COLOR_PAIR(PAIR_MENU_SEL) | A_BOLD);
            mvwhline(popup, i + 2, 2, ' ', width - 4);
            mvwaddnstr(popup, i + 2, 2, labels[item] ? labels[item] : "", width - 4);
            if (item == selected)
                wattroff(popup, COLOR_PAIR(PAIR_MENU_SEL) | A_BOLD);
        }
        mvwaddstr(popup, height - 6, 2, "Dateiname oder Pfad:");
        wattron(popup, COLOR_PAIR(PAIR_TAB_ACT));
        mvwhline(popup, height - 5, 2, ' ', width - 4);
        mvwaddnstr(popup, height - 5, 2, initial ? initial : "", width - 4);
        wattroff(popup, COLOR_PAIR(PAIR_TAB_ACT));
        mvwaddnstr(popup, height - 4, 2, "Enter: Auswahl  F2: Pfad eingeben  Esc: Abbruch", width - 4);
        draw_green_button(popup, height - 3, 2, save_as ? " Speichern " : "  Oeffnen  ");
        draw_green_button(popup, height - 3, 16, " Pfad F2 ");
        draw_green_button(popup, height - 3, 28, " Abbrechen ");
        wnoutrefresh(popup);
        doupdate();
        key = wgetch(popup);
        if (key == 27 || key == 7)
            goto picker_done;
        if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK) {
                if (ev.y == y && ev.x >= x + 2 && ev.x <= x + 4)
                    goto picker_done;
                if (ev.bstate & BUTTON4_PRESSED) {
                    if (selected > 0) --selected;
                } else if (ev.bstate & BUTTON5_PRESSED) {
                    if (selected < count) ++selected;
                } else if (ev.y == y + height - 3) {
                    if (ev.x >= x + 2 && ev.x <= x + 12) key = '\n';
                    else if (ev.x >= x + 16 && ev.x <= x + 24) key = KEY_F(2);
                    else if (ev.x >= x + 28 && ev.x <= x + 38) goto picker_done;
                } else if (ev.y >= y + 2 && ev.y < y + 2 + visible && ev.x > x && ev.x < x + width - 1) {
                    int idx = offset + (ev.y - (y + 2));
                    if (idx <= count) {
                        if (idx == selected) key = '\n';
                        else selected = idx;
                    }
                }
            }
        }
        if (key == KEY_UP && selected > 0)
            --selected;
        else if (key == KEY_DOWN && selected < count)
            ++selected;
        else if (key == KEY_F(2)) {
            if (ask_line("Dateiname oder vollstaendiger Pfad", initial ? initial : "",
                         chosen, sizeof(chosen))) {
                char candidate[MAX_PATH_TEXT];
                DWORD attributes;
                if (!path_is_absolute(chosen)) {
                    snprintf(candidate, sizeof(candidate), "%s\\%s", current, chosen);
                } else {
                    snprintf(candidate, sizeof(candidate), "%s", chosen);
                }
                attributes = GetFileAttributesA(candidate);
                if (attributes != INVALID_FILE_ATTRIBUTES
                    && (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                    char *full = absolute_path(candidate);
                    if (full) {
                        snprintf(current, sizeof(current), "%s", full);
                        free(full);
                        selected = offset = 0;
                    }
                } else if (save_as || (attributes != INVALID_FILE_ATTRIBUTES
                                       && !(attributes & FILE_ATTRIBUTE_DIRECTORY))) {
                    result = absolute_path(candidate);
                    goto picker_done;
                } else {
                    beep();
                }
            }
        } else if (key == '\n' || key == KEY_ENTER) {
            if (selected == 0) {
                char *slash = strrchr(current, '\\');
                if (slash == current + 2)
                    slash[1] = '\0';
                else if (slash && slash > current + 2)
                    *slash = '\0';
                selected = offset = 0;
            } else {
                FileEntry *entry = &entries[selected - 1];
                char candidate[MAX_PATH_TEXT];
                snprintf(candidate, sizeof(candidate), "%s\\%s", current, entry->name);
                if (entry->directory) {
                    snprintf(current, sizeof(current), "%s", candidate);
                    selected = offset = 0;
                } else if (!save_as) {
                    result = absolute_path(candidate);
                    goto picker_done;
                } else if (ask_line("Dateiname zum Speichern", entry->name,
                                    chosen, sizeof(chosen))) {
                    snprintf(candidate, sizeof(candidate), "%s\\%s", current, chosen);
                    result = absolute_path(candidate);
                    goto picker_done;
                }
            }
        }
        for (i = 0; i <= count; ++i)
            free(labels[i]);
        free(labels);
        labels = NULL;
    }
picker_done:
    if (labels) {
        for (i = 0; i <= count; ++i)
            free(labels[i]);
        free(labels);
    }
    free_entries(entries, count > 0 ? count : 0);
    delwin(popup);
    return result;
}

static int read_file(const char *path, char **text_out)
{
    FILE *file = fopen(path, "rb");
    long length;
    char *text;
    if (!file)
        return 0;
    if (fseek(file, 0, SEEK_END) != 0 || (length = ftell(file)) < 0
        || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return 0;
    }
    text = (char *)malloc((size_t)length + 1);
    if (!text) {
        fclose(file);
        return 0;
    }
    if (fread(text, 1, (size_t)length, file) != (size_t)length) {
        free(text);
        fclose(file);
        return 0;
    }
    fclose(file);
    text[length] = '\0';
    if (length >= 3 && (unsigned char)text[0] == 0xef
        && (unsigned char)text[1] == 0xbb && (unsigned char)text[2] == 0xbf)
        memmove(text, text + 3, (size_t)length - 2);
    for (long i = 0; text[i]; ++i) {
        if (text[i] == '\r' && text[i + 1] == '\n')
            memmove(text + i, text + i + 1, strlen(text + i));
    }
    *text_out = text;
    return 1;
}

static int save_to_path(Document *doc, const char *path)
{
    char *path_copy = duplicate_text(path);
    char *saved_copy = duplicate_text(doc->text);
    FILE *file;
    const char *cursor = doc->text;
    if (!path_copy || !saved_copy) {
        free(path_copy);
        free(saved_copy);
        return 0;
    }
    file = fopen(path, "wb");
    if (!file) {
        free(path_copy);
        free(saved_copy);
        return 0;
    }
    while (*cursor) {
        if (*cursor == '\n')
            fputc('\r', file);
        fputc((unsigned char)*cursor++, file);
    }
    if (fclose(file) != 0) {
        free(path_copy);
        free(saved_copy);
        return 0;
    }
    free(doc->path);
    free(doc->saved_text);
    doc->path = path_copy;
    doc->saved_text = saved_copy;
    return 1;
}

static int is_dir_expanded(const App *app, const char *path)
{
    for (int i = 0; i < app->expanded_count; ++i) {
        if (_stricmp(app->expanded_dirs[i], path) == 0)
            return 1;
    }
    return 0;
}

static void toggle_tree_dir(App *app, const char *path, int expand)
{
    int idx = -1;
    for (int i = 0; i < app->expanded_count; ++i) {
        if (_stricmp(app->expanded_dirs[i], path) == 0) {
            idx = i;
            break;
        }
    }
    if (expand && idx < 0 && app->expanded_count < 128) {
        snprintf(app->expanded_dirs[app->expanded_count++], MAX_PATH_TEXT, "%s", path);
    } else if (!expand && idx >= 0) {
        memmove(app->expanded_dirs[idx], app->expanded_dirs[idx + 1],
                (size_t)(app->expanded_count - idx - 1) * sizeof(app->expanded_dirs[0]));
        --app->expanded_count;
    }
}

static void append_tree_dir(App *app, const char *dir, int depth)
{
    FileEntry *entries = NULL;
    int count = list_directory(dir, &entries);
    if (count <= 0) {
        if (entries) free_entries(entries, count);
        return;
    }
    qsort(entries, (size_t)count, sizeof(*entries), compare_entry);
    for (int i = 0; i < count && app->tree_count < MAX_TREE_ROWS; ++i) {
        TreeRow *row = &app->tree_rows[app->tree_count++];
        snprintf(row->path, sizeof(row->path), "%s\\%s", dir, entries[i].name);
        snprintf(row->name, sizeof(row->name), "%s", entries[i].name);
        row->depth = depth;
        row->directory = entries[i].directory ? 1 : 0;
        row->expanded = row->directory ? is_dir_expanded(app, row->path) : 0;
        if (row->directory && row->expanded && depth < 8)
            append_tree_dir(app, row->path, depth + 1);
    }
    free_entries(entries, count);
}

static void rebuild_project_tree(App *app)
{
    app->tree_count = 0;
    if (!app->project_root[0])
        GetCurrentDirectoryA(sizeof(app->project_root), app->project_root);
    append_tree_dir(app, app->project_root, 0);
    if (app->tree_selected >= app->tree_count)
        app->tree_selected = app->tree_count > 0 ? app->tree_count - 1 : 0;
    if (app->tree_selected < 0)
        app->tree_selected = 0;
}

static void update_project_root(App *app, const char *file_path)
{
    char dir[MAX_PATH_TEXT];
    size_t root_len;
    if (!file_path || !file_path[0])
        return;
    snprintf(dir, sizeof(dir), "%s", file_path);
    parent_directory(dir);
    root_len = strlen(app->project_root);
    if (root_len == 0
        || _strnicmp(dir, app->project_root, root_len) != 0
        || (dir[root_len] != '\0' && dir[root_len] != '\\')) {
        snprintf(app->project_root, sizeof(app->project_root), "%s", dir);
        app->expanded_count = 0;
        app->tree_selected = 0;
        app->tree_scroll = 0;
    }
    rebuild_project_tree(app);
}

static void activate_tree_row(App *app, int index)
{
    if (index < 0 || index >= app->tree_count)
        return;
    app->tree_selected = index;
    TreeRow *row = &app->tree_rows[index];
    if (row->directory) {
        toggle_tree_dir(app, row->path, !row->expanded);
        rebuild_project_tree(app);
    } else {
        open_path(app, row->path);
    }
}

static int save_document(App *app, int save_as)
{
    Document *doc = active_document(app);
    char current[MAX_PATH_TEXT];
    char directory[MAX_PATH_TEXT];
    char *path;
    if (save_as || !doc->path) {
        if (doc->path)
            snprintf(current, sizeof(current), "%s", doc->path);
        else
            current[0] = '\0';
        if (doc->path) {
            snprintf(directory, sizeof(directory), "%s", doc->path);
            if (strrchr(directory, '\\'))
                parent_directory(directory);
            else
                GetCurrentDirectoryA(sizeof(directory), directory);
        } else {
            GetCurrentDirectoryA(sizeof(directory), directory);
        }
        path = file_picker(directory, 1, current[0] ? current : NULL);
        if (!path)
            return 0;
    } else {
        path = duplicate_text(doc->path);
    }
    if (!path)
        return 0;
    if (save_as && GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES
        && (!doc->path || _stricmp(path, doc->path) != 0)) {
        char *choices[] = {"Abbrechen", "Ja, ueberschreiben"};
        int answer = choose_item("Datei existiert bereits", choices, 2);
        if (answer != 1) {
            free(path);
            return 0;
        }
    }
    if (save_to_path(doc, path)) {
        update_project_root(app, path);
        set_message(app, "Gespeichert: %s", path);
        free(path);
        return 1;
    }
    set_message(app, "Speichern fehlgeschlagen: %s", strerror(errno));
    free(path);
    return 0;
}

static int open_path(App *app, const char *path)
{
    int i;
    char *full = absolute_path(path);
    char *text = NULL;
    char *saved_copy;
    char *undo_copy;
    Document *doc;
    if (!full)
        return 0;
    for (i = 0; i < app->count; ++i) {
        if (app->documents[i].path && _stricmp(app->documents[i].path, full) == 0) {
            app->active = i;
            free(full);
            set_message(app, "Datei ist bereits in einem Reiter geoeffnet.");
            return 1;
        }
    }
    if (!read_file(full, &text)) {
        set_message(app, "Datei konnte nicht gelesen werden: %s", full);
        free(full);
        return 0;
    }
    saved_copy = duplicate_text(text);
    undo_copy = duplicate_text(text);
    if (!saved_copy || !undo_copy) {
        free(saved_copy);
        free(undo_copy);
        free(full);
        free(text);
        set_message(app, "Nicht genug Arbeitsspeicher zum Oeffnen.");
        return 0;
    }
    if (app->count == MAX_DOCUMENTS) {
        free(full);
        free(text);
        free(saved_copy);
        free(undo_copy);
        set_message(app, "Maximal %d Reiter erlaubt.", MAX_DOCUMENTS);
        return 0;
    }
    if (app->count == 1 && app->documents[0].path == NULL
        && app->documents[0].text[0] == '\0') {
        doc = &app->documents[0];
        free_document(doc);
    } else {
        doc = &app->documents[app->count++];
    }
    init_document(doc);
    free(doc->text);
    doc->text = text;
    free(doc->saved_text);
    doc->saved_text = saved_copy;
    doc->cursor = 0;
    doc->selection_active = 0;
    free(doc->path);
    doc->path = full;
    free(doc->undo[0]);
    doc->undo[0] = undo_copy;
    doc->undo_count = 1;
    doc->undo_at = 0;
    app->active = (int)(doc - app->documents);
    app->split_left = app->active;
    app->focus_area = PANE_EDITOR;
    app->output_focus = 0;
    app->min_editor = 0;
    if (app->maximized_pane != 0 && app->maximized_pane != 2)
        app->maximized_pane = 0;
    update_project_root(app, full);
    set_message(app, "Geoeffnet: %s", path);
    return 1;
}

static int open_dialog(App *app)
{
    char cwd[MAX_PATH_TEXT];
    char *path;
    Document *doc = active_document(app);
    if (doc->path) {
        snprintf(cwd, sizeof(cwd), "%s", doc->path);
        parent_directory(cwd);
    } else {
        GetCurrentDirectoryA(sizeof(cwd), cwd);
    }
    path = file_picker(cwd, 0, NULL);
    if (!path)
        return 0;
    open_path(app, path);
    free(path);
    return 1;
}

static void new_document(App *app)
{
    if (app->count >= MAX_DOCUMENTS) {
        set_message(app, "Maximal %d Reiter erlaubt.", MAX_DOCUMENTS);
        return;
    }
    init_document(&app->documents[app->count]);
    app->active = app->count++;
    app->split_left = app->active;
    set_message(app, "Neuer Reiter. F8 speichert die Datei.");
}

static void close_document(App *app)
{
    Document *doc = active_document(app);
    int decision = 2;
    if (is_dirty(doc))
        decision = confirm_discard(doc);
    if (decision == 0)
        return;
    if (decision == 1 && !save_document(app, 0))
        return;
    free_document(doc);
    if (app->count == 1) {
        init_document(doc);
    } else {
        memmove(doc, doc + 1, (size_t)(app->count - app->active - 1) * sizeof(*doc));
        --app->count;
        --app->active;
        if (app->active < 0)
            app->active = 0;
        memset(&app->documents[app->count], 0, sizeof(*doc));
    }
    app->split_left = app->active;
}

static void draw_pane_frame(PaneBox *box, const char *title, int interior_pair, int minimized,
                            int win_num, int active, int maximized)
{
    int x = box->x, y = box->y, w = box->w, h = box->h;
    int bw = w > 1 ? w - 1 : w;
    int bh = h > 1 ? h - 1 : h;
    int is_editor = (interior_pair == PAIR_EDITOR);
    int use_double = (is_editor || active);
    chtype border_attr = is_editor
        ? (COLOR_PAIR(PAIR_ED_BORDER) | A_BOLD)
        : (COLOR_PAIR(PAIR_HEADER) | (active ? A_BOLD : 0));
    chtype ctrl_attr = is_editor
        ? (COLOR_PAIR(PAIR_ED_CTRL) | A_BOLD)
        : (COLOR_PAIR(PAIR_TREE_ROOT) | A_BOLD);
    const char *tl = use_double ? "\xE2\x95\x94" : "\xE2\x94\x8C"; /* ╔ / ┌ */
    const char *tr = use_double ? "\xE2\x95\x97" : "\xE2\x94\x90"; /* ╗ / ┐ */
    const char *bl = use_double ? "\xE2\x95\x9A" : "\xE2\x94\x94"; /* ╚ / └ */
    const char *br = use_double ? "\xE2\x95\x9D" : "\xE2\x94\x98"; /* ╝ / ┘ */
    const char *hz = use_double ? "\xE2\x95\x90" : "\xE2\x94\x80"; /* ═ / ─ */
    const char *vt = use_double ? "\xE2\x95\x91" : "\xE2\x94\x82"; /* ║ / │ */

    if (bw < 6 || bh < 2)
        return;

    box->min_x0 = box->min_x1 = -1;
    box->max_x0 = box->max_x1 = -1;
    box->cls_x0 = box->cls_x1 = -1;

    attron(border_attr);
    mvaddstr(y, x, tl);
    for (int i = 1; i < bw - 1; ++i)
        mvaddstr(y, x + i, hz);
    mvaddstr(y, x + bw - 1, tr);
    attroff(border_attr);

    if (bw >= 12) {
        attron(border_attr);
        mvaddch(y, x + 2, '[');
        attroff(border_attr);
        attron(ctrl_attr);
        mvaddstr(y, x + 3, "\xE2\x96\xA0"); /* ■ */
        attroff(ctrl_attr);
        attron(border_attr);
        mvaddch(y, x + 4, ']');
        attroff(border_attr);
        box->cls_x0 = x + 2;
        box->cls_x1 = x + 4;
    }

    int right_start = x + bw - 1;
    if (bw >= 16 && win_num > 0) {
        const char *arrow = maximized ? "\xE2\x86\x93" : "\xE2\x86\x91"; /* ↓ / ↑ */
        int rx = x + bw - 6;
        right_start = rx;
        attron(border_attr);
        mvprintw(y, rx, "%d=", win_num);
        mvaddch(y, rx + 2, '[');
        attroff(border_attr);
        attron(ctrl_attr);
        mvaddstr(y, rx + 3, arrow);
        attroff(ctrl_attr);
        attron(border_attr);
        mvaddch(y, rx + 4, ']');
        attroff(border_attr);
        box->max_x0 = rx;
        box->max_x1 = rx + 4;
    }

    if (bw > 14 && title && title[0]) {
        char heading[256];
        int left_lim = (box->cls_x1 >= 0) ? (box->cls_x1 + 2) : (x + 2);
        int right_lim = right_start - 1;
        int avail = right_lim - left_lim;
        if (avail >= 4) {
            snprintf(heading, sizeof(heading), " %s ", title);
            int hlen = (int)strlen(heading);
            int tx = left_lim + (hlen < avail ? (avail - hlen) / 2 : 0);
            attron(border_attr | A_BOLD);
            mvaddnstr(y, tx, heading, avail);
            attroff(border_attr | A_BOLD);
        }
    }

    for (int r = 1; r < bh - 1; ++r) {
        attron(border_attr);
        mvaddstr(y + r, x, vt);
        mvaddstr(y + r, x + bw - 1, vt);
        attroff(border_attr);
        if (!minimized) {
            attron(COLOR_PAIR(interior_pair));
            mvhline(y + r, x + 1, ' ', bw - 2);
            attroff(COLOR_PAIR(interior_pair));
        }
    }

    attron(border_attr);
    mvaddstr(y + bh - 1, x, bl);
    for (int i = 1; i < bw - 1; ++i)
        mvaddstr(y + bh - 1, x + i, hz);
    mvaddstr(y + bh - 1, x + bw - 1, br);
    attroff(border_attr);

    /* Massiver schwarzer Fensterschatten rechts und unten wie Borland C++ 2.0 */
    if (w > bw && h > bh) {
        attron(COLOR_PAIR(PAIR_SHADOW));
        for (int r = 1; r < h; ++r)
            mvaddch(y + r, x + bw, ' ');
        for (int c = 1; c <= bw; ++c)
            mvaddch(y + bh, x + c, ' ');
        attroff(COLOR_PAIR(PAIR_SHADOW));
    }
}

static void draw_project_pane(App *app)
{
    PaneBox *box = &app->geom.project;
    if (box->w <= 0 || box->h <= 0)
        return;
    draw_pane_frame(box, "Projekt", PAIR_HEADER, app->min_project,
                    2, app->focus_area == PANE_PROJECT, app->maximized_pane == 1);
    if (app->min_project || box->h < 4 || box->w < 8)
        return;
    int bw = box->w - 1;
    int bh = box->h - 1;
    int visible = bh - 3;
    attron(COLOR_PAIR(PAIR_TREE_ROOT) | A_BOLD);
    mvaddnstr(box->y + 1, box->x + 2, app->project_root, bw - 3);
    attroff(COLOR_PAIR(PAIR_TREE_ROOT) | A_BOLD);
    if (visible <= 0)
        return;
    if (app->tree_selected < app->tree_scroll)
        app->tree_scroll = app->tree_selected;
    if (app->tree_selected >= app->tree_scroll + visible)
        app->tree_scroll = app->tree_selected - visible + 1;
    if (app->tree_scroll < 0)
        app->tree_scroll = 0;
    for (int i = 0; i < visible && app->tree_scroll + i < app->tree_count; ++i) {
        int idx = app->tree_scroll + i;
        TreeRow *row = &app->tree_rows[idx];
        int draw_y = box->y + 2 + i;
        char line[300];
        int indent = row->depth * 2;
        if (indent > 16) indent = 16;
        if (row->directory)
            snprintf(line, sizeof(line), "%*s[%c] %s", indent, "", row->expanded ? '-' : '+', row->name);
        else
            snprintf(line, sizeof(line), "%*s%s", indent, "", row->name);
        int pair = (idx == app->tree_selected) ? PAIR_MENU_SEL : PAIR_HEADER;
        chtype attrs = COLOR_PAIR(pair) | ((idx == app->tree_selected) ? A_BOLD : 0);
        attron(attrs);
        mvhline(draw_y, box->x + 1, ' ', bw - 2);
        mvaddnstr(draw_y, box->x + 2, line, bw - 3);
        attroff(attrs);
    }
}

static int is_arduino_word(const char *token)
{
    static const char *words[] = {
        "HIGH", "LOW", "INPUT", "OUTPUT", "INPUT_PULLUP", "LED_BUILTIN",
        "analogRead", "analogWrite", "delay", "digitalRead", "digitalWrite",
        "loop", "millis", "pinMode", "setup", "Serial", "Serial1", "Wire", "SPI",
        "begin", "print", "println", "available", "read", "write", NULL
    };
    for (int i = 0; words[i]; ++i) {
        if (strcmp(token, words[i]) == 0)
            return 1;
    }
    return 0;
}

static void draw_editor_pane(App *app, int index, PaneBox *box, int focused,
                             int *cursor_y_out, int *cursor_x_out)
{
    Document *doc = &app->documents[index];
    char title[256], filename[220];
    size_t cursor = 0, line_start = 0, text_len = strlen(doc->text);
    int cursor_line = 0, cursor_column = 0, first_line, row, visible, line_number = 1;
    int y = box->y, x = box->x, width = box->w, height = box->h;
    int bw = width > 1 ? width - 1 : width;
    int bh = height > 1 ? height - 1 : height;

    filename_only(doc->path ? doc->path : "Unbenannt", filename, sizeof(filename));
    snprintf(title, sizeof(title), "%s%s", filename, is_dirty(doc) ? "*" : "");
    draw_pane_frame(box, app->min_editor ? "Editor (minimiert)" : title, PAIR_EDITOR, app->min_editor,
                    1, focused, app->maximized_pane == 2);
    if (app->min_editor || bh < 3 || bw < 10)
        return;

    int total_lines = 1;
    for (size_t i = 0; i < text_len; ++i) {
        if (doc->text[i] == '\n')
            ++total_lines;
    }

    while (doc->text[cursor] && cursor < doc->cursor) {
        if (doc->text[cursor] == '\n') {
            ++cursor_line;
            cursor_column = 0;
            line_start = cursor + 1;
        } else {
            ++cursor_column;
        }
        ++cursor;
    }
    visible = bh - 2;
    first_line = cursor_line - visible / 2;
    if (first_line < 0)
        first_line = 0;
    cursor = 0;
    for (row = 0; row < first_line && doc->text[cursor]; ++row) {
        while (doc->text[cursor] && doc->text[cursor++] != '\n')
            ;
        ++line_number;
    }
    line_start = cursor;
    int in_block_comment = 0;
    for (size_t i = 0; i + 1 < line_start; ++i) {
        if (!in_block_comment && doc->text[i] == '/' && doc->text[i + 1] == '*') {
            in_block_comment = 1;
            ++i;
        } else if (in_block_comment && doc->text[i] == '*' && doc->text[i + 1] == '/') {
            in_block_comment = 0;
            ++i;
        }
    }
    (void)line_number;
    for (row = 0; row < visible && line_start <= text_len; ++row) {
        size_t end = line_start;
        int draw_y = y + row + 1;
        int is_preproc = 0;
        while (doc->text[end] && doc->text[end] != '\n')
            ++end;
        {
            size_t p = line_start;
            while (p < end && isspace((unsigned char)doc->text[p]))
                ++p;
            if (!in_block_comment && p < end && doc->text[p] == '#')
                is_preproc = 1;
        }
        {
            size_t pos = line_start;
            int col = 0, max_col = bw - 3;
            while (pos < end && col < max_col) {
                size_t token_start = pos;
                int pair = is_preproc ? PAIR_PRE : PAIR_EDITOR;
                chtype bold = A_BOLD;
                if (in_block_comment) {
                    if (pos + 1 < end && doc->text[pos] == '*' && doc->text[pos + 1] == '/') {
                        mvaddch(draw_y, x + 2 + col++, '*' | text_attribute(doc, pos, PAIR_COM));
                        if (col < max_col)
                            mvaddch(draw_y, x + 2 + col++, '/' | text_attribute(doc, pos + 1, PAIR_COM));
                        pos += 2;
                        in_block_comment = 0;
                    } else {
                        unsigned char ch = (unsigned char)doc->text[pos++];
                        if (ch >= 32)
                            mvaddch(draw_y, x + 2 + col++, ch | text_attribute(doc, pos - 1, PAIR_COM));
                    }
                    continue;
                }
                if (pos + 1 < end && doc->text[pos] == '/' && doc->text[pos + 1] == '*') {
                    in_block_comment = 1;
                    mvaddch(draw_y, x + 2 + col++, '/' | text_attribute(doc, pos, PAIR_COM));
                    if (col < max_col)
                        mvaddch(draw_y, x + 2 + col++, '*' | text_attribute(doc, pos + 1, PAIR_COM));
                    pos += 2;
                    continue;
                }
                if (pos + 1 < end && doc->text[pos] == '/' && doc->text[pos + 1] == '/') {
                    while (pos < end && col < max_col) {
                        mvaddch(draw_y, x + 2 + col++,
                                (unsigned char)doc->text[pos] | text_attribute(doc, pos, PAIR_COM));
                        ++pos;
                    }
                    continue;
                }
                if (doc->text[pos] == '"' || doc->text[pos] == '\'') {
                    char quote = doc->text[pos];
                    mvaddch(draw_y, x + 2 + col++,
                            (unsigned char)doc->text[pos] | text_attribute(doc, pos, PAIR_STR) | A_BOLD);
                    ++pos;
                    while (pos < end && col < max_col) {
                        char ch = doc->text[pos];
                        mvaddch(draw_y, x + 2 + col++,
                                (unsigned char)ch | text_attribute(doc, pos, PAIR_STR) | A_BOLD);
                        ++pos;
                        if (ch == quote && doc->text[pos - 2] != '\\')
                            break;
                    }
                    continue;
                }
                if (!is_preproc && isdigit((unsigned char)doc->text[pos])) {
                    while (pos < end && col < max_col
                           && (isalnum((unsigned char)doc->text[pos]) || doc->text[pos] == '.')) {
                        mvaddch(draw_y, x + 2 + col++,
                                (unsigned char)doc->text[pos] | text_attribute(doc, pos, PAIR_NUM) | A_BOLD);
                        ++pos;
                    }
                    continue;
                }
                if (!is_preproc && (isalpha((unsigned char)doc->text[pos]) || doc->text[pos] == '_')) {
                    char token[64];
                    size_t token_length = 0;
                    while (pos < end && (isalnum((unsigned char)doc->text[pos]) || doc->text[pos] == '_')) {
                        if (token_length + 1 < sizeof(token))
                            token[token_length++] = doc->text[pos];
                        ++pos;
                    }
                    token[token_length] = '\0';
                    static const char *keywords[] = {
                        "auto", "bool", "break", "case", "catch", "char", "class", "const",
                        "constexpr", "continue", "default", "delete", "do", "double", "else",
                        "enum", "explicit", "extern", "false", "float", "for", "goto", "if",
                        "inline", "int", "int8_t", "int16_t", "int32_t", "long", "namespace",
                        "new", "nullptr", "operator", "override", "private", "protected",
                        "public", "return", "short", "signed", "sizeof", "size_t", "static",
                        "struct", "switch", "template", "this", "throw", "true", "try",
                        "typedef", "typename", "uint8_t", "uint16_t", "uint32_t", "union",
                        "unsigned", "using", "virtual", "void", "volatile", "while", NULL
                    };
                    for (int k = 0; keywords[k]; ++k) {
                        if (strcmp(token, keywords[k]) == 0) {
                            pair = PAIR_KW;
                            bold = A_BOLD;
                            break;
                        }
                    }
                    if (pair == PAIR_EDITOR && is_arduino_word(token)) {
                        pair = PAIR_PRE;
                        bold = A_BOLD;
                    }
                    for (size_t k = token_start; k < pos && col < max_col; ++k)
                        mvaddch(draw_y, x + 2 + col++,
                                (unsigned char)doc->text[k] | text_attribute(doc, k, pair) | bold);
                    continue;
                }
                {
                    unsigned char ch = (unsigned char)doc->text[pos++];
                    if (ch >= 32)
                        mvaddch(draw_y, x + 2 + col++, ch | text_attribute(doc, pos - 1, pair) | bold);
                }
            }
        }
        if (line_start <= doc->cursor && doc->cursor <= end && focused) {
            int col = (int)(doc->cursor - line_start);
            if (col >= bw - 3)
                col = bw - 4;
            *cursor_y_out = draw_y;
            *cursor_x_out = x + 2 + col;
        }
        line_start = end + (doc->text[end] == '\n');
    }
    if (focused && (cursor_line >= first_line + visible)) {
        int cy = y + bh - 2;
        int cx = x + 2 + cursor_column;
        if (cx >= x + bw - 1)
            cx = x + bw - 2;
        *cursor_y_out = cy;
        *cursor_x_out = cx;
    }

    /* Borland-Scrollbalken rechts (▲ ░ ■ ▼) und unten (◄ ■ ░ ►) + Zeile:Spalte */
    if (bh >= 4) {
        int track_h = bh - 4;
        int thumb_row = y + 2;
        if (track_h > 0 && total_lines > 1)
            thumb_row = y + 2 + (cursor_line * (track_h > 1 ? track_h - 1 : 0)) / (total_lines - 1);
        attron(COLOR_PAIR(PAIR_SCROLLBAR));
        mvaddstr(y + 1, x + bw - 1, "\xE2\x96\xB2"); /* ▲ */
        for (int r = y + 2; r <= y + bh - 3; ++r)
            mvaddstr(r, x + bw - 1, r == thumb_row ? "\xE2\x96\xA0" : "\xE2\x96\x91"); /* ■ / ░ */
        mvaddstr(y + bh - 2, x + bw - 1, "\xE2\x96\xBC"); /* ▼ */
        attroff(COLOR_PAIR(PAIR_SCROLLBAR));
    }
    if (bw >= 24) {
        char pos_text[32];
        int plen;
        snprintf(pos_text, sizeof(pos_text), " %d:%d ", cursor_line + 1, cursor_column + 1);
        plen = (int)strlen(pos_text);
        if (x + 5 + plen < x + bw - 8) {
            attron(COLOR_PAIR(PAIR_ED_BORDER) | A_BOLD);
            mvaddstr(y + bh - 1, x + 5, pos_text);
            attroff(COLOR_PAIR(PAIR_ED_BORDER) | A_BOLD);
        }
        int sb_x0 = x + 16;
        int sb_x1 = x + bw - 2;
        if (sb_x1 - sb_x0 >= 6) {
            int track_w = sb_x1 - sb_x0 - 2;
            int hthumb = sb_x0 + 1 + (cursor_column < track_w ? cursor_column : track_w - 1);
            attron(COLOR_PAIR(PAIR_SCROLLBAR));
            mvaddstr(y + bh - 1, sb_x0, "\xE2\x97\x84"); /* ◄ */
            for (int c = sb_x0 + 1; c < sb_x1; ++c)
                mvaddstr(y + bh - 1, c, c == hthumb ? "\xE2\x96\xA0" : "\xE2\x96\x91");
            mvaddstr(y + bh - 1, sb_x1, "\xE2\x96\xBA"); /* ► */
            attroff(COLOR_PAIR(PAIR_SCROLLBAR));
        }
    }
}

static void draw_output(App *app)
{
    PaneBox *box = &app->geom.output;
    if (box->w <= 0 || box->h <= 0)
        return;
    draw_pane_frame(box, "Ausgabe", PAIR_OUTPUT, app->min_output,
                    3, app->focus_area == PANE_OUTPUT, app->maximized_pane == 3);
    if (app->min_output || box->h < 4 || box->w < 8)
        return;
    int bw = box->w - 1;
    int bh = box->h - 1;
    int visible = bh - 2;
    const char *line = app->output;
    int skip = app->output_scroll;
    while (skip > 0 && *line) {
        const char *nl = strchr(line, '\n');
        if (!nl) {
            line += strlen(line);
            break;
        }
        line = nl + 1;
        --skip;
    }
    attron(COLOR_PAIR(PAIR_OUTPUT));
    for (int row = 0; row < visible && *line; ++row) {
        const char *nl = strchr(line, '\n');
        int len = nl ? (int)(nl - line) : (int)strlen(line);
        if (len > bw - 4) len = bw - 4;
        if (len > 0)
            mvaddnstr(box->y + row + 1, box->x + 2, line, len);
        if (!nl)
            break;
        line = nl + 1;
    }
    attroff(COLOR_PAIR(PAIR_OUTPUT));
}

static void compute_layout(App *app, int rows, int cols)
{
    LayoutGeom *g = &app->geom;
    int has_tabs = app->count > 1 ? 1 : 0;
    int body_y = 1 + has_tabs;
    int body_h = rows - body_y - 1;
    memset(g, 0, sizeof(*g));
    g->sep_proj_x = -1;
    g->sep_split_x = -1;
    g->sep_out_y = -1;

    if (app->maximized_pane == 1 && app->project_visible) {
        g->project = (PaneBox){body_y, 0, cols, body_h, -1, -1, -1, -1, -1, -1};
        return;
    }
    if (app->maximized_pane == 2) {
        g->editor = (PaneBox){body_y, 0, cols, body_h, -1, -1, -1, -1, -1, -1};
        return;
    }
    if (app->maximized_pane == 3 && app->output_visible) {
        g->output = (PaneBox){body_y, 0, cols, body_h, -1, -1, -1, -1, -1, -1};
        return;
    }

    int main_x = 0, main_y = body_y, main_w = cols, main_h = body_h;
    if (app->project_visible) {
        if (app->min_project) {
            g->project = (PaneBox){body_y, 0, cols, 3, -1, -1, -1, -1, -1, -1};
            main_y += 3;
            main_h -= 3;
        } else {
            int pw = app->project_width > 0 ? app->project_width : (cols >= 70 ? 25 : 18);
            int max_pw = cols - 22;
            if (pw < 16) pw = 16;
            if (pw > max_pw) pw = max_pw;
            g->project = (PaneBox){body_y, 0, pw, body_h, -1, -1, -1, -1, -1, -1};
            g->sep_proj_x = pw;
            g->sep_proj_y0 = body_y;
            g->sep_proj_y1 = body_y + body_h - 1;
            main_x = pw + 1;
            main_w = cols - main_x;
        }
    }

    int out_h = 0;
    if (app->output_visible) {
        if (app->min_output) {
            out_h = 3;
        } else {
            out_h = app->output_height > 0 ? app->output_height : 8;
            int max_oh = main_h - 6;
            if (out_h < 4) out_h = 4;
            if (out_h > max_oh) out_h = max_oh;
        }
    }
    int ed_h = app->min_editor ? 3 : (main_h - out_h - (app->output_visible && !app->min_editor && !app->min_output ? 1 : 0));
    if (ed_h < 3) ed_h = 3;
    g->editor = (PaneBox){main_y, main_x, main_w, ed_h, -1, -1, -1, -1, -1, -1};
    if (app->output_visible) {
        int sep_y = main_y + ed_h;
        if (!app->min_editor && !app->min_output) {
            g->sep_out_y = sep_y;
            g->sep_out_x0 = main_x;
            g->sep_out_x1 = main_x + main_w - 1;
            ++sep_y;
        }
        g->output = (PaneBox){sep_y, main_x, main_w, body_y + body_h - sep_y, -1, -1, -1, -1, -1, -1};
    }
    if (app->split && app->count > 1 && !app->min_editor && main_w >= 40 && cols >= 70) {
        int lw = app->split_width > 0 ? app->split_width : main_w / 2;
        if (lw < 16) lw = 16;
        if (lw > main_w - 17) lw = main_w - 17;
        g->editor_left = (PaneBox){g->editor.y, g->editor.x, lw, g->editor.h, -1, -1, -1, -1, -1, -1};
        g->sep_split_x = g->editor.x + lw;
        g->sep_split_y0 = g->editor.y;
        g->sep_split_y1 = g->editor.y + g->editor.h - 1;
        g->editor_right = (PaneBox){g->editor.y, g->editor.x + lw + 1, main_w - lw - 1, g->editor.h, -1, -1, -1, -1, -1, -1};
    }
}

static void draw_screen(App *app)
{
    int rows, cols;
    int cursor_y = -1, cursor_x = -1;
    getmaxyx(stdscr, rows, cols);
    bkgd(COLOR_PAIR(PAIR_EDITOR));
    erase();
    if (rows < 14 || cols < 40) {
        mvaddstr(0, 0, "Terminal zu klein (mindestens 40x14).");
        refresh();
        return;
    }

    compute_layout(app, rows, cols);

    /* Zeile 0: Borland-Menueleiste (grau mit roten Hotkeys und ≡ links) */
    attron(COLOR_PAIR(PAIR_MENU));
    mvhline(0, 0, ' ', cols);
    attron(COLOR_PAIR(PAIR_MENU_HOT) | A_BOLD);
    mvaddstr(0, 1, "\xE2\x89\xA1"); /* ≡ */
    attroff(COLOR_PAIR(PAIR_MENU_HOT) | A_BOLD);
    {
        static const char *menu_names[] = {"Datei", "Bearbeiten", "Arduino", "Ansicht"};
        static const int menu_hot_pos[] = {0, 0, 0, 1};
        int mx = 4;
        for (int m = 0; m < 4; ++m) {
            int len = (int)strlen(menu_names[m]);
            int hpos = menu_hot_pos[m];
            app->geom.menu_x0[m] = mx;
            app->geom.menu_x1[m] = mx + len + 1;
            int bg_pair = (app->active_menu == m) ? PAIR_MENU_SEL : PAIR_MENU;
            int hot_pair = (app->active_menu == m) ? PAIR_MENU_HOT_SEL : PAIR_MENU_HOT;
            attron(COLOR_PAIR(bg_pair));
            mvaddch(0, mx, ' ');
            for (int c = 0; c < len; ++c) {
                if (c == hpos) {
                    attroff(COLOR_PAIR(bg_pair));
                    attron(COLOR_PAIR(hot_pair));
                    mvaddch(0, mx + 1 + c, (unsigned char)menu_names[m][c]);
                    attroff(COLOR_PAIR(hot_pair));
                    attron(COLOR_PAIR(bg_pair));
                } else {
                    mvaddch(0, mx + 1 + c, (unsigned char)menu_names[m][c]);
                }
            }
            mvaddch(0, mx + 1 + len, ' ');
            attroff(COLOR_PAIR(bg_pair));
            mx += len + 3;
        }
        char target[160];
        snprintf(target, sizeof(target), " %s | %s | %s ",
                 app->fqbn, app->port, app->build_mode == 0 ? "Direkt" : "CLI");
        int tlen = (int)strlen(target);
        if (cols - tlen > mx + 1) {
            attron(COLOR_PAIR(PAIR_MENU));
            mvaddnstr(0, cols - tlen, target, tlen);
            attroff(COLOR_PAIR(PAIR_MENU));
        }
    }

    /* Zeile 1: Reiterleiste (nur sichtbar bei >= 2 geoeffneten Dateien) */
    if (app->count > 1) {
        attron(COLOR_PAIR(PAIR_MENU));
        mvhline(1, 0, ' ', cols);
        {
            int tx = 0;
            for (int i = 0; i < app->count && tx < cols - 2; ++i) {
                char name[64], label[80];
                int len;
                filename_only(app->documents[i].path ? app->documents[i].path : "Unbenannt",
                              name, sizeof(name));
                snprintf(label, sizeof(label), " %d:%s%s ", i + 1, name,
                         is_dirty(&app->documents[i]) ? "*" : "");
                len = (int)strlen(label);
                app->geom.tab_x0[i] = tx;
                app->geom.tab_x1[i] = tx + len - 1;
                if (i == app->active)
                    attron(COLOR_PAIR(PAIR_ED_BORDER) | A_BOLD);
                mvaddnstr(1, tx, label, cols - tx);
                if (i == app->active) {
                    attroff(COLOR_PAIR(PAIR_ED_BORDER) | A_BOLD);
                    attron(COLOR_PAIR(PAIR_MENU));
                }
                tx += len;
            }
        }
        attroff(COLOR_PAIR(PAIR_MENU));
    }

    /* Trenner zeichnen */
    if (app->geom.sep_proj_x >= 0) {
        attron(COLOR_PAIR(PAIR_SEP));
        for (int r = app->geom.sep_proj_y0; r <= app->geom.sep_proj_y1; ++r)
            mvaddstr(r, app->geom.sep_proj_x, "\xE2\x94\x82");
        attroff(COLOR_PAIR(PAIR_SEP));
    }
    if (app->geom.sep_out_y >= 0) {
        attron(COLOR_PAIR(PAIR_SEP));
        for (int c = app->geom.sep_out_x0; c <= app->geom.sep_out_x1; ++c)
            mvaddstr(app->geom.sep_out_y, c, "\xE2\x94\x80");
        attroff(COLOR_PAIR(PAIR_SEP));
    }

    draw_project_pane(app);
    if (app->geom.editor.w > 0 && app->geom.editor.h > 0) {
        if (app->geom.sep_split_x >= 0) {
            int left = app->split_left;
            int right = (left + 1) % app->count;
            draw_editor_pane(app, left, &app->geom.editor_left,
                             app->focus_area == PANE_EDITOR && app->active_pane == 0,
                             &cursor_y, &cursor_x);
            attron(COLOR_PAIR(PAIR_SEP));
            for (int r = app->geom.sep_split_y0; r <= app->geom.sep_split_y1; ++r)
                mvaddstr(r, app->geom.sep_split_x, "\xE2\x94\x82");
            attroff(COLOR_PAIR(PAIR_SEP));
            draw_editor_pane(app, right, &app->geom.editor_right,
                             app->focus_area == PANE_EDITOR && app->active_pane == 1,
                             &cursor_y, &cursor_x);
        } else {
            draw_editor_pane(app, app->active, &app->geom.editor,
                             app->focus_area == PANE_EDITOR,
                             &cursor_y, &cursor_x);
        }
    }
    draw_output(app);

    /* Fusszeile im Borland-C++-2.0-Stil (grau mit roten Funktionstasten) */
    attron(COLOR_PAIR(PAIR_MENU));
    mvhline(rows - 1, 0, ' ', cols);
    attroff(COLOR_PAIR(PAIR_MENU));
    {
        static const struct { const char *key; const char *lbl; } hints[] = {
            {"F1", "Hilfe"},
            {"F2", "Speichern"},
            {"F3", "Oeffnen"},
            {"F5", "Build"},
            {"F6", "Upload"},
            {"F10", "Ende"},
            {"Alt+M", "Menue"}
        };
        int hx = 1;
        for (int i = 0; i < 7 && hx < cols - 2; ++i) {
            int klen = (int)strlen(hints[i].key);
            int llen = (int)strlen(hints[i].lbl);
            if (i > 0 && hx + 3 < cols) {
                attron(COLOR_PAIR(PAIR_MENU));
                mvaddstr(rows - 1, hx, " \xE2\x94\x82 "); /* │ */
                attroff(COLOR_PAIR(PAIR_MENU));
                hx += 3;
            }
            if (hx + klen < cols) {
                attron(COLOR_PAIR(PAIR_MENU_HOT));
                mvaddnstr(rows - 1, hx, hints[i].key, cols - hx);
                attroff(COLOR_PAIR(PAIR_MENU_HOT));
                hx += klen;
            }
            if (hx + 1 + llen < cols) {
                attron(COLOR_PAIR(PAIR_MENU));
                mvaddch(rows - 1, hx++, ' ');
                mvaddnstr(rows - 1, hx, hints[i].lbl, cols - hx);
                attroff(COLOR_PAIR(PAIR_MENU));
                hx += llen;
            }
        }
    }

    if (app->active_menu < 0 && app->focus_area == PANE_EDITOR && !app->min_editor
        && cursor_y >= 0 && cursor_x >= 0) {
        curs_set(1);
        move(cursor_y, cursor_x);
    } else {
        curs_set(0);
    }
    wnoutrefresh(stdscr);
    if (app->active_menu < 0)
        doupdate();
}

static void edit_at_cursor(Document *doc, int key)
{
    if (key == KEY_LEFT && doc->cursor > 0)
        --doc->cursor;
    else if (key == KEY_RIGHT && doc->cursor < strlen(doc->text))
        ++doc->cursor;
    else if (key == KEY_HOME) {
        while (doc->cursor > 0 && doc->text[doc->cursor - 1] != '\n')
            --doc->cursor;
    } else if (key == KEY_END) {
        while (doc->text[doc->cursor] && doc->text[doc->cursor] != '\n')
            ++doc->cursor;
    } else if (key == KEY_UP || key == KEY_DOWN) {
        size_t line_start = doc->cursor;
        size_t column;
        while (line_start > 0 && doc->text[line_start - 1] != '\n')
            --line_start;
        column = doc->cursor - line_start;
        if (key == KEY_UP) {
            if (line_start > 0) {
                size_t previous_end = line_start - 1;
                size_t previous_start = previous_end;
                while (previous_start > 0 && doc->text[previous_start - 1] != '\n')
                    --previous_start;
                doc->cursor = previous_start + (column < previous_end - previous_start
                                                 ? column : previous_end - previous_start);
            }
        } else {
            size_t end = doc->cursor;
            while (doc->text[end] && doc->text[end] != '\n')
                ++end;
            if (doc->text[end]) {
                size_t next_start = end + 1;
                size_t next_end = next_start;
                while (doc->text[next_end] && doc->text[next_end] != '\n')
                    ++next_end;
                doc->cursor = next_start + (column < next_end - next_start
                                             ? column : next_end - next_start);
            }
        }
    } else if (key == KEY_BACKSPACE || key == 8 || key == 127) {
        if (doc->cursor > 0)
            erase_range(doc, doc->cursor - 1, doc->cursor);
    } else if (key == KEY_DC) {
        if (doc->text[doc->cursor])
            erase_range(doc, doc->cursor, doc->cursor + 1);
    } else if (key == '\n' || key == KEY_ENTER) {
        insert_bytes(doc, "\n", 1);
    } else if (key == '\t') {
        insert_bytes(doc, "    ", 4);
    } else if (key >= 32 && key <= 255) {
        char ch = (char)key;
        insert_bytes(doc, &ch, 1);
    }
}

static int run_process_in_dir(const char *program, const char *arguments,
                              const char *cwd, char *output, size_t capacity)
{
    SECURITY_ATTRIBUTES security;
    STARTUPINFOA startup;
    PROCESS_INFORMATION process;
    HANDLE read_pipe = NULL, write_pipe = NULL;
    char command_line[16384];
    char *old_path = NULL;
    int path_changed = 0;
    size_t used = 0;
    char buffer[1024];
    DWORD received, exit_code = 1;
    if (arguments && arguments[0])
        snprintf(command_line, sizeof(command_line), "\"%s\" %s", program, arguments);
    else
        snprintf(command_line, sizeof(command_line), "\"%s\"", program);
    {
        const char *slash = strrchr(program, '\\');
        const char *other = strrchr(program, '/');
        const char *sep = (!slash || (other && other > slash)) ? other : slash;
        if (sep && sep > program) {
            size_t dir_len = (size_t)(sep - program);
            DWORD old_len = GetEnvironmentVariableA("PATH", NULL, 0);
            old_path = (char *)malloc(old_len ? old_len : 1);
            if (old_path) {
                if (old_len)
                    GetEnvironmentVariableA("PATH", old_path, old_len);
                else
                    old_path[0] = '\0';
                char *next_path = (char *)malloc(dir_len + 2 + strlen(old_path));
                if (next_path) {
                    memcpy(next_path, program, dir_len);
                    next_path[dir_len] = ';';
                    strcpy(next_path + dir_len + 1, old_path);
                    SetEnvironmentVariableA("PATH", next_path);
                    free(next_path);
                    path_changed = 1;
                }
            }
        }
    }
    memset(&security, 0, sizeof(security));
    security.nLength = sizeof(security);
    security.bInheritHandle = TRUE;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        if (path_changed) SetEnvironmentVariableA("PATH", old_path);
        free(old_path);
        snprintf(output, capacity, "Ausgabepipe konnte nicht erstellt werden (Fehler %lu).",
                 GetLastError());
        return -1;
    }
    if (!SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0)) {
        DWORD error = GetLastError();
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        if (path_changed) SetEnvironmentVariableA("PATH", old_path);
        free(old_path);
        snprintf(output, capacity, "Ausgabepipe konnte nicht vorbereitet werden (Fehler %lu).",
                 error);
        return -1;
    }
    memset(&startup, 0, sizeof(startup));
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    memset(&process, 0, sizeof(process));
    if (!CreateProcessA(NULL, command_line, NULL, NULL, TRUE, CREATE_NO_WINDOW,
                        NULL, cwd, &startup, &process)) {
        DWORD error = GetLastError();
        CloseHandle(read_pipe);
        CloseHandle(write_pipe);
        if (path_changed) SetEnvironmentVariableA("PATH", old_path);
        free(old_path);
        snprintf(output, capacity, "Prozess konnte nicht gestartet werden (Fehler %lu).", error);
        return -1;
    }
    if (path_changed)
        SetEnvironmentVariableA("PATH", old_path);
    free(old_path);
    CloseHandle(write_pipe);
    while (ReadFile(read_pipe, buffer, sizeof(buffer), &received, NULL) && received) {
        size_t available = capacity > used + 1 ? capacity - used - 1 : 0;
        size_t to_copy = received < available ? received : available;
        if (to_copy) {
            memcpy(output + used, buffer, to_copy);
            used += to_copy;
        }
    }
    output[used] = '\0';
    CloseHandle(read_pipe);
    WaitForSingleObject(process.hProcess, INFINITE);
    GetExitCodeProcess(process.hProcess, &exit_code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return (int)exit_code;
}

static int run_process(const char *program, const char *arguments,
                       char *output, size_t capacity)
{
    return run_process_in_dir(program, arguments, NULL, output, capacity);
}

static void quote_arg(const char *arg, char *out, size_t capacity)
{
    size_t used = 0;
    if (capacity < 3) {
        if (capacity)
            out[0] = '\0';
        return;
    }
    out[used++] = '"';
    while (*arg && used + 3 < capacity) {
        size_t backslashes = 0;
        size_t i;
        while (arg[backslashes] == '\\')
            ++backslashes;
        arg += backslashes;
        if (!*arg) {
            for (i = 0; i < backslashes * 2 && used + 1 < capacity; ++i)
                out[used++] = '\\';
            break;
        }
        if (*arg == '"') {
            for (i = 0; i < backslashes * 2 + 1 && used + 1 < capacity; ++i)
                out[used++] = '\\';
            if (used + 1 >= capacity)
                break;
            out[used++] = *arg++;
        } else {
            for (i = 0; i < backslashes && used + 1 < capacity; ++i)
                out[used++] = '\\';
            if (!*arg)
                break;
            if (used + 1 >= capacity)
                break;
            out[used++] = *arg++;
        }
    }
    if (used + 2 > capacity)
        used = capacity - 2;
    out[used++] = '"';
    out[used] = '\0';
}

static int append_argument(char *target, size_t capacity, const char *argument)
{
    size_t used = strlen(target), length = strlen(argument);
    if (used + length + 2 > capacity)
        return 0;
    if (used)
        target[used++] = ' ';
    memcpy(target + used, argument, length + 1);
    return 1;
}

static void parse_diagnostics(App *app, const char *output)
{
    const char *line = output;
    app->diagnostic_count = 0;
    while (*line && app->diagnostic_count < MAX_DIAGNOSTICS) {
        const char *end = strchr(line, '\n');
        const char *limit = end ? end : line + strlen(line);
        const char *colon;
        for (colon = line; colon < limit; ++colon) {
            const char *p;
            char *number_end;
            long row, column = 1;
            const char *location_end;
            const char *severity_start;
            const char *severity_end;
            BuildDiagnostic *item;
            if (*colon != ':' || colon + 1 >= limit || !isdigit((unsigned char)colon[1]))
                continue;
            row = strtol(colon + 1, &number_end, 10);
            if (number_end >= limit || *number_end != ':')
                continue;
            p = number_end + 1;
            if (p < limit && isdigit((unsigned char)*p)) {
                column = strtol(p, &number_end, 10);
                if (number_end >= limit || *number_end != ':')
                    continue;
                p = number_end + 1;
            }
            if (p >= limit || (row < 1) || (column < 1))
                continue;
            while (p < limit && isspace((unsigned char)*p))
                ++p;
            severity_start = p;
            while (p < limit && *p != ':')
                ++p;
            if (p >= limit || p == severity_start)
                continue;
            severity_end = p;
            if ((size_t)(severity_end - severity_start) >= sizeof(item->severity))
                continue;
            location_end = colon;
            item = &app->diagnostics[app->diagnostic_count++];
            snprintf(item->path, sizeof(item->path), "%.*s", (int)(location_end - line), line);
            item->line = (int)row;
            item->column = (int)column;
            snprintf(item->severity, sizeof(item->severity), "%.*s",
                     (int)(severity_end - severity_start), severity_start);
            while (p < limit && isspace((unsigned char)*p))
                ++p;
            if (p < limit && *p == ':')
                ++p;
            while (p < limit && isspace((unsigned char)*p))
                ++p;
            snprintf(item->message, sizeof(item->message), "%.*s",
                     (int)(limit - p), p);
            break;
        }
        line = end ? end + 1 : limit;
    }
}

static void show_build_diagnostics(App *app)
{
    char **labels;
    int i, selected;
    if (!app->diagnostic_count) {
        set_message(app, "Keine Build-Meldungen mit Dateiposition vorhanden.");
        return;
    }
    labels = (char **)calloc((size_t)app->diagnostic_count, sizeof(char *));
    if (!labels) {
        set_message(app, "Nicht genug Arbeitsspeicher.");
        return;
    }
    for (i = 0; i < app->diagnostic_count; ++i) {
        BuildDiagnostic *item = &app->diagnostics[i];
        char name[256];
        size_t size = strlen(item->path) + strlen(item->message) + 128;
        filename_only(item->path, name, sizeof(name));
        labels[i] = (char *)malloc(size);
        if (labels[i])
            snprintf(labels[i], size, "%s:%d:%d %s: %s", name, item->line,
                     item->column, item->severity, item->message);
    }
    selected = choose_item("Build-Meldungen", labels, app->diagnostic_count);
    for (i = 0; i < app->diagnostic_count; ++i)
        free(labels[i]);
    free(labels);
    if (selected >= 0) {
        BuildDiagnostic item = app->diagnostics[selected];
        if (open_path(app, item.path)) {
            Document *doc = active_document(app);
            int current_line = 1;
            doc->cursor = 0;
            doc->selection_active = 0;
            while (current_line < item.line && doc->text[doc->cursor]) {
                if (doc->text[doc->cursor++] == '\n')
                    ++current_line;
            }
            if (current_line == item.line) {
                int column = item.column - 1;
                while (column-- > 0 && doc->text[doc->cursor]
                       && doc->text[doc->cursor] != '\n')
                    ++doc->cursor;
                set_message(app, "Sprung zu %s:%d:%d (%s: %s)",
                            item.path, item.line, item.column,
                            item.severity, item.message);
            } else {
                set_message(app, "Zeile %d existiert nicht mehr.", item.line);
            }
        }
    }
}

static int find_examples(const char *directory, int depth,
                         ExampleEntry *examples, int *count, int capacity)
{
    FileEntry *entries = NULL;
    int total = list_directory(directory, &entries);
    if (total < 0)
        return 0;
    for (int i = 0; i < total && *count < capacity; ++i) {
        char path[MAX_PATH_TEXT];
        if (strcmp(entries[i].name, "..") == 0 || strcmp(entries[i].name, ".") == 0)
            continue;
        snprintf(path, sizeof(path), "%s\\%s", directory, entries[i].name);
        if (entries[i].directory) {
            if (depth < 12)
                find_examples(path, depth + 1, examples, count, capacity);
        } else {
            const char *extension = strrchr(entries[i].name, '.');
            char folder[MAX_PATH_TEXT], folder_name[256], stem[256];
            char *dot;
            if (!extension || _stricmp(extension, ".ino") != 0)
                continue;
            snprintf(folder, sizeof(folder), "%s", directory);
            filename_only(folder, folder_name, sizeof(folder_name));
            snprintf(stem, sizeof(stem), "%s", entries[i].name);
            dot = strrchr(stem, '.');
            if (dot)
                *dot = '\0';
            if (_stricmp(folder_name, stem) != 0)
                continue;
            snprintf(examples[*count].path, sizeof(examples[*count].path), "%s", path);
            snprintf(examples[*count].label, sizeof(examples[*count].label),
                     "%s\\%s", folder_name, stem);
            ++*count;
        }
    }
    free_entries(entries, total);
    return 1;
}

static int copy_directory(const char *source, const char *target)
{
    FileEntry *entries = NULL;
    int count = list_directory(source, &entries);
    if (count < 0)
        return 0;
    if (!CreateDirectoryA(target, NULL)) {
        free_entries(entries, count);
        return 0;
    }
    for (int i = 0; i < count; ++i) {
        char from[MAX_PATH_TEXT], to[MAX_PATH_TEXT];
        snprintf(from, sizeof(from), "%s\\%s", source, entries[i].name);
        snprintf(to, sizeof(to), "%s\\%s", target, entries[i].name);
        if (entries[i].directory) {
            if (!copy_directory(from, to)) {
                free_entries(entries, count);
                return 0;
            }
        } else if (!CopyFileA(from, to, TRUE)) {
            free_entries(entries, count);
            return 0;
        }
    }
    free_entries(entries, count);
    return 1;
}

typedef struct {
    const char *fqbn;
    const char *name;
    const char *mcu;
    const char *f_cpu;
    const char *variant;
    const char *core;
    const char *board_macro;
    const char *upload_protocol;
    int upload_speed;
    long max_flash;
    long max_ram;
    const char *usb_vid;
    const char *usb_pid;
    const char *usb_product;
    int bare_metal;
} BoardProfile;

static const BoardProfile BUILTIN_BOARDS[] = {
    {"arduino:avr:nano", "Arduino Nano (ATmega328P)", "atmega328p", "16000000L",
     "eightanaloginputs", "arduino", "AVR_NANO", "arduino", 115200, 30720, 2048, "", "", "", 0},
    {"arduino:avr:nano:cpu=atmega328old", "Arduino Nano ATmega328P (alter Bootloader)", "atmega328p", "16000000L",
     "eightanaloginputs", "arduino", "AVR_NANO", "arduino", 57600, 30720, 2048, "", "", "", 0},
    {"arduino:avr:nano:cpu=atmega168", "Arduino Nano (ATmega168)", "atmega168", "16000000L",
     "eightanaloginputs", "arduino", "AVR_NANO", "arduino", 19200, 14336, 1024, "", "", "", 0},
    {"arduino:avr:uno", "Arduino Uno", "atmega328p", "16000000L",
     "standard", "arduino", "AVR_UNO", "arduino", 115200, 32256, 2048, "", "", "", 0},
    {"arduino:avr:mega", "Arduino Mega 2560", "atmega2560", "16000000L",
     "mega", "arduino", "AVR_MEGA2560", "wiring", 115200, 253952, 8192, "", "", "", 0},
    {"arduino:avr:leonardo", "Arduino Leonardo", "atmega32u4", "16000000L",
     "leonardo", "arduino", "AVR_LEONARDO", "avr109", 57600, 28672, 2560, "0x2341", "0x8036", "Arduino Leonardo", 0},
    {"arduino:avr:micro", "Arduino Micro", "atmega32u4", "16000000L",
     "micro", "arduino", "AVR_MICRO", "avr109", 57600, 28672, 2560, "0x2341", "0x8037", "Arduino Micro", 0},
    {"arduino:avr:pro:cpu=16MHzatmega328", "Arduino Pro Mini (5V, 16 MHz, ATmega328P)", "atmega328p", "16000000L",
     "eightanaloginputs", "arduino", "AVR_PRO", "arduino", 57600, 30720, 2048, "", "", "", 0},
    {"arduino:avr:pro:cpu=8MHzatmega328", "Arduino Pro Mini (3.3V, 8 MHz, ATmega328P)", "atmega328p", "8000000L",
     "eightanaloginputs", "arduino", "AVR_PRO", "arduino", 57600, 30720, 2048, "", "", "", 0},
    {"avr:bare:atmega328p", "AVR ATmega328P @ 16MHz (Bare C/C++, ohne Arduino)", "atmega328p", "16000000L",
     "", "", "AVR_BARE", "arduino", 115200, 32768, 2048, "", "", "", 1},
    {"avr:bare:atmega328p_old", "AVR ATmega328P @ 16MHz (Bare C/C++, 57600 Baud)", "atmega328p", "16000000L",
     "", "", "AVR_BARE", "arduino", 57600, 32768, 2048, "", "", "", 1},
    {"avr:bare:atmega2560", "AVR ATmega2560 @ 16MHz (Bare C/C++, ohne Arduino)", "atmega2560", "16000000L",
     "", "", "AVR_BARE", "wiring", 115200, 262144, 8192, "", "", "", 1},
    {"avr:bare:attiny85", "AVR ATtiny85 @ 8MHz (Bare C/C++, USBasp)", "attiny85", "8000000L",
     "", "", "AVR_BARE", "usbasp", 19200, 8192, 512, "", "", "", 1},
};

static const BoardProfile *resolve_board_profile(const char *fqbn)
{
    size_t count = sizeof(BUILTIN_BOARDS) / sizeof(BUILTIN_BOARDS[0]);
    size_t len = strlen(fqbn);
    for (size_t i = 0; i < count; ++i) {
        if (_stricmp(BUILTIN_BOARDS[i].fqbn, fqbn) == 0)
            return &BUILTIN_BOARDS[i];
    }
    for (size_t i = 0; i < count; ++i) {
        if (_strnicmp(BUILTIN_BOARDS[i].fqbn, fqbn, len) == 0
            && BUILTIN_BOARDS[i].fqbn[len] == ':')
            return &BUILTIN_BOARDS[i];
    }
    return NULL;
}

static int file_exists_c(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int dir_exists_c(const char *path)
{
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

static int ensure_dir_recursive(const char *path)
{
    char temp[MAX_PATH_TEXT];
    size_t len;
    if (dir_exists_c(path))
        return 1;
    snprintf(temp, sizeof(temp), "%s", path);
    len = strlen(temp);
    for (size_t i = 0; i < len; ++i) {
        if ((temp[i] == '\\' || temp[i] == '/') && i > 0) {
            if (i == 2 && temp[1] == ':')
                continue;
            char saved = temp[i];
            temp[i] = '\0';
            if (!dir_exists_c(temp))
                CreateDirectoryA(temp, NULL);
            temp[i] = saved;
        }
    }
    if (!dir_exists_c(temp) && !CreateDirectoryA(temp, NULL)
        && GetLastError() != ERROR_ALREADY_EXISTS)
        return 0;
    return 1;
}

static int find_newest_subdir(const char *parent, char *out, size_t cap)
{
    FileEntry *entries = NULL;
    int count = list_directory(parent, &entries);
    int found = 0;
    if (count < 0)
        return 0;
    qsort(entries, (size_t)count, sizeof(*entries), compare_entry);
    for (int i = 0; i < count; ++i) {
        if (entries[i].directory) {
            snprintf(out, cap, "%s\\%s", parent, entries[i].name);
            found = 1;
            break;
        }
    }
    free_entries(entries, count);
    return found;
}

static int find_tool_with_dirs(const char *name, const char **dirs, size_t dir_count,
                               char *out, size_t cap)
{
    if (SearchPathA(NULL, name, ".exe", (DWORD)cap, out, NULL) > 0)
        return 1;
    for (size_t i = 0; i < dir_count; ++i) {
        if (!dirs[i] || !dirs[i][0])
            continue;
        snprintf(out, cap, "%s\\%s.exe", dirs[i], name);
        if (file_exists_c(out))
            return 1;
    }
    return 0;
}

static int find_windows_compiler_c(int is_c, char *out, size_t cap)
{
    static const char *fallback[] = {
        "C:\\msys64\\ucrt64\\bin",
        "C:\\msys64\\mingw64\\bin",
        "C:\\msys64\\clang64\\bin",
        "C:\\mingw64\\bin",
        "C:\\TDM-GCC-64\\bin",
        "C:\\Program Files\\LLVM\\bin",
        "C:\\Program Files (x86)\\LLVM\\bin"
    };
    const char *primary = is_c ? "gcc" : "g++";
    const char *secondary = is_c ? "clang" : "clang++";
    if (find_tool_with_dirs(primary, fallback, sizeof(fallback) / sizeof(fallback[0]), out, cap))
        return 1;
    return find_tool_with_dirs(secondary, fallback, sizeof(fallback) / sizeof(fallback[0]), out, cap);
}

static int find_avr_tool_c(const char *name, char *out, size_t cap)
{
    char local[MAX_PATH_TEXT] = "", home[MAX_PATH_TEXT] = "";
    char pkg_avr[MAX_PATH_TEXT] = "", pkg_avrdude[MAX_PATH_TEXT] = "";
    char dir_avr[MAX_PATH_TEXT] = "", dir_avrdude[MAX_PATH_TEXT] = "";
    char pio_avr[MAX_PATH_TEXT] = "", pio_dude[MAX_PATH_TEXT] = "";
    const char *dirs[5];
    size_t n = 0;
    if (SearchPathA(NULL, name, ".exe", (DWORD)cap, out, NULL) > 0)
        return 1;
    if (GetEnvironmentVariableA("LOCALAPPDATA", local, sizeof(local)) > 0) {
        char ver[MAX_PATH_TEXT];
        snprintf(pkg_avr, sizeof(pkg_avr), "%s\\Arduino15\\packages\\arduino\\tools\\avr-gcc", local);
        if (find_newest_subdir(pkg_avr, ver, sizeof(ver))) {
            snprintf(dir_avr, sizeof(dir_avr), "%s\\bin", ver);
            dirs[n++] = dir_avr;
        }
        snprintf(pkg_avrdude, sizeof(pkg_avrdude), "%s\\Arduino15\\packages\\arduino\\tools\\avrdude", local);
        if (find_newest_subdir(pkg_avrdude, ver, sizeof(ver))) {
            snprintf(dir_avrdude, sizeof(dir_avrdude), "%s\\bin", ver);
            dirs[n++] = dir_avrdude;
        }
    }
    if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) > 0) {
        snprintf(pio_avr, sizeof(pio_avr), "%s\\.platformio\\packages\\toolchain-atmelavr\\bin", home);
        snprintf(pio_dude, sizeof(pio_dude), "%s\\.platformio\\packages\\tool-avrdude\\bin", home);
        dirs[n++] = pio_avr;
        dirs[n++] = pio_dude;
    }
    dirs[n++] = "C:\\Program Files (x86)\\Arduino\\hardware\\tools\\avr\\bin";
    return find_tool_with_dirs(name, dirs, n, out, cap);
}

static int find_avrdude_conf_c(const char *avrdude_exe, char *out, size_t cap)
{
    char dir[MAX_PATH_TEXT];
    snprintf(dir, sizeof(dir), "%s", avrdude_exe);
    parent_directory(dir);
    snprintf(out, cap, "%s\\avrdude.conf", dir);
    if (file_exists_c(out))
        return 1;
    snprintf(out, cap, "%s\\etc\\avrdude.conf", dir);
    if (file_exists_c(out))
        return 1;
    parent_directory(dir);
    snprintf(out, cap, "%s\\etc\\avrdude.conf", dir);
    return file_exists_c(out);
}

static int find_avr_platform_c(char *out, size_t cap)
{
    char exe_path[MAX_PATH_TEXT], check[MAX_PATH_TEXT];
    char local[MAX_PATH_TEXT] = "", home[MAX_PATH_TEXT] = "";
    if (GetModuleFileNameA(NULL, exe_path, sizeof(exe_path)) > 0) {
        parent_directory(exe_path);
        snprintf(out, cap, "%s\\arduino-core", exe_path);
        snprintf(check, sizeof(check), "%s\\cores\\arduino\\Arduino.h", out);
        if (file_exists_c(check))
            return 1;
    }
    if (GetEnvironmentVariableA("LOCALAPPDATA", local, sizeof(local)) > 0) {
        char pkg[MAX_PATH_TEXT], ver[MAX_PATH_TEXT];
        snprintf(pkg, sizeof(pkg), "%s\\Arduino15\\packages\\arduino\\hardware\\avr", local);
        if (find_newest_subdir(pkg, ver, sizeof(ver))) {
            snprintf(check, sizeof(check), "%s\\cores\\arduino\\Arduino.h", ver);
            if (file_exists_c(check)) {
                snprintf(out, cap, "%s", ver);
                return 1;
            }
        }
    }
    if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) > 0) {
        snprintf(out, cap, "%s\\.platformio\\packages\\framework-arduino-avr", home);
        snprintf(check, sizeof(check), "%s\\cores\\arduino\\Arduino.h", out);
        if (file_exists_c(check))
            return 1;
    }
    snprintf(out, cap, "C:\\Program Files (x86)\\Arduino\\hardware\\arduino\\avr");
    snprintf(check, sizeof(check), "%s\\cores\\arduino\\Arduino.h", out);
    return file_exists_c(check);
}

static char *read_entire_file_c(const char *path, size_t *out_len)
{
    FILE *file = fopen(path, "rb");
    long sz;
    char *buf;
    size_t read_len;
    if (!file)
        return NULL;
    if (fseek(file, 0, SEEK_END) != 0 || (sz = ftell(file)) < 0 || fseek(file, 0, SEEK_SET) != 0) {
        fclose(file);
        return NULL;
    }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) {
        fclose(file);
        return NULL;
    }
    read_len = fread(buf, 1, (size_t)sz, file);
    fclose(file);
    buf[read_len] = '\0';
    if (read_len >= 3 && (unsigned char)buf[0] == 0xEF
        && (unsigned char)buf[1] == 0xBB && (unsigned char)buf[2] == 0xBF) {
        memmove(buf, buf + 3, read_len - 2);
        read_len -= 3;
    }
    if (out_len)
        *out_len = read_len;
    return buf;
}

static int write_entire_file_c(const char *path, const char *text, size_t len)
{
    FILE *file = fopen(path, "wb");
    if (!file)
        return 0;
    size_t written = fwrite(text, 1, len, file);
    fclose(file);
    return written == len;
}

static void append_log_c(char *logs, size_t cap, const char *line)
{
    size_t used = strlen(logs);
    size_t len = strlen(line);
    if (used + len + 2 >= cap)
        return;
    if (used && logs[used - 1] != '\n')
        logs[used++] = '\n';
    memcpy(logs + used, line, len);
    used += len;
    logs[used++] = '\n';
    logs[used] = '\0';
}

static int run_step_c(const char *program, const char *arguments, const char *cwd,
                      char *logs, size_t logs_cap)
{
    char step_out[MAX_OUTPUT];
    int code = run_process_in_dir(program, arguments, cwd, step_out, sizeof(step_out));
    if (step_out[0])
        append_log_c(logs, logs_cap, step_out);
    return code;
}

static int has_avr_source_ext(const char *name)
{
    const char *ext = strrchr(name, '.');
    if (!ext)
        return 0;
    return _stricmp(ext, ".c") == 0 || _stricmp(ext, ".cpp") == 0
        || _stricmp(ext, ".cc") == 0 || _stricmp(ext, ".cxx") == 0
        || _stricmp(ext, ".s") == 0;
}

static void sanitize_fqbn(const char *fqbn, char *out, size_t cap)
{
    size_t j = 0;
    for (size_t i = 0; fqbn[i] && j + 1 < cap; ++i) {
        char c = fqbn[i];
        out[j++] = (isalnum((unsigned char)c) || c == '_' || c == '-' || c == '.') ? c : '_';
    }
    out[j] = '\0';
}

static void format_forward_slashes(const char *path, char *out, size_t cap)
{
    size_t i = 0;
    for (; path[i] && i + 1 < cap; ++i)
        out[i] = path[i] == '\\' ? '/' : path[i];
    out[i] = '\0';
}

static char *strip_comments_and_strings_c(const char *text, size_t len)
{
    char *out = (char *)malloc(len + 1);
    size_t i = 0;
    if (!out)
        return NULL;
    memcpy(out, text, len + 1);
    while (i < len) {
        char ch = out[i];
        char nxt = i + 1 < len ? out[i + 1] : '\0';
        if (ch == '/' && nxt == '/') {
            while (i < len && out[i] != '\n')
                out[i++] = ' ';
        } else if (ch == '/' && nxt == '*') {
            out[i++] = ' ';
            out[i++] = ' ';
            while (i + 1 < len && !(out[i] == '*' && out[i + 1] == '/')) {
                if (out[i] != '\n')
                    out[i] = ' ';
                ++i;
            }
            if (i < len) out[i++] = ' ';
            if (i < len) out[i++] = ' ';
        } else if (ch == '"' || ch == '\'') {
            char quote = ch;
            out[i++] = ' ';
            while (i < len) {
                char cur = out[i];
                if (cur == '\\') {
                    if (out[i] != '\n') out[i] = ' ';
                    ++i;
                    if (i < len && out[i] != '\n') out[i] = ' ';
                    ++i;
                    continue;
                }
                if (cur != '\n')
                    out[i] = ' ';
                ++i;
                if (cur == quote)
                    break;
            }
        } else {
            ++i;
        }
    }
    return out;
}

static int is_skip_func_name(const char *name)
{
    static const char *skip[] = {
        "if", "for", "while", "switch", "catch", "else", "do", "try", "return",
        "sizeof", "alignof", "decltype", "static_assert", "setup", "loop", "main"
    };
    for (size_t i = 0; i < sizeof(skip) / sizeof(skip[0]); ++i) {
        if (strcmp(name, skip[i]) == 0)
            return 1;
    }
    return 0;
}

static void extract_ino_prototypes_c(const char *text, char *out, size_t cap)
{
    size_t len = strlen(text);
    char *stripped = strip_comments_and_strings_c(text, len);
    int depth = 0;
    size_t used = 0;
    out[0] = '\0';
    if (!stripped)
        return;
    for (size_t i = 0; i < len; ++i) {
        if (stripped[i] == '{') {
            if (depth == 0) {
                size_t j = i;
                while (j > 0 && isspace((unsigned char)stripped[j - 1]))
                    --j;
                if (j > 0 && stripped[j - 1] == ')') {
                    int pdepth = 0;
                    size_t open_p = j;
                    while (open_p > 0) {
                        --open_p;
                        if (stripped[open_p] == ')') ++pdepth;
                        else if (stripped[open_p] == '(') {
                            --pdepth;
                            if (pdepth == 0) break;
                        }
                    }
                    if (pdepth == 0 && open_p > 0) {
                        size_t k = open_p;
                        char func_name[128] = "";
                        while (k > 0 && isspace((unsigned char)stripped[k - 1]))
                            --k;
                        size_t name_end = k;
                        while (k > 0 && (isalnum((unsigned char)stripped[k - 1]) || stripped[k - 1] == '_'))
                            --k;
                        if (name_end > k && name_end - k < sizeof(func_name)) {
                            memcpy(func_name, stripped + k, name_end - k);
                            func_name[name_end - k] = '\0';
                        }
                        if (func_name[0] && !is_skip_func_name(func_name)) {
                            size_t sig_start = k;
                            while (sig_start > 0) {
                                char c = stripped[sig_start - 1];
                                if (c == ';' || c == '}' || c == '{')
                                    break;
                                --sig_start;
                            }
                            for (size_t s = sig_start; s < k; ++s) {
                                if (stripped[s] == '#') {
                                    while (s < k && stripped[s] != '\n')
                                        ++s;
                                    if (s < k) sig_start = s + 1;
                                }
                            }
                            char sig[512];
                            size_t s_len = 0;
                            int prev_space = 1;
                            for (size_t s = sig_start; s < j && s_len + 2 < sizeof(sig); ++s) {
                                char c = text[s];
                                if (isspace((unsigned char)c)) {
                                    if (!prev_space) {
                                        sig[s_len++] = ' ';
                                        prev_space = 1;
                                    }
                                } else {
                                    sig[s_len++] = c;
                                    prev_space = 0;
                                }
                            }
                            while (s_len > 0 && sig[s_len - 1] == ' ')
                                --s_len;
                            sig[s_len] = '\0';
                            if (s_len > strlen(func_name)
                                && strncmp(sig, "class ", 6) != 0 && strncmp(sig, "struct ", 7) != 0
                                && strncmp(sig, "enum ", 5) != 0 && strncmp(sig, "namespace ", 10) != 0
                                && strncmp(sig, "typedef ", 8) != 0 && strncmp(sig, "template", 8) != 0
                                && !strstr(sig, "::") && !strstr(sig, "operator")) {
                                size_t add = s_len + 2;
                                if (used + add < cap) {
                                    memcpy(out + used, sig, s_len);
                                    used += s_len;
                                    out[used++] = ';';
                                    out[used++] = '\n';
                                    out[used] = '\0';
                                }
                            }
                        }
                    }
                }
            }
            ++depth;
        } else if (stripped[i] == '}') {
            if (depth > 0) --depth;
        }
    }
    free(stripped);
}

static int preprocess_ino_sketch(const char *sketch_dir, const char *main_name,
                                 const char *out_cpp_path)
{
    char main_ino[MAX_PATH_TEXT];
    char *main_text = NULL;
    size_t main_len = 0;
    FileEntry *entries = NULL;
    int total;
    char *combined;
    size_t combined_cap = 262144;
    char protos[8192];
    char forward_path[MAX_PATH_TEXT];
    size_t insert_at = 0;
    int next_line = 1;
    FILE *out;

    snprintf(main_ino, sizeof(main_ino), "%s\\%s.ino", sketch_dir, main_name);
    main_text = read_entire_file_c(main_ino, &main_len);
    if (!main_text)
        return 0;

    combined = (char *)malloc(combined_cap);
    if (!combined) {
        free(main_text);
        return 0;
    }
    snprintf(combined, combined_cap, "%s\n", main_text);
    total = list_directory(sketch_dir, &entries);
    if (total > 0) {
        for (int i = 0; i < total; ++i) {
            const char *ext = strrchr(entries[i].name, '.');
            if (!entries[i].directory && ext && _stricmp(ext, ".ino") == 0) {
                char extra[MAX_PATH_TEXT];
                snprintf(extra, sizeof(extra), "%s\\%s", sketch_dir, entries[i].name);
                if (_stricmp(extra, main_ino) != 0) {
                    char *et = read_entire_file_c(extra, NULL);
                    if (et) {
                        size_t cur = strlen(combined);
                        if (cur + strlen(et) + 2 < combined_cap)
                            snprintf(combined + cur, combined_cap - cur, "%s\n", et);
                        free(et);
                    }
                }
            }
        }
    }
    extract_ino_prototypes_c(combined, protos, sizeof(protos));
    {
        char *clean = strip_comments_and_strings_c(main_text, main_len);
        size_t pos = 0;
        while (pos < main_len) {
            size_t line_end = pos;
            while (line_end < main_len && main_text[line_end] != '\n')
                ++line_end;
            if (line_end < main_len) ++line_end;
            size_t s = pos;
            while (s < line_end && isspace((unsigned char)clean[s]))
                ++s;
            if (s < line_end) {
                if (strncmp(clean + s, "#include", 8) == 0) {
                    insert_at = line_end;
                } else if (clean[s] != '#') {
                    break;
                }
            }
            pos = line_end;
        }
        free(clean);
    }
    for (size_t i = 0; i < insert_at; ++i) {
        if (main_text[i] == '\n')
            ++next_line;
    }

    out = fopen(out_cpp_path, "wb");
    if (!out) {
        if (total > 0) free_entries(entries, total);
        free(combined);
        free(main_text);
        return 0;
    }
    format_forward_slashes(main_ino, forward_path, sizeof(forward_path));
    if (!strstr(combined, "Arduino.h"))
        fprintf(out, "#include <Arduino.h>\n");
    if (insert_at > 0) {
        fprintf(out, "#line 1 \"%s\"\n", forward_path);
        fwrite(main_text, 1, insert_at, out);
        if (main_text[insert_at - 1] != '\n')
            fputc('\n', out);
    }
    if (protos[0])
        fputs(protos, out);
    fprintf(out, "#line %d \"%s\"\n", next_line, forward_path);
    fwrite(main_text + insert_at, 1, main_len - insert_at, out);
    if (main_len == 0 || main_text[main_len - 1] != '\n')
        fputc('\n', out);

    if (total > 0) {
        for (int i = 0; i < total; ++i) {
            const char *ext = strrchr(entries[i].name, '.');
            if (!entries[i].directory && ext && _stricmp(ext, ".ino") == 0) {
                char extra[MAX_PATH_TEXT];
                snprintf(extra, sizeof(extra), "%s\\%s", sketch_dir, entries[i].name);
                if (_stricmp(extra, main_ino) != 0) {
                    size_t elen = 0;
                    char *et = read_entire_file_c(extra, &elen);
                    if (et) {
                        char fextra[MAX_PATH_TEXT];
                        format_forward_slashes(extra, fextra, sizeof(fextra));
                        fprintf(out, "#line 1 \"%s\"\n", fextra);
                        fwrite(et, 1, elen, out);
                        if (elen == 0 || et[elen - 1] != '\n')
                            fputc('\n', out);
                        free(et);
                    }
                }
            }
        }
        free_entries(entries, total);
    }
    fclose(out);
    free(combined);
    free(main_text);
    return 1;
}

static int collect_dir_sources_c(const char *dir, int recursive,
                                 char (*out_paths)[MAX_PATH_TEXT], int *count, int max_count)
{
    FileEntry *entries = NULL;
    int total = list_directory(dir, &entries);
    if (total < 0)
        return 0;
    for (int i = 0; i < total && *count < max_count; ++i) {
        char path[MAX_PATH_TEXT];
        snprintf(path, sizeof(path), "%s\\%s", dir, entries[i].name);
        if (entries[i].directory) {
            if (recursive)
                collect_dir_sources_c(path, 1, out_paths, count, max_count);
        } else if (has_avr_source_ext(entries[i].name)) {
            snprintf(out_paths[*count], MAX_PATH_TEXT, "%s", path);
            ++(*count);
        }
    }
    free_entries(entries, total);
    return 1;
}

static void scan_file_includes_c(const char *path, char (*headers)[256], int *hcount, int max_h)
{
    size_t len = 0;
    char *text = read_entire_file_c(path, &len);
    char *clean;
    if (!text)
        return;
    clean = strip_comments_and_strings_c(text, len);
    if (clean) {
        size_t pos = 0;
        while (pos < len && *hcount < max_h) {
            size_t line_end = pos;
            while (line_end < len && text[line_end] != '\n')
                ++line_end;
            size_t s = pos;
            while (s < line_end && isspace((unsigned char)clean[s]))
                ++s;
            if (s + 8 < line_end && strncmp(clean + s, "#include", 8) == 0) {
                size_t p = s + 8;
                while (p < line_end && (text[p] == ' ' || text[p] == '\t'))
                    ++p;
                if (p < line_end && (text[p] == '<' || text[p] == '"')) {
                    char end_ch = text[p] == '<' ? '>' : '"';
                    size_t start = ++p;
                    while (p < line_end && text[p] != end_ch)
                        ++p;
                    if (p < line_end && p > start && p - start < 255) {
                        char hdr[256];
                        int dup = 0;
                        memcpy(hdr, text + start, p - start);
                        hdr[p - start] = '\0';
                        for (int k = 0; k < *hcount; ++k) {
                            if (_stricmp(headers[k], hdr) == 0) {
                                dup = 1;
                                break;
                            }
                        }
                        if (!dup)
                            snprintf(headers[(*hcount)++], 256, "%s", hdr);
                    }
                }
            }
            pos = line_end + 1;
        }
        free(clean);
    }
    free(text);
}

typedef struct {
    char root[MAX_PATH_TEXT];
    char inc_dir[MAX_PATH_TEXT];
} LibDir;

static int resolve_sketch_libraries_c(const char *sketch_dir, const char *platform_dir,
                                      LibDir *libs, int max_libs)
{
    char lib_roots[6][MAX_PATH_TEXT];
    int root_count = 0;
    char home[MAX_PATH_TEXT] = "";
    char headers[128][256];
    int hcount = 0;
    int lib_count = 0;

    snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\libraries", sketch_dir);
    if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) > 0) {
        snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\OneDrive\\Dokumente\\Arduino\\libraries", home);
        snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\OneDrive\\Documents\\Arduino\\libraries", home);
        snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\Dokumente\\Arduino\\libraries", home);
        snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\Documents\\Arduino\\libraries", home);
    }
    snprintf(lib_roots[root_count++], MAX_PATH_TEXT, "%s\\libraries", platform_dir);

    {
        FileEntry *entries = NULL;
        int total = list_directory(sketch_dir, &entries);
        if (total > 0) {
            for (int i = 0; i < total; ++i) {
                if (!entries[i].directory) {
                    char full[MAX_PATH_TEXT];
                    snprintf(full, sizeof(full), "%s\\%s", sketch_dir, entries[i].name);
                    scan_file_includes_c(full, headers, &hcount, 128);
                }
            }
            free_entries(entries, total);
        }
    }

    for (int hi = 0; hi < hcount && lib_count < max_libs; ++hi) {
        const char *hdr = headers[hi];
        if (_stricmp(hdr, "Arduino.h") == 0 || _strnicmp(hdr, "avr/", 4) == 0
            || _strnicmp(hdr, "util/", 5) == 0)
            continue;
        int matched = 0;
        for (int ri = 0; ri < root_count && !matched; ++ri) {
            FileEntry *entries = NULL;
            int total = list_directory(lib_roots[ri], &entries);
            if (total <= 0) {
                if (entries) free(entries);
                continue;
            }
            for (int ei = 0; ei < total && !matched; ++ei) {
                char lroot[MAX_PATH_TEXT], inc[MAX_PATH_TEXT], candidate[MAX_PATH_TEXT];
                if (!entries[ei].directory)
                    continue;
                snprintf(lroot, sizeof(lroot), "%s\\%s", lib_roots[ri], entries[ei].name);
                snprintf(inc, sizeof(inc), "%s\\src", lroot);
                if (!dir_exists_c(inc))
                    snprintf(inc, sizeof(inc), "%s", lroot);
                snprintf(candidate, sizeof(candidate), "%s\\%s", inc, hdr);
                if (file_exists_c(candidate)) {
                    int seen = 0;
                    for (int li = 0; li < lib_count; ++li) {
                        if (_stricmp(libs[li].root, lroot) == 0) {
                            seen = 1;
                            break;
                        }
                    }
                    if (!seen) {
                        char (*srcs)[MAX_PATH_TEXT] = (char (*)[MAX_PATH_TEXT])calloc(64, MAX_PATH_TEXT);
                        int scount = 0;
                        snprintf(libs[lib_count].root, MAX_PATH_TEXT, "%s", lroot);
                        snprintf(libs[lib_count].inc_dir, MAX_PATH_TEXT, "%s", inc);
                        ++lib_count;
                        if (srcs) {
                            collect_dir_sources_c(inc, 1, srcs, &scount, 64);
                            for (int si = 0; si < scount; ++si)
                                scan_file_includes_c(srcs[si], headers, &hcount, 128);
                            free(srcs);
                        }
                        scan_file_includes_c(candidate, headers, &hcount, 128);
                    }
                    matched = 1;
                }
            }
            free_entries(entries, total);
        }
    }
    return lib_count;
}

static void build_avr_compile_args(const BoardProfile *board, const char *includes,
                                   const char *src, const char *obj, int is_c, int is_s,
                                   const char *warn, char *args, size_t cap)
{
    char qsrc[MAX_PATH_TEXT * 2], qobj[MAX_PATH_TEXT * 2];
    quote_arg(src, qsrc, sizeof(qsrc));
    quote_arg(obj, qobj, sizeof(qobj));
    if (is_s) {
        snprintf(args, cap,
                 "-c -g -x assembler-with-cpp -flto -mmcu=%s -DF_CPU=%s -DARDUINO=10819 "
                 "-DARDUINO_%s -DARDUINO_ARCH_AVR -Os -w -ffunction-sections -fdata-sections %s %s -o %s",
                 board->mcu, board->f_cpu, board->board_macro, includes, qsrc, qobj);
    } else if (is_c) {
        snprintf(args, cap,
                 "-c -g %s -std=gnu11 -fno-fat-lto-objects -flto -mmcu=%s -DF_CPU=%s -DARDUINO=10819 "
                 "-DARDUINO_%s -DARDUINO_ARCH_AVR -Os -w -ffunction-sections -fdata-sections %s %s -o %s",
                 warn, board->mcu, board->f_cpu, board->board_macro, includes, qsrc, qobj);
    } else {
        snprintf(args, cap,
                 "-c -g %s -std=gnu++11 -fpermissive -fno-exceptions -fno-threadsafe-statics "
                 "-Wno-error=narrowing -flto -mmcu=%s -DF_CPU=%s -DARDUINO=10819 "
                 "-DARDUINO_%s -DARDUINO_ARCH_AVR -Os -w -ffunction-sections -fdata-sections %s %s -o %s",
                 warn, board->mcu, board->f_cpu, board->board_macro, includes, qsrc, qobj);
    }
}

static void append_avr_size_summary(const char *size_out, const BoardProfile *board,
                                    char *logs, size_t logs_cap)
{
    long flash = 0, ram = 0;
    const char *p = size_out;
    char summary[512];
    while (*p) {
        char sec[64] = "";
        long val = 0;
        if (sscanf(p, "%63s %ld", sec, &val) == 2) {
            if (strcmp(sec, ".text") == 0 || strcmp(sec, ".data") == 0 || strcmp(sec, ".bootloader") == 0)
                flash += val;
            if (strcmp(sec, ".data") == 0 || strcmp(sec, ".bss") == 0 || strcmp(sec, ".noinit") == 0)
                ram += val;
        }
        p = strchr(p, '\n');
        if (!p) break;
        ++p;
    }
    snprintf(summary, sizeof(summary),
             "Groesse (%s):\n  Flash: %ld / %ld Bytes (%.1f%%)\n  RAM:   %ld / %ld Bytes (%.1f%%)",
             board->fqbn, flash, board->max_flash,
             board->max_flash ? (flash * 100.0 / board->max_flash) : 0.0,
             ram, board->max_ram,
             board->max_ram ? (ram * 100.0 / board->max_ram) : 0.0);
    append_log_c(logs, logs_cap, summary);
}

static int upload_hex_c(const char *hex_path, const BoardProfile *board, const char *port,
                        const char *cwd, char *logs, size_t logs_cap)
{
    char avrdude[MAX_PATH_TEXT], conf[MAX_PATH_TEXT], qconf[MAX_PATH_TEXT * 2];
    char qhex[MAX_PATH_TEXT * 2], qport[256], args[4096] = "";
    if (!port[0] && strcmp(board->upload_protocol, "usbasp") != 0) {
        append_log_c(logs, logs_cap, "Bitte zuerst einen seriellen Port einstellen.");
        return 1;
    }
    if (!find_avr_tool_c("avrdude", avrdude, sizeof(avrdude))) {
        append_log_c(logs, logs_cap, "avrdude nicht gefunden (z.B. winget install ZakKemble.avr-gcc).");
        return 1;
    }
    if (find_avrdude_conf_c(avrdude, conf, sizeof(conf))) {
        char opt[MAX_PATH_TEXT * 2 + 4];
        quote_arg(conf, qconf, sizeof(qconf));
        snprintf(opt, sizeof(opt), "-C%s", qconf);
        append_argument(args, sizeof(args), opt);
    }
    {
        char p_arg[128], c_arg[128], u_arg[MAX_PATH_TEXT * 2 + 16];
        snprintf(p_arg, sizeof(p_arg), "-p%s", board->mcu);
        snprintf(c_arg, sizeof(c_arg), "-c%s", board->upload_protocol);
        append_argument(args, sizeof(args), "-v");
        append_argument(args, sizeof(args), p_arg);
        append_argument(args, sizeof(args), c_arg);
        if (strcmp(board->upload_protocol, "usbasp") != 0) {
            char p_port[300], b_arg[64];
            quote_arg(port, qport, sizeof(qport));
            snprintf(p_port, sizeof(p_port), "-P%s", qport);
            snprintf(b_arg, sizeof(b_arg), "-b%d", board->upload_speed);
            append_argument(args, sizeof(args), p_port);
            append_argument(args, sizeof(args), b_arg);
        }
        quote_arg(hex_path, qhex, sizeof(qhex));
        snprintf(u_arg, sizeof(u_arg), "-D -Uflash:w:%s:i", qhex);
        append_argument(args, sizeof(args), u_arg);
    }
    append_log_c(logs, logs_cap, "Upload startet...");
    return run_step_c(avrdude, args, cwd, logs, logs_cap);
}

static int direct_build_arduino_c(App *app, const char *sketch_dir, int upload,
                                  char *logs, size_t logs_cap)
{
    const BoardProfile *board = resolve_board_profile(app->fqbn);
    char platform[MAX_PATH_TEXT], avr_gcc[MAX_PATH_TEXT], avr_gpp[MAX_PATH_TEXT];
    char avr_ar[MAX_PATH_TEXT], avr_objcopy[MAX_PATH_TEXT], avr_size[MAX_PATH_TEXT];
    char core_dir[MAX_PATH_TEXT], var_dir[MAX_PATH_TEXT], slug[256];
    char build_root[MAX_PATH_TEXT], core_build[MAX_PATH_TEXT], libs_build[MAX_PATH_TEXT], sketch_build[MAX_PATH_TEXT];
    char core_a[MAX_PATH_TEXT], stamp_file[MAX_PATH_TEXT], stamp_val[MAX_PATH_TEXT * 2];
    char main_name[256], inc_flags[8192] = "";
    char *obj_args;
    char elf_path[MAX_PATH_TEXT], eep_path[MAX_PATH_TEXT], hex_path[MAX_PATH_TEXT];
    int status = 0;

    logs[0] = '\0';
    if (!board || board->bare_metal) {
        append_log_c(logs, logs_cap, "Fuer .ino-Sketches ein Arduino-Board (z.B. arduino:avr:nano) waehlen.");
        return 1;
    }
    if (!find_avr_platform_c(platform, sizeof(platform))) {
        append_log_c(logs, logs_cap, "Kein Arduino-AVR-Core (cores/arduino/Arduino.h) gefunden.");
        return 1;
    }
    if (!find_avr_tool_c("avr-gcc", avr_gcc, sizeof(avr_gcc))
        || !find_avr_tool_c("avr-g++", avr_gpp, sizeof(avr_gpp))
        || !find_avr_tool_c("avr-gcc-ar", avr_ar, sizeof(avr_ar))
        || !find_avr_tool_c("avr-objcopy", avr_objcopy, sizeof(avr_objcopy))
        || !find_avr_tool_c("avr-size", avr_size, sizeof(avr_size))) {
        append_log_c(logs, logs_cap, "AVR-Toolchain nicht vollstaendig gefunden (avr-gcc/avr-objcopy/avr-size).");
        return 1;
    }

    snprintf(core_dir, sizeof(core_dir), "%s\\cores\\%s", platform, board->core);
    snprintf(var_dir, sizeof(var_dir), "%s\\variants\\%s", platform, board->variant);
    filename_only(sketch_dir, main_name, sizeof(main_name));
    sanitize_fqbn(board->fqbn, slug, sizeof(slug));
    snprintf(build_root, sizeof(build_root), "%s\\.retroide-build\\%s", sketch_dir, slug);
    snprintf(core_build, sizeof(core_build), "%s\\core", build_root);
    snprintf(libs_build, sizeof(libs_build), "%s\\libs", build_root);
    snprintf(sketch_build, sizeof(sketch_build), "%s\\sketch", build_root);
    ensure_dir_recursive(core_build);
    ensure_dir_recursive(libs_build);
    ensure_dir_recursive(sketch_build);

    {
        char info[512];
        snprintf(info, sizeof(info), "Direkter Compiler-Aufruf (ohne arduino-cli) | Board: %s", board->fqbn);
        append_log_c(logs, logs_cap, info);
    }

    snprintf(core_a, sizeof(core_a), "%s\\core.a", core_build);
    snprintf(stamp_file, sizeof(stamp_file), "%s\\core_stamp.txt", core_build);
    snprintf(stamp_val, sizeof(stamp_val), "%s|%s|%s", board->fqbn, platform, avr_gcc);
    {
        char qcore[MAX_PATH_TEXT * 2], qvar[MAX_PATH_TEXT * 2];
        quote_arg(core_dir, qcore, sizeof(qcore));
        quote_arg(var_dir, qvar, sizeof(qvar));
        snprintf(inc_flags, sizeof(inc_flags), "-I%s -I%s", qcore, qvar);
    }

    {
        char *existing_stamp = read_entire_file_c(stamp_file, NULL);
        int cache_ok = file_exists_c(core_a) && existing_stamp && strcmp(existing_stamp, stamp_val) == 0;
        free(existing_stamp);
        if (!cache_ok) {
            char (*core_srcs)[MAX_PATH_TEXT] = (char (*)[MAX_PATH_TEXT])calloc(96, MAX_PATH_TEXT);
            int core_count = 0;
            DeleteFileA(core_a);
            if (!core_srcs)
                return 1;
            collect_dir_sources_c(core_dir, 1, core_srcs, &core_count, 96);
            for (int i = 0; i < core_count; ++i) {
                char fname[256], obj[MAX_PATH_TEXT], args[8192];
                const char *ext = strrchr(core_srcs[i], '.');
                int is_c = ext && _stricmp(ext, ".c") == 0;
                int is_s = ext && _stricmp(ext, ".s") == 0;
                filename_only(core_srcs[i], fname, sizeof(fname));
                snprintf(obj, sizeof(obj), "%s\\%d_%s.o", core_build, i, fname);
                build_avr_compile_args(board, inc_flags, core_srcs[i], obj, is_c, is_s, "-w", args, sizeof(args));
                status = run_step_c(is_c || is_s ? avr_gcc : avr_gpp, args, sketch_dir, logs, logs_cap);
                if (status != 0) {
                    free(core_srcs);
                    return status;
                }
                {
                    char qca[MAX_PATH_TEXT * 2], qobj[MAX_PATH_TEXT * 2], ar_args[MAX_PATH_TEXT * 4 + 16];
                    quote_arg(core_a, qca, sizeof(qca));
                    quote_arg(obj, qobj, sizeof(qobj));
                    snprintf(ar_args, sizeof(ar_args), "rcs %s %s", qca, qobj);
                    status = run_step_c(avr_ar, ar_args, sketch_dir, logs, logs_cap);
                    if (status != 0) {
                        free(core_srcs);
                        return status;
                    }
                }
            }
            free(core_srcs);
            write_entire_file_c(stamp_file, stamp_val, strlen(stamp_val));
        }
    }

    LibDir libs[24];
    int lib_count = resolve_sketch_libraries_c(sketch_dir, platform, libs, 24);
    {
        char qsk[MAX_PATH_TEXT * 2], opt[MAX_PATH_TEXT * 2 + 4];
        quote_arg(sketch_dir, qsk, sizeof(qsk));
        snprintf(opt, sizeof(opt), "-I%s", qsk);
        append_argument(inc_flags, sizeof(inc_flags), opt);
    }
    for (int li = 0; li < lib_count; ++li) {
        char qinc[MAX_PATH_TEXT * 2], opt[MAX_PATH_TEXT * 2 + 4];
        quote_arg(libs[li].inc_dir, qinc, sizeof(qinc));
        snprintf(opt, sizeof(opt), "-I%s", qinc);
        append_argument(inc_flags, sizeof(inc_flags), opt);
    }

    obj_args = (char *)calloc(1, 16384);
    if (!obj_args)
        return 1;

    for (int li = 0; li < lib_count; ++li) {
        char (*lsrcs)[MAX_PATH_TEXT] = (char (*)[MAX_PATH_TEXT])calloc(64, MAX_PATH_TEXT);
        int scount = 0;
        if (!lsrcs) {
            free(obj_args);
            return 1;
        }
        collect_dir_sources_c(libs[li].inc_dir, 1, lsrcs, &scount, 64);
        if (strcmp(libs[li].inc_dir, libs[li].root) == 0) {
            char util[MAX_PATH_TEXT];
            snprintf(util, sizeof(util), "%s\\utility", libs[li].root);
            if (dir_exists_c(util))
                collect_dir_sources_c(util, 1, lsrcs, &scount, 64);
        }
        for (int si = 0; si < scount; ++si) {
            char fname[256], obj[MAX_PATH_TEXT], qobj[MAX_PATH_TEXT * 2], args[12288];
            const char *ext = strrchr(lsrcs[si], '.');
            int is_c = ext && _stricmp(ext, ".c") == 0;
            int is_s = ext && _stricmp(ext, ".s") == 0;
            filename_only(lsrcs[si], fname, sizeof(fname));
            snprintf(obj, sizeof(obj), "%s\\%d_%d_%s.o", libs_build, li, si, fname);
            build_avr_compile_args(board, inc_flags, lsrcs[si], obj, is_c, is_s, "-w", args, sizeof(args));
            status = run_step_c(is_c || is_s ? avr_gcc : avr_gpp, args, sketch_dir, logs, logs_cap);
            if (status != 0) {
                free(lsrcs);
                free(obj_args);
                return status;
            }
            quote_arg(obj, qobj, sizeof(qobj));
            append_argument(obj_args, 16384, qobj);
        }
        free(lsrcs);
    }

    {
        char ino_cpp[MAX_PATH_TEXT], (*sk_srcs)[MAX_PATH_TEXT];
        int sk_count = 0;
        snprintf(ino_cpp, sizeof(ino_cpp), "%s\\%s.ino.cpp", sketch_build, main_name);
        if (!preprocess_ino_sketch(sketch_dir, main_name, ino_cpp)) {
            free(obj_args);
            append_log_c(logs, logs_cap, "Sketch-Vorverarbeitung fehlgeschlagen.");
            return 1;
        }
        sk_srcs = (char (*)[MAX_PATH_TEXT])calloc(64, MAX_PATH_TEXT);
        if (!sk_srcs) {
            free(obj_args);
            return 1;
        }
        snprintf(sk_srcs[sk_count++], MAX_PATH_TEXT, "%s", ino_cpp);
        collect_dir_sources_c(sketch_dir, 0, sk_srcs, &sk_count, 64);
        for (int si = 0; si < sk_count; ++si) {
            char fname[256], obj[MAX_PATH_TEXT], qobj[MAX_PATH_TEXT * 2], args[12288];
            const char *ext = strrchr(sk_srcs[si], '.');
            int is_c = ext && _stricmp(ext, ".c") == 0;
            int is_s = ext && _stricmp(ext, ".s") == 0;
            filename_only(sk_srcs[si], fname, sizeof(fname));
            snprintf(obj, sizeof(obj), "%s\\%d_%s.o", sketch_build, si, fname);
            build_avr_compile_args(board, inc_flags, sk_srcs[si], obj, is_c, is_s, "-Wall", args, sizeof(args));
            status = run_step_c(is_c || is_s ? avr_gcc : avr_gpp, args, sketch_dir, logs, logs_cap);
            if (status != 0) {
                free(sk_srcs);
                free(obj_args);
                return status;
            }
            quote_arg(obj, qobj, sizeof(qobj));
            append_argument(obj_args, 16384, qobj);
        }
        free(sk_srcs);
    }

    snprintf(elf_path, sizeof(elf_path), "%s\\%s.elf", build_root, main_name);
    snprintf(eep_path, sizeof(eep_path), "%s\\%s.eep", build_root, main_name);
    snprintf(hex_path, sizeof(hex_path), "%s\\%s.hex", build_root, main_name);
    {
        char qca[MAX_PATH_TEXT * 2], qbr[MAX_PATH_TEXT * 2], qelf[MAX_PATH_TEXT * 2];
        char qeep[MAX_PATH_TEXT * 2], qhex[MAX_PATH_TEXT * 2];
        char *link_args = (char *)malloc(24576);
        char copy_args[MAX_PATH_TEXT * 4 + 128];
        if (!link_args) {
            free(obj_args);
            return 1;
        }
        quote_arg(core_a, qca, sizeof(qca));
        quote_arg(build_root, qbr, sizeof(qbr));
        quote_arg(elf_path, qelf, sizeof(qelf));
        snprintf(link_args, 24576,
                 "-w -Os -g -flto -fuse-linker-plugin -Wl,--gc-sections -mmcu=%s %s %s -L%s -lm -o %s",
                 board->mcu, obj_args, qca, qbr, qelf);
        status = run_step_c(avr_gcc, link_args, sketch_dir, logs, logs_cap);
        free(link_args);
        free(obj_args);
        if (status != 0)
            return status;

        quote_arg(eep_path, qeep, sizeof(qeep));
        snprintf(copy_args, sizeof(copy_args),
                 "-O ihex -j .eeprom --set-section-flags=.eeprom=alloc,load --no-change-warnings "
                 "--change-section-lma .eeprom=0 %s %s", qelf, qeep);
        status = run_step_c(avr_objcopy, copy_args, sketch_dir, logs, logs_cap);
        if (status != 0)
            return status;

        quote_arg(hex_path, qhex, sizeof(qhex));
        snprintf(copy_args, sizeof(copy_args), "-O ihex -R .eeprom %s %s", qelf, qhex);
        status = run_step_c(avr_objcopy, copy_args, sketch_dir, logs, logs_cap);
        if (status != 0)
            return status;

        {
            char size_args[MAX_PATH_TEXT * 2 + 8], size_out[MAX_OUTPUT];
            snprintf(size_args, sizeof(size_args), "-A %s", qelf);
            if (run_process_in_dir(avr_size, size_args, sketch_dir, size_out, sizeof(size_out)) == 0)
                append_avr_size_summary(size_out, board, logs, logs_cap);
        }
        append_log_c(logs, logs_cap, hex_path);
    }

    if (upload)
        return upload_hex_c(hex_path, board, app->port, sketch_dir, logs, logs_cap);
    return 0;
}

static int direct_build_bare_avr_c(App *app, const char *source_path, int upload,
                                   char *logs, size_t logs_cap)
{
    const BoardProfile *board = resolve_board_profile(app->fqbn);
    const char *ext = strrchr(source_path, '.');
    int is_c = ext && _stricmp(ext, ".c") == 0;
    char compiler[MAX_PATH_TEXT], objcopy[MAX_PATH_TEXT], size_tool[MAX_PATH_TEXT];
    char dir[MAX_PATH_TEXT], stem[256], slug[256], build_dir[MAX_PATH_TEXT];
    char elf_path[MAX_PATH_TEXT], hex_path[MAX_PATH_TEXT];
    char qsrc[MAX_PATH_TEXT * 2], qelf[MAX_PATH_TEXT * 2], qhex[MAX_PATH_TEXT * 2], args[8192];
    char *dot;
    int status;

    logs[0] = '\0';
    if (!board) {
        append_log_c(logs, logs_cap, "Unbekanntes AVR-Ziel.");
        return 1;
    }
    if (!find_avr_tool_c(is_c ? "avr-gcc" : "avr-g++", compiler, sizeof(compiler))
        || !find_avr_tool_c("avr-objcopy", objcopy, sizeof(objcopy))
        || !find_avr_tool_c("avr-size", size_tool, sizeof(size_tool))) {
        append_log_c(logs, logs_cap, "AVR-Compiler/Werkzeuge nicht gefunden.");
        return 1;
    }

    snprintf(dir, sizeof(dir), "%s", source_path);
    parent_directory(dir);
    filename_only(source_path, stem, sizeof(stem));
    dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    sanitize_fqbn(board->fqbn, slug, sizeof(slug));
    snprintf(build_dir, sizeof(build_dir), "%s\\.retroide-build\\%s", dir, slug);
    ensure_dir_recursive(build_dir);
    snprintf(elf_path, sizeof(elf_path), "%s\\%s.elf", build_dir, stem);
    snprintf(hex_path, sizeof(hex_path), "%s\\%s.hex", build_dir, stem);

    quote_arg(source_path, qsrc, sizeof(qsrc));
    quote_arg(elf_path, qelf, sizeof(qelf));
    quote_arg(hex_path, qhex, sizeof(qhex));
    snprintf(args, sizeof(args),
             "%s -Wall -Wextra -Os -g -ffunction-sections -fdata-sections -Wl,--gc-sections "
             "-mmcu=%s -DF_CPU=%s %s -o %s",
             is_c ? "-std=gnu11" : "-std=gnu++17", board->mcu, board->f_cpu, qsrc, qelf);
    append_log_c(logs, logs_cap, "Direkter AVR-Compiler (ohne Arduino):");
    status = run_step_c(compiler, args, dir, logs, logs_cap);
    if (status != 0)
        return status;
    snprintf(args, sizeof(args), "-O ihex -R .eeprom %s %s", qelf, qhex);
    status = run_step_c(objcopy, args, dir, logs, logs_cap);
    if (status != 0)
        return status;
    {
        char size_args[MAX_PATH_TEXT * 2 + 8], size_out[MAX_OUTPUT];
        snprintf(size_args, sizeof(size_args), "-A %s", qelf);
        if (run_process_in_dir(size_tool, size_args, dir, size_out, sizeof(size_out)) == 0)
            append_avr_size_summary(size_out, board, logs, logs_cap);
    }
    append_log_c(logs, logs_cap, hex_path);
    if (upload)
        return upload_hex_c(hex_path, board, app->port, dir, logs, logs_cap);
    return 0;
}

static void open_standard_example(App *app)
{
    const char *ide_root =
        "C:\\Program Files\\Arduino IDE\\resources\\app\\lib\\backend\\resources\\Examples";
    ExampleEntry *examples = (ExampleEntry *)calloc(512, sizeof(ExampleEntry));
    char **labels = (char **)calloc(512, sizeof(char *));
    int count = 0, selected;
    char source_folder[MAX_PATH_TEXT], main_name[256];
    char target[MAX_PATH_TEXT], default_target[MAX_PATH_TEXT];
    char *slash;
    if (!examples || !labels) {
        free(examples);
        free(labels);
        set_message(app, "Nicht genug Arbeitsspeicher.");
        return;
    }
    char *kinds[] = {"Arduino-Standardbeispiele", "Bibliotheksbeispiele"};
    int kind = choose_item("Beispiele", kinds, 2);
    if (kind < 0) {
        free(examples);
        free(labels);
        return;
    }
    if (kind == 0) {
        char exe_dir[MAX_PATH_TEXT], platform[MAX_PATH_TEXT];
        if (dir_exists_c(ide_root))
            find_examples(ide_root, 0, examples, &count, 512);
        if (GetModuleFileNameA(NULL, exe_dir, sizeof(exe_dir)) > 0) {
            parent_directory(exe_dir);
            find_examples(exe_dir, 0, examples, &count, 512);
            parent_directory(exe_dir);
            snprintf(platform, sizeof(platform), "%s\\RetroIDE", exe_dir);
            if (dir_exists_c(platform))
                find_examples(platform, 0, examples, &count, 512);
        }
        if (count == 0 && find_avr_platform_c(platform, sizeof(platform))) {
            char libs[MAX_PATH_TEXT];
            snprintf(libs, sizeof(libs), "%s\\libraries", platform);
            find_examples(libs, 0, examples, &count, 512);
        }
    } else {
        char platform[MAX_PATH_TEXT], home[MAX_PATH_TEXT];
        if (find_avr_platform_c(platform, sizeof(platform))) {
            char libs[MAX_PATH_TEXT];
            snprintf(libs, sizeof(libs), "%s\\libraries", platform);
            if (dir_exists_c(libs)) find_examples(libs, 0, examples, &count, 512);
        }
        if (GetEnvironmentVariableA("USERPROFILE", home, sizeof(home)) > 0) {
            char libs[MAX_PATH_TEXT];
            snprintf(libs, sizeof(libs), "%s\\OneDrive\\Dokumente\\Arduino\\libraries", home);
            if (dir_exists_c(libs)) find_examples(libs, 0, examples, &count, 512);
            snprintf(libs, sizeof(libs), "%s\\OneDrive\\Documents\\Arduino\\libraries", home);
            if (dir_exists_c(libs)) find_examples(libs, 0, examples, &count, 512);
            snprintf(libs, sizeof(libs), "%s\\Documents\\Arduino\\libraries", home);
            if (dir_exists_c(libs)) find_examples(libs, 0, examples, &count, 512);
        }
    }
    if (count == 0) {
        free(examples);
        free(labels);
        set_message(app, "Keine Arduino-Beispiele gefunden.");
        return;
    }
    for (int i = 0; i < count; ++i)
        labels[i] = examples[i].label;
    selected = choose_item("Beispiele", labels, count);
    free(labels);
    if (selected < 0) {
        free(examples);
        return;
    }
    snprintf(source_folder, sizeof(source_folder), "%s", examples[selected].path);
    slash = strrchr(source_folder, '\\');
    if (!slash) {
        free(examples);
        return;
    }
    *slash = '\0';
    filename_only(source_folder, main_name, sizeof(main_name));
    GetCurrentDirectoryA(sizeof(default_target), default_target);
    size_t used = strlen(default_target);
    snprintf(default_target + used, sizeof(default_target) - used, "\\%s", main_name);
    if (!ask_line("Zielordner fuer die Beispielkopie", default_target,
                  target, sizeof(target))) {
        free(examples);
        return;
    }
    char *full_target = absolute_path(target);
    char *full_source = absolute_path(source_folder);
    if (!full_target || !full_source) {
        free(full_target);
        free(full_source);
        free(examples);
        set_message(app, "Ziel- oder Quellpfad ist ungueltig.");
        return;
    }
    char target_name[256];
    filename_only(full_target, target_name, sizeof(target_name));
    size_t source_length = strlen(full_source);
    if (_stricmp(target_name, main_name) != 0
        || GetFileAttributesA(full_target) != INVALID_FILE_ATTRIBUTES
        || (_strnicmp(full_target, full_source, source_length) == 0
            && (full_target[source_length] == '\0'
                || full_target[source_length] == '\\'))) {
        set_message(app, "Ziel muss neu sein, ausserhalb des Originals liegen und %s heissen.",
                    main_name);
        free(full_target);
        free(full_source);
        free(examples);
        return;
    }
    if (!copy_directory(full_source, full_target)) {
        set_message(app, "Beispiel konnte nicht kopiert werden (Fehler %lu).",
                    GetLastError());
        free(full_target);
        free(full_source);
        free(examples);
        return;
    }
    char copied_main[MAX_PATH_TEXT];
    snprintf(copied_main, sizeof(copied_main), "%s\\%s.ino", full_target, main_name);
    if (open_path(app, copied_main))
        set_message(app, "Beispielkopie geoeffnet; Original bleibt unveraendert.");
    free(full_target);
    free(full_source);
    free(examples);
}

static int path_is_sketch(const char *path, char *sketch_dir, size_t capacity)
{
    char main_file[MAX_PATH_TEXT];
    char name[256];
    char *slash;
    snprintf(sketch_dir, capacity, "%s", path);
    slash = strrchr(sketch_dir, '\\');
    if (!slash)
        return 0;
    *slash = '\0';
    filename_only(sketch_dir, name, sizeof(name));
    snprintf(main_file, sizeof(main_file), "%s\\%s.ino", sketch_dir, name);
    if (GetFileAttributesA(main_file) == INVALID_FILE_ATTRIBUTES)
        return 0;
    return 1;
}

static void compile_document(App *app, int upload)
{
    Document *doc = active_document(app);
    char arguments[8192] = "";
    char source[2 * MAX_PATH_TEXT], fqbn[512], port[256];
    char output[MAX_OUTPUT];
    char *extension;
    char sketch[MAX_PATH_TEXT];
    char program[MAX_PATH_TEXT] = "";
    int status;
    if (!doc->path || is_dirty(doc)) {
        int answer = doc->path ? confirm_discard(doc) : 1;
        if (answer != 1 || !save_document(app, 0)) {
            set_message(app, "Build abgebrochen: Datei zuerst speichern.");
            return;
        }
    }
    if (path_is_sketch(doc->path, sketch, sizeof(sketch))) {
        for (int i = 0; i < app->count; ++i) {
            char other_sketch[MAX_PATH_TEXT];
            Document *other = &app->documents[i];
            if (other != doc && other->path && is_dirty(other)
                && path_is_sketch(other->path, other_sketch, sizeof(other_sketch))
                && _stricmp(sketch, other_sketch) == 0) {
                set_message(app, "Build abgebrochen: Ungespeicherte Datei im Sketch-Ordner: %s",
                            other->path);
                return;
            }
        }
    }
    extension = strrchr(doc->path, '.');
    quote_arg(doc->path, source, sizeof(source));
    quote_arg(app->fqbn, fqbn, sizeof(fqbn));
    quote_arg(app->port, port, sizeof(port));
    if (path_is_sketch(doc->path, sketch, sizeof(sketch))) {
        if (app->build_mode == 0) {
            set_message(app, "Direkter Arduino-Build laeuft (%s)...", app->fqbn);
            status = direct_build_arduino_c(app, sketch, upload, output, sizeof(output));
        } else {
            char quoted_sketch[MAX_PATH_TEXT * 2];
            quote_arg(sketch, quoted_sketch, sizeof(quoted_sketch));
            append_argument(arguments, sizeof(arguments), "compile");
            append_argument(arguments, sizeof(arguments), "--fqbn");
            append_argument(arguments, sizeof(arguments), fqbn);
            if (upload) {
                append_argument(arguments, sizeof(arguments), "--upload");
                append_argument(arguments, sizeof(arguments), "--port");
                append_argument(arguments, sizeof(arguments), port);
            }
            append_argument(arguments, sizeof(arguments), quoted_sketch);
            snprintf(program, sizeof(program), "arduino-cli");
            set_message(app, "Build laeuft: %s %s", program, arguments);
            status = run_process(program, arguments, output, sizeof(output));
        }
    } else if (app->build_mode == 0 && extension
               && (!_stricmp(extension, ".c") || !_stricmp(extension, ".cpp")
                   || !_stricmp(extension, ".cc") || !_stricmp(extension, ".cxx"))
               && _strnicmp(app->fqbn, "avr:bare:", 9) == 0) {
        set_message(app, "Direkter AVR-Build laeuft (%s)...", app->fqbn);
        status = direct_build_bare_avr_c(app, doc->path, upload, output, sizeof(output));
    } else {
        char output_dir[MAX_PATH_TEXT], output_path[MAX_PATH_TEXT];
        char quoted_output[MAX_PATH_TEXT * 2];
        char *last_slash;
        char *last_dot;
        char stem[256];
        int is_c;
        if (upload) {
            set_message(app, "Hochladen ist nur fuer Arduino-Sketches oder avr:bare-Ziele moeglich.");
            return;
        }
        if (!extension || (_stricmp(extension, ".c") && _stricmp(extension, ".cpp")
                           && _stricmp(extension, ".cc") && _stricmp(extension, ".cxx"))) {
            set_message(app, "Unterstuetzt werden .ino, .c, .cpp, .cc und .cxx.");
            return;
        }
        is_c = _stricmp(extension, ".c") == 0;
        if (!find_windows_compiler_c(is_c, program, sizeof(program))) {
            set_message(app, "Kein Windows-C/C++-Compiler gefunden (gcc/g++ oder clang/clang++).");
            return;
        }
        snprintf(output_dir, sizeof(output_dir), "%s", doc->path);
        last_slash = strrchr(output_dir, '\\');
        if (last_slash)
            *last_slash = '\0';
        else
            snprintf(output_dir, sizeof(output_dir), ".");
        filename_only(doc->path, stem, sizeof(stem));
        last_dot = strrchr(stem, '.');
        if (last_dot)
            *last_dot = '\0';
        snprintf(output_path, sizeof(output_path), "%s\\.retroide-build\\%s.exe",
                 output_dir, stem);
        {
            char build_dir[MAX_PATH_TEXT];
            snprintf(build_dir, sizeof(build_dir), "%s\\.retroide-build", output_dir);
            if (!ensure_dir_recursive(build_dir)) {
                set_message(app, "Build-Ordner konnte nicht erstellt werden.");
                return;
            }
        }
        quote_arg(output_path, quoted_output, sizeof(quoted_output));
        append_argument(arguments, sizeof(arguments), is_c ? "-std=c17" : "-std=c++17");
        append_argument(arguments, sizeof(arguments), "-Wall");
        append_argument(arguments, sizeof(arguments), "-Wextra");
        if (strstr(program, "gcc") || strstr(program, "g++"))
            append_argument(arguments, sizeof(arguments), "-static");
        append_argument(arguments, sizeof(arguments), source);
        append_argument(arguments, sizeof(arguments), "-o");
        append_argument(arguments, sizeof(arguments), quoted_output);
        set_message(app, "Build laeuft: %s %s", program, arguments);
        status = run_process(program, arguments, output, sizeof(output));
    }
    parse_diagnostics(app, output);
    snprintf(app->last_build, sizeof(app->last_build), "%s%s",
             status == 0 ? "ERFOLG\n" : "FEHLER\n", output);
    set_message(app, "%s", app->last_build);
}

static void run_native_program(App *app)
{
    Document *doc = active_document(app);
    char sketch[MAX_PATH_TEXT], dir[MAX_PATH_TEXT], stem[256], exe_path[MAX_PATH_TEXT];
    char output[MAX_OUTPUT];
    char *extension, *dot;
    int status;
    if (!doc->path || is_dirty(doc)) {
        if (!save_document(app, 0)) {
            set_message(app, "Ausfuehren abgebrochen: Datei zuerst speichern.");
            return;
        }
    }
    if (path_is_sketch(doc->path, sketch, sizeof(sketch)) || _strnicmp(app->fqbn, "avr:bare:", 9) == 0) {
        set_message(app, "Ausfuehren am PC ist nur fuer Windows-C/C++-Dateien verfuegbar.");
        return;
    }
    extension = strrchr(doc->path, '.');
    if (!extension || (_stricmp(extension, ".c") && _stricmp(extension, ".cpp")
                       && _stricmp(extension, ".cc") && _stricmp(extension, ".cxx"))) {
        set_message(app, "Bitte eine .c-, .cpp-, .cc- oder .cxx-Datei oeffnen.");
        return;
    }
    snprintf(dir, sizeof(dir), "%s", doc->path);
    parent_directory(dir);
    filename_only(doc->path, stem, sizeof(stem));
    dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    snprintf(exe_path, sizeof(exe_path), "%s\\.retroide-build\\%s.exe", dir, stem);
    if (!file_exists_c(exe_path)) {
        compile_document(app, 0);
        if (!file_exists_c(exe_path))
            return;
    }
    status = run_process_in_dir(exe_path, "", dir, output, sizeof(output));
    set_message(app, "Ausfuehrung (Exitcode %d):\n%s", status, output);
}

static void configure_board(App *app)
{
    if (app->build_mode == 0) {
        size_t board_count = sizeof(BUILTIN_BOARDS) / sizeof(BUILTIN_BOARDS[0]);
        char *labels[32];
        char label_buf[32][512];
        int selected;
        for (size_t i = 0; i < board_count; ++i) {
            snprintf(label_buf[i], sizeof(label_buf[i]), "%s (%s)",
                     BUILTIN_BOARDS[i].name, BUILTIN_BOARDS[i].fqbn);
            labels[i] = label_buf[i];
        }
        snprintf(label_buf[board_count], sizeof(label_buf[board_count]),
                 "Benutzerdefiniert (%s)", app->fqbn);
        labels[board_count] = label_buf[board_count];
        selected = choose_item("Board / Ziel auswaehlen", labels, (int)(board_count + 1));
        if (selected < 0)
            return;
        if ((size_t)selected == board_count) {
            char next[256];
            if (ask_line("FQBN eingeben", app->fqbn, next, sizeof(next)))
                snprintf(app->fqbn, sizeof(app->fqbn), "%s", next);
        } else {
            snprintf(app->fqbn, sizeof(app->fqbn), "%s", BUILTIN_BOARDS[selected].fqbn);
        }
        {
            HKEY key;
            char *port_labels[32];
            char port_names[32][160];
            int pcount = 0;
            if (RegOpenKeyExA(HKEY_LOCAL_MACHINE, "HARDWARE\\DEVICEMAP\\SERIALCOMM",
                              0, KEY_READ, &key) == ERROR_SUCCESS) {
                DWORD idx = 0;
                for (;;) {
                    char val_name[256], data[64];
                    DWORD nlen = sizeof(val_name), dlen = sizeof(data), type = 0;
                    LONG rc = RegEnumValueA(key, idx++, val_name, &nlen, NULL, &type,
                                            (LPBYTE)data, &dlen);
                    if (rc != ERROR_SUCCESS || pcount >= 31)
                        break;
                    if (type == REG_SZ && dlen > 0) {
                        data[sizeof(data) - 1] = '\0';
                        snprintf(port_names[pcount], sizeof(port_names[pcount]), "%s", data);
                        port_labels[pcount] = port_names[pcount];
                        ++pcount;
                    }
                }
                RegCloseKey(key);
            }
            if (pcount > 0) {
                int pchoice;
                snprintf(port_names[pcount], sizeof(port_names[pcount]), "Manuell (%s)", app->port);
                port_labels[pcount] = port_names[pcount];
                pchoice = choose_item("Serieller Port", port_labels, pcount + 1);
                if (pchoice >= 0 && pchoice < pcount)
                    snprintf(app->port, sizeof(app->port), "%.127s", port_names[pchoice]);
                else if (pchoice == pcount) {
                    char next[128];
                    if (ask_line("Serieller Port (z.B. COM7)", app->port, next, sizeof(next)))
                        snprintf(app->port, sizeof(app->port), "%s", next);
                }
            } else {
                set_message(app, "Board: %s  (kein serieller Port erkannt, Port bleibt %s)",
                            app->fqbn, app->port);
                return;
            }
        }
        set_message(app, "Board: %s  Port: %s", app->fqbn, app->port);
        return;
    }
    {
        char next[256];
        if (ask_line("FQBN (z.B. arduino:avr:nano)", app->fqbn, next, sizeof(next)))
            snprintf(app->fqbn, sizeof(app->fqbn), "%s", next);
        if (ask_line("Serieller Port (z.B. COM7)", app->port, next, sizeof(next)))
            snprintf(app->port, sizeof(app->port), "%s", next);
        set_message(app, "Board: %s  Port: %s", app->fqbn, app->port);
    }
}

static void search_text(App *app)
{
    char query[256];
    Document *doc = active_document(app);
    if (!ask_line("Suchtext", app->search, query, sizeof(query)))
        return;
    snprintf(app->search, sizeof(app->search), "%s", query);
    if (!app->search[0]) {
        set_message(app, "Suchtext darf nicht leer sein.");
        return;
    }
    char *found = strstr(doc->text + doc->cursor, app->search);
    if (!found)
        found = strstr(doc->text, app->search);
    if (!found) {
        set_message(app, "Suchtext nicht gefunden: %s", app->search);
        return;
    }
    size_t position = (size_t)(found - doc->text);
    doc->cursor = position + strlen(app->search);
    doc->selection_active = 0;
    set_message(app, "Treffer ab Zeichen %lu.", (unsigned long)position + 1);
}

static void replace_all(App *app)
{
    char query[256], replacement[256];
    Document *doc = active_document(app);
    if (!ask_line("Suchtext", app->search, query, sizeof(query))
        || !ask_line("Ersetzen durch", app->replacement, replacement, sizeof(replacement)))
        return;
    if (!query[0]) {
        set_message(app, "Suchtext darf nicht leer sein.");
        return;
    }
    snprintf(app->search, sizeof(app->search), "%s", query);
    snprintf(app->replacement, sizeof(app->replacement), "%s", replacement);
    size_t old_len = strlen(doc->text), qlen = strlen(query), rlen = strlen(replacement);
    size_t count = 0;
    for (char *p = doc->text; (p = strstr(p, query)) != NULL; p += qlen)
        ++count;
    if (!count) {
        set_message(app, "Suchtext nicht gefunden.");
        return;
    }
    size_t new_len;
    if (rlen >= qlen) {
        size_t increase = rlen - qlen;
        if (increase && count > (SIZE_MAX - old_len) / increase) {
            set_message(app, "Ersetzung waere zu gross.");
            return;
        }
        new_len = old_len + count * increase;
    } else {
        new_len = old_len - count * (qlen - rlen);
    }
    char *next = (char *)malloc(new_len + 1);
    if (!next) {
        set_message(app, "Nicht genug Arbeitsspeicher.");
        return;
    }
    store_undo(doc);
    char *src = doc->text, *dst = next;
    for (;;) {
        char *match = strstr(src, query);
        if (!match) {
            strcpy(dst, src);
            break;
        }
        size_t before = (size_t)(match - src);
        memcpy(dst, src, before);
        dst += before;
        memcpy(dst, replacement, rlen);
        dst += rlen;
        src = match + qlen;
    }
    size_t old_cursor = doc->cursor;
    free(doc->text);
    doc->text = next;
    doc->cursor = old_cursor < new_len ? old_cursor : new_len;
    doc->selection_active = 0;
    set_message(app, "%lu Treffer ersetzt.", (unsigned long)count);
}

static void goto_line(App *app)
{
    char input[32];
    Document *doc = active_document(app);
    int requested, line = 1;
    if (!ask_line("Zeilennummer", "", input, sizeof(input)))
        return;
    requested = atoi(input);
    if (requested < 1) {
        set_message(app, "Ungueltige Zeilennummer.");
        return;
    }
    doc->cursor = 0;
    doc->selection_active = 0;
    while (line < requested && doc->text[doc->cursor]) {
        if (doc->text[doc->cursor++] == '\n')
            ++line;
    }
    if (line != requested)
        set_message(app, "Zeile ausserhalb des Dokuments.");
    else
        set_message(app, "Zeile %d.", requested);
}

static int is_word_char(unsigned char ch)
{
    return isalnum(ch) || ch == '_';
}

static void complete_word(App *app)
{
    static const char *keywords =
        "HIGH LOW INPUT OUTPUT INPUT_PULLUP LED_BUILTIN analogRead analogWrite "
        "delay digitalRead digitalWrite loop millis pinMode setup Serial Serial1 "
        "Wire SPI begin print println available read write bool char const double "
        "else float for if int long return static struct unsigned void while";
    Document *doc = active_document(app);
    size_t start = doc->cursor, prefix_length, word_end;
    char prefix[128];
    char **choices = NULL;
    int count = 0, selected;
    const char *sources[2] = {keywords, doc->text};
    while (start > 0 && is_word_char((unsigned char)doc->text[start - 1]))
        --start;
    prefix_length = doc->cursor - start;
    word_end = doc->cursor;
    while (doc->text[word_end] && is_word_char((unsigned char)doc->text[word_end]))
        ++word_end;
    if (!prefix_length || prefix_length >= sizeof(prefix)) {
        set_message(app, "Bitte zuerst einen Wortanfang eingeben.");
        return;
    }
    memcpy(prefix, doc->text + start, prefix_length);
    prefix[prefix_length] = '\0';
    choices = (char **)calloc(256, sizeof(char *));
    if (!choices) {
        set_message(app, "Nicht genug Arbeitsspeicher.");
        return;
    }
    for (int source_index = 0; source_index < 2; ++source_index) {
        const char *text = sources[source_index];
        while (*text) {
            const char *word;
            size_t length;
            char candidate[128];
            while (*text && !is_word_char((unsigned char)*text))
                ++text;
            word = text;
            while (*text && is_word_char((unsigned char)*text))
                ++text;
            length = (size_t)(text - word);
            if (length <= prefix_length || length >= sizeof(candidate)
                || _strnicmp(word, prefix, prefix_length) != 0
                || (length == word_end - start
                    && _strnicmp(word, doc->text + start, length) == 0))
                continue;
            memcpy(candidate, word, length);
            candidate[length] = '\0';
            int exists = 0;
            for (int i = 0; i < count; ++i) {
                if (_stricmp(choices[i], candidate) == 0) {
                    exists = 1;
                    break;
                }
            }
            if (!exists && count < 256) {
                char *copy = duplicate_text(candidate);
                if (copy)
                    choices[count++] = copy;
            }
        }
    }
    if (!count) {
        free(choices);
        set_message(app, "Keine Wortvervollstaendigung gefunden.");
        return;
    }
    selected = choose_item("Wort vervollstaendigen", choices, count);
    if (selected >= 0) {
        size_t length = strlen(choices[selected]);
        store_undo(doc);
        insert_bytes(doc, choices[selected] + prefix_length, length - prefix_length);
        set_message(app, "Vervollstaendigt: %s", choices[selected]);
    }
    for (int i = 0; i < count; ++i)
        free(choices[i]);
    free(choices);
}

static void find_next(App *app)
{
    Document *doc = active_document(app);
    char *found;
    if (!app->search[0]) {
        set_message(app, "Bitte zuerst einen Suchtext eingeben.");
        return;
    }
    found = strstr(doc->text + doc->cursor, app->search);
    if (!found)
        found = strstr(doc->text, app->search);
    if (!found) {
        set_message(app, "Suchtext nicht gefunden: %s", app->search);
        return;
    }
    size_t position = (size_t)(found - doc->text);
    doc->cursor = position + strlen(app->search);
    doc->selection_active = 0;
    set_message(app, "Treffer ab Zeichen %lu.", (unsigned long)position + 1);
}

static void format_document(App *app)
{
    Document *doc = active_document(app);
    char input[MAX_PATH_TEXT], temp_path[MAX_PATH_TEXT];
    char quoted_input[MAX_PATH_TEXT * 2], quoted_temp[MAX_PATH_TEXT * 2];
    char arguments[2 * MAX_PATH_TEXT + 128] = "", output[2048];
    char *dot;
    if (!doc->path) {
        set_message(app, "Zum Formatieren zuerst speichern.");
        return;
    }
    snprintf(input, sizeof(input), "%s", doc->path);
    dot = strrchr(input, '.');
    if (!dot || (_stricmp(dot, ".ino") && _stricmp(dot, ".cpp") && _stricmp(dot, ".c")
                 && _stricmp(dot, ".h") && _stricmp(dot, ".hpp"))) {
        set_message(app, "Dateityp wird nicht formatiert.");
        return;
    }
    snprintf(temp_path, sizeof(temp_path), "%s.retroide-tmp%s",
             input, dot ? dot : ".cpp");
    FILE *temp = fopen(temp_path, "wb");
    if (!temp) {
        set_message(app, "Temporare Datei konnte nicht erstellt werden.");
        return;
    }
    size_t written = fwrite(doc->text, 1, strlen(doc->text), temp);
    int close_status = fclose(temp);
    if (written != strlen(doc->text) || close_status != 0) {
        DeleteFileA(temp_path);
        set_message(app, "Temporare Datei konnte nicht geschrieben werden.");
        return;
    }
    quote_arg(input, quoted_input, sizeof(quoted_input));
    quote_arg(temp_path, quoted_temp, sizeof(quoted_temp));
    append_argument(arguments, sizeof(arguments), "-i");
    append_argument(arguments, sizeof(arguments), "--assume-filename");
    append_argument(arguments, sizeof(arguments), quoted_input);
    append_argument(arguments, sizeof(arguments), quoted_temp);
    int status = run_process("clang-format", arguments, output, sizeof(output));
    if (status != 0) {
        DeleteFileA(temp_path);
        set_message(app, "clang-format fehlgeschlagen:\n%s", output);
        return;
    }
    char *formatted;
    if (read_file(temp_path, &formatted)) {
        DeleteFileA(temp_path);
        store_undo(doc);
        replace_text(doc, formatted, doc->cursor);
        doc->selection_active = 0;
        free(formatted);
        set_message(app, "Dokument mit clang-format formatiert.");
    } else {
        DeleteFileA(temp_path);
        set_message(app, "Formatierte Datei konnte nicht gelesen werden.");
    }
}

static void clipboard(App *app, int cut)
{
    Document *doc = active_document(app);
    size_t from, to;
    int selected = doc->selection_active && doc->selection_anchor != doc->cursor;
    int copied = 0;
    if (selected) {
        from = doc->selection_anchor < doc->cursor ? doc->selection_anchor : doc->cursor;
        to = doc->selection_anchor > doc->cursor ? doc->selection_anchor : doc->cursor;
    } else {
        from = to = doc->cursor;
        while (from > 0 && doc->text[from - 1] != '\n')
            --from;
        while (doc->text[to] && doc->text[to] != '\n')
            ++to;
        if (doc->text[to] == '\n')
            ++to;
    }
    if (OpenClipboard(NULL)) {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, to - from + 1);
        if (memory) {
            char *data = (char *)GlobalLock(memory);
            if (data) {
                memcpy(data, doc->text + from, to - from);
                data[to - from] = '\0';
                GlobalUnlock(memory);
                EmptyClipboard();
                copied = SetClipboardData(CF_TEXT, memory) != NULL;
            }
            if (!copied)
                GlobalFree(memory);
        }
        CloseClipboard();
    }
    if (cut) {
        if (!copied) {
            set_message(app, "Zwischenablage nicht verfuegbar; nichts ausgeschnitten.");
            return;
        }
        store_undo(doc);
        erase_range(doc, from, to);
        doc->selection_active = 0;
        set_message(app, selected ? "Auswahl ausgeschnitten." : "Zeile ausgeschnitten.");
    } else {
        set_message(app, selected ? "Auswahl kopiert." : "Zeile kopiert.");
    }
}

static void paste_clipboard(App *app)
{
    Document *doc = active_document(app);
    if (OpenClipboard(NULL)) {
        HANDLE data = GetClipboardData(CF_TEXT);
        if (data) {
            const char *text = (const char *)GlobalLock(data);
            if (text) {
                store_undo(doc);
                if (doc->selection_active) {
                    size_t from = doc->selection_anchor < doc->cursor
                        ? doc->selection_anchor : doc->cursor;
                    size_t to = doc->selection_anchor > doc->cursor
                        ? doc->selection_anchor : doc->cursor;
                    erase_range(doc, from, to);
                    doc->selection_active = 0;
                }
                insert_bytes(doc, text, strlen(text));
                GlobalUnlock(data);
                set_message(app, "Eingefuegt.");
            }
        }
        CloseClipboard();
    } else {
        set_message(app, "Zwischenablage nicht verfuegbar.");
    }
}

static void serial_monitor(App *app, int plot)
{
    char baud_text[32], baud_initial[32];
    HANDLE port;
    DCB settings;
    COMMTIMEOUTS timeouts;
    char device[160];
    int baud, done = 0, value_count = 0, invalid = 0;
    double values[60] = {0};
    char line[256];
    size_t used = 0;
    snprintf(baud_initial, sizeof(baud_initial), "%d", app->baud);
    if (!ask_line("Baudrate", baud_initial, baud_text, sizeof(baud_text)))
        return;
    baud = atoi(baud_text);
    if (baud < 300 || baud > 2000000) {
        set_message(app, "Baudrate muss zwischen 300 und 2000000 liegen.");
        return;
    }
    snprintf(device, sizeof(device), "\\\\.\\%s", app->port);
    port = CreateFileA(device, GENERIC_READ | GENERIC_WRITE, 0, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (port == INVALID_HANDLE_VALUE) {
        set_message(app, "Serieller Port konnte nicht geoeffnet werden (Fehler %lu).",
                    GetLastError());
        return;
    }
    memset(&settings, 0, sizeof(settings));
    settings.DCBlength = sizeof(settings);
    if (!GetCommState(port, &settings)) {
        set_message(app, "Serielle Einstellungen nicht lesbar (Fehler %lu).", GetLastError());
        CloseHandle(port);
        return;
    }
    settings.BaudRate = (DWORD)baud;
    settings.ByteSize = 8;
    settings.Parity = NOPARITY;
    settings.StopBits = ONESTOPBIT;
    if (!SetCommState(port, &settings)) {
        set_message(app, "Baudrate konnte nicht eingestellt werden (Fehler %lu).",
                    GetLastError());
        CloseHandle(port);
        return;
    }
    memset(&timeouts, 0, sizeof(timeouts));
    timeouts.ReadIntervalTimeout = MAXDWORD;
    if (!SetCommTimeouts(port, &timeouts)) {
        set_message(app, "Serielle Zeitlimits konnten nicht gesetzt werden (Fehler %lu).",
                    GetLastError());
        CloseHandle(port);
        return;
    }
    app->baud = baud;
    nodelay(stdscr, TRUE);
    while (!done) {
        char data[256];
        DWORD received = 0;
        int key = getch();
        if (key == 27 || key == KEY_F(10))
            done = 1;
        else if (!plot && (key == '\n' || key == '\r' || key == KEY_ENTER)) {
            const char newline = '\n';
            DWORD written;
            WriteFile(port, &newline, 1, &written, NULL);
        } else if (!plot && key >= 32 && key <= 255) {
            char outgoing = (char)key;
            DWORD written;
            WriteFile(port, &outgoing, 1, &written, NULL);
        }
        if (ReadFile(port, data, sizeof(data), &received, NULL) && received) {
            for (DWORD i = 0; i < received; ++i) {
                if (!plot) {
                    data[i] = data[i] ? data[i] : ' ';
                    size_t length = strlen(app->output);
                    if (length + 2 < sizeof(app->output)) {
                        app->output[length] = data[i];
                        app->output[length + 1] = '\0';
                    }
                } else if (data[i] == '\n' || used + 1 >= sizeof(line)) {
                    line[used] = '\0';
                    char *end;
                    double value = strtod(line, &end);
                    while (isspace((unsigned char)*end))
                        ++end;
                    if (end != line && *end == '\0' && isfinite(value)) {
                        if (value_count == 60)
                            memmove(values, values + 1, 59 * sizeof(values[0]));
                        else
                            ++value_count;
                        values[value_count - 1] = value;
                    } else {
                        ++invalid;
                    }
                    used = 0;
                } else if (data[i] != '\r') {
                    line[used++] = data[i];
                }
            }
        }
        if (plot) {
            erase();
            ascii_box(stdscr);
            mvaddstr(1, 2, "Serieller Plotter - Esc beendet");
            if (value_count) {
                double low = values[0], high = values[0];
                for (int i = 1; i < value_count; ++i) {
                    if (values[i] < low) low = values[i];
                    if (values[i] > high) high = values[i];
                }
                mvprintw(2, 2, "Max: %g  Min: %g  Aktuell: %g  Ungueltig: %d",
                         high, low, values[value_count - 1], invalid);
                int rows, cols;
                getmaxyx(stdscr, rows, cols);
                int graph_width = cols - 6 < value_count ? cols - 6 : value_count;
                for (int i = 0; i < graph_width; ++i) {
                    int index = value_count - graph_width + i;
                    int graph_height = high == low ? 5 : (int)((values[index] - low) * 9 / (high - low));
                    mvaddch(rows - 3 - graph_height, 3 + i, '*');
                }
            } else {
                mvaddstr(3, 2, "Warte auf Zahlen, eine pro Zeile...");
            }
            refresh();
        } else {
            draw_screen(app);
        }
        Sleep(25);
    }
    nodelay(stdscr, FALSE);
    CloseHandle(port);
    set_message(app, "Serieller %s geschlossen; Port freigegeben.",
                plot ? "Plotter" : "Monitor");
}

static void show_project_pane(App *app)
{
    app->project_visible = 1;
    app->min_project = 0;
    app->maximized_pane = 0;
    app->focus_area = PANE_PROJECT;
    app->output_focus = 0;
    rebuild_project_tree(app);
}

static void show_output_pane(App *app)
{
    app->output_visible = 1;
    app->min_output = 0;
    app->maximized_pane = 0;
    app->focus_area = PANE_OUTPUT;
    app->output_focus = 1;
}

static void switch_focus_c(App *app)
{
    if (app->focus_area == PANE_EDITOR) {
        show_output_pane(app);
    } else {
        app->min_editor = 0;
        app->maximized_pane = 0;
        app->focus_area = PANE_EDITOR;
        app->output_focus = 0;
    }
}

static void help_c(App *app)
{
    set_message(app,
                "F2 Speichern | F3 Oeffnen | F4 Board und Port\n"
                "F5 Kompilieren | F6 Hochladen | F7 Editor/Ausgabe wechseln\n"
                "F8 Speichern unter | F9 Neue Datei | F10/Ctrl+Q Beenden\n"
                "F11 Naechster Reiter | F12 Geteilte Ansicht | Ctrl+W Reiter schliessen\n"
                "Ctrl+F Suchen | Ctrl+N Naechster | Alt+R/Ctrl+R Ersetzen | Ctrl+L Zeile\n"
                "Alt+F Dokument formatieren (clang-format) | Alt+P Projektbaum\n"
                "Alt+E Build-Meldungen | Alt+C Wortvervollstaendigung | Alt+M Menue\n"
                "Direktmodus (ohne arduino-cli): avr-gcc/avrdude, gcc/clang.");
}

static int confirm_quit(App *app)
{
    for (int i = 0; i < app->count; ++i) {
        if (is_dirty(&app->documents[i])) {
            int answer = confirm_discard(&app->documents[i]);
            if (answer == 0)
                return 0;
            if (answer == 1) {
                app->active = i;
                if (!save_document(app, 0))
                    return 0;
            }
        }
    }
    return 1;
}

static void execute_menu_action(App *app, int menu_idx, int action, int *done)
{
    if (menu_idx == 0) {
        if (action == 0) new_document(app);
        else if (action == 1) open_dialog(app);
        else if (action == 2) save_document(app, 0);
        else if (action == 3) save_document(app, 1);
        else if (action == 4) close_document(app);
        else if (action == 5 && done && confirm_quit(app)) *done = 1;
    } else if (menu_idx == 1) {
        Document *doc = active_document(app);
        if (action == 0) restore_undo(doc, -1);
        else if (action == 1) restore_undo(doc, 1);
        else if (action == 2) search_text(app);
        else if (action == 3) replace_all(app);
        else if (action == 4) goto_line(app);
        else if (action == 5) complete_word(app);
        else if (action == 6) format_document(app);
        else if (action == 7) {
            doc->selection_anchor = doc->cursor;
            doc->selection_active = 1;
            set_message(app, "Markierung begonnen: Cursor bewegen, dann Ctrl+C oder Ctrl+X.");
        }
        else if (action == 8) clipboard(app, 0);
        else if (action == 9) clipboard(app, 1);
        else if (action == 10) paste_clipboard(app);
    } else if (menu_idx == 2) {
        if (action == 0) configure_board(app);
        else if (action == 1) {
            Document *doc = active_document(app);
            if (!doc->path) {
                set_message(app, "Bitte zuerst eine Datei aus einem Sketch oeffnen.");
            } else {
                char directory[MAX_PATH_TEXT];
                snprintf(directory, sizeof(directory), "%s", doc->path);
                parent_directory(directory);
                FileEntry *entries = NULL;
                int count = list_directory(directory, &entries);
                char **items = (char **)calloc((size_t)(count > 0 ? count : 1), sizeof(char *));
                int total = 0;
                for (int i = 0; i < count; ++i) {
                    const char *dot = strrchr(entries[i].name, '.');
                    if (!entries[i].directory && dot
                        && (!_stricmp(dot, ".ino") || !_stricmp(dot, ".cpp")
                            || !_stricmp(dot, ".h") || !_stricmp(dot, ".c"))) {
                        items[total++] = entries[i].name;
                    }
                }
                int choice = choose_item("Sketch-Dateien", items, total);
                if (choice >= 0) {
                    char candidate[MAX_PATH_TEXT];
                    snprintf(candidate, sizeof(candidate), "%s\\%s", directory, items[choice]);
                    open_path(app, candidate);
                }
                free(items);
                free_entries(entries, count > 0 ? count : 0);
            }
        }
        else if (action == 2) open_standard_example(app);
        else if (action == 3 || action == 4) {
            const char *kind = action == 3 ? "core" : "lib";
            char *operations[] = {"list", "search", "install", "upgrade", "uninstall", "update-index"};
            int operation = choose_item(action == 3 ? "Boardpakete" : "Bibliotheken", operations, 6);
            if (operation >= 0) {
                char target[256] = "";
                char arguments[2048] = "", output[MAX_OUTPUT];
                if ((operation >= 1 && operation <= 4)
                    && !ask_line("Paketname oder Suchbegriff", "", target, sizeof(target)))
                    return;
                for (char *p = target; *p; ++p) {
                    if (!(isalnum((unsigned char)*p) || strchr("_:-@.+ ", *p))) {
                        set_message(app, "Paketname/Suche enthaelt ungueltige Zeichen.");
                        return;
                    }
                }
                if ((operation >= 2 && operation <= 4) || operation == 5) {
                    char answer[8];
                    if (!ask_line("Aenderung ausfuehren? Tippe JA", "", answer, sizeof(answer))
                        || strcmp(answer, "JA") != 0) {
                        set_message(app, "Vorgang abgebrochen.");
                        return;
                    }
                }
                char quoted[512];
                quote_arg(target, quoted, sizeof(quoted));
                append_argument(arguments, sizeof(arguments), kind);
                append_argument(arguments, sizeof(arguments), operations[operation]);
                if (target[0])
                    append_argument(arguments, sizeof(arguments), quoted);
                int status = run_process("arduino-cli", arguments, output, sizeof(output));
                set_message(app, "%s (Exitcode %d):\n%s",
                            action == 3 ? "Boardpakete" : "Bibliotheken", status, output);
            }
        }
        else if (action == 5) compile_document(app, 0);
        else if (action == 6) compile_document(app, 1);
        else if (action == 7) run_native_program(app);
        else if (action == 8) {
            char *modes[] = {"Direkt (avr-gcc/avrdude, gcc/clang ohne Arduino CLI)",
                             "Arduino CLI (arduino-cli)"};
            int m = choose_item("Compiler-Modus", modes, 2);
            if (m >= 0) {
                app->build_mode = m;
                set_message(app, "Compiler-Modus: %s",
                            m == 0 ? "Direkt (ohne Arduino CLI)" : "Arduino CLI");
            }
        }
        else if (action == 9) serial_monitor(app, 0);
        else if (action == 10) serial_monitor(app, 1);
        else if (action == 11) {
            char programmer[128], arguments[1024] = "";
            char output[MAX_OUTPUT], fqbn[512], quoted_programmer[256];
            if (ask_line("Programmer (optional)", "", programmer, sizeof(programmer))) {
                quote_arg(app->fqbn, fqbn, sizeof(fqbn));
                append_argument(arguments, sizeof(arguments), "debug");
                append_argument(arguments, sizeof(arguments), "check");
                append_argument(arguments, sizeof(arguments), "--fqbn");
                append_argument(arguments, sizeof(arguments), fqbn);
                if (programmer[0]) {
                    quote_arg(programmer, quoted_programmer, sizeof(quoted_programmer));
                    append_argument(arguments, sizeof(arguments), "--programmer");
                    append_argument(arguments, sizeof(arguments), quoted_programmer);
                }
                int status = run_process("arduino-cli", arguments, output, sizeof(output));
                set_message(app, "Debug-Pruefung (Exitcode %d):\n%s", status, output);
            }
        }
    } else if (menu_idx == 3) {
        if (action == 0) switch_focus_c(app);
        else if (action == 1) show_build_diagnostics(app);
        else if (action == 2) {
            app->active = (app->active + 1) % app->count;
            if (app->split && app->count > 1)
                app->split_left = app->active;
        }
        else if (action == 3) {
            app->split = !app->split;
            app->split_left = app->active;
            set_message(app, app->split ? "Geteilte Ansicht aktiviert." : "Geteilte Ansicht deaktiviert.");
        }
        else if (action == 4) help_c(app);
        else if (action == 5) about_popup_c();
        else if (action == 6) show_project_pane(app);
        else if (action == 7) show_output_pane(app);
    }
}

typedef struct {
    const char *label;
    int action;
} MenuEntry;

static void menu_action(App *app, int initial_menu, int opened_by_mouse, int *done)
{
    static const MenuEntry m_file[] = {
        {"Neu             F9", 0},
        {"Oeffnen         F3", 1},
        {"Speichern       F2", 2},
        {"Speichern unter F8", 3},
        {"-", -1},
        {"Reiter schliessen", 4},
        {"-", -1},
        {"Beenden        F10", 5}
    };
    static const MenuEntry m_edit[] = {
        {"Rueckgaengig Ctrl+Z", 0},
        {"Wiederholen  Ctrl+Y", 1},
        {"-", -1},
        {"Suchen       Ctrl+F", 2},
        {"Ersetzen      Alt+R", 3},
        {"Gehe zu Zeile Ctrl+L", 4},
        {"-", -1},
        {"Vervollst.    Alt+C", 5},
        {"Formatieren   Alt+F", 6},
        {"-", -1},
        {"Markieren Ctrl+Space", 7},
        {"Kopieren     Ctrl+C", 8},
        {"Ausschneiden Ctrl+X", 9},
        {"Einfuegen    Ctrl+V", 10}
    };
    static const MenuEntry m_arduino[] = {
        {"Board und Port   F4", 0},
        {"Sketch-Datei oeffnen", 1},
        {"Beispiele oeffnen", 2},
        {"-", -1},
        {"Boardpakete verwalten", 3},
        {"Bibliotheken verwalten", 4},
        {"-", -1},
        {"Kompilieren      F5", 5},
        {"Hochladen        F6", 6},
        {"C/C++ ausfuehren", 7},
        {"Compiler-Modus wechseln", 8},
        {"-", -1},
        {"Serieller Monitor", 9},
        {"Serieller Plotter", 10},
        {"Debug-Pruefung", 11}
    };
    static const MenuEntry m_view[] = {
        {"Ausgabe          F7", 0},
        {"Build-Meldungen Alt+E", 1},
        {"Projektbaum    Alt+P", 6},
        {"Ausgabe anzeigen", 7},
        {"-", -1},
        {"Naechster Reiter F11", 2},
        {"Geteilte Ansicht F12", 3},
        {"-", -1},
        {"Hilfe            F1", 4},
        {"About RetroIDE-C", 5}
    };
    static const MenuEntry *menus[] = {m_file, m_edit, m_arduino, m_view};
    static const int counts[] = {8, 14, 15, 10};
    int cur_menu = (initial_menu >= 0 && initial_menu < 4) ? initial_menu : 0;
    int selected = 0;
    int ignore_bar_release = opened_by_mouse;
    int hovered_switched = 0;
    int need_bg_redraw = 1;
    int need_drop_redraw = 1;
    int last_menu = -1;
    int last_rows = -1, last_cols = -1;
    int x = 0, y = 1, width = 30, height = 10;
    WINDOW *drop = NULL;
    curs_set(0);

    for (;;) {
        int rows, cols, key;
        getmaxyx(stdscr, rows, cols);
        if (cur_menu != last_menu || rows != last_rows || cols != last_cols) {
            if (drop) {
                delwin(drop);
                drop = NULL;
            }
            app->active_menu = cur_menu;
            draw_screen(app);
            height = counts[cur_menu] + 2;
            if (y + height + 1 >= rows) height = rows - y - 2;
            x = app->geom.menu_x0[cur_menu];
            if (x + width + 2 >= cols) x = cols - width - 2;
            if (x < 0) x = 0;
            drop = newwin(height, width, y, x);
            if (!drop) {
                app->active_menu = -1;
                return;
            }
            keypad(drop, TRUE);
            wbkgd(drop, COLOR_PAIR(PAIR_MENU));
            last_menu = cur_menu;
            last_rows = rows;
            last_cols = cols;
            need_bg_redraw = 1;
            need_drop_redraw = 1;
        }
        if (need_bg_redraw) {
            draw_shadow_rect(y, x, height, width);
            wnoutrefresh(stdscr);
            need_bg_redraw = 0;
            need_drop_redraw = 1;
        }
        if (need_drop_redraw) {
            werase(drop);
            wattron(drop, COLOR_PAIR(PAIR_MENU));
            mvwaddstr(drop, 0, 0, "\xE2\x94\x8C");
            for (int c = 1; c < width - 1; ++c)
                mvwaddstr(drop, 0, c, "\xE2\x94\x80");
            mvwaddstr(drop, 0, width - 1, "\xE2\x94\x90");
            for (int r = 1; r < height - 1; ++r) {
                mvwaddstr(drop, r, 0, "\xE2\x94\x82");
                mvwaddstr(drop, r, width - 1, "\xE2\x94\x82");
            }
            mvwaddstr(drop, height - 1, 0, "\xE2\x94\x94");
            for (int c = 1; c < width - 1; ++c)
                mvwaddstr(drop, height - 1, c, "\xE2\x94\x80");
            mvwaddstr(drop, height - 1, width - 1, "\xE2\x94\x98");
            for (int i = 0; i < counts[cur_menu] && i + 1 < height - 1; ++i) {
                const MenuEntry *ent = &menus[cur_menu][i];
                if (ent->action < 0) {
                    wattron(drop, COLOR_PAIR(PAIR_MENU));
                    mvwaddstr(drop, i + 1, 0, "\xE2\x94\x9C"); /* ├ */
                    for (int c = 1; c < width - 1; ++c)
                        mvwaddstr(drop, i + 1, c, "\xE2\x94\x80"); /* ─ */
                    mvwaddstr(drop, i + 1, width - 1, "\xE2\x94\xA4"); /* ┤ */
                    continue;
                }
                const char *txt = ent->label;
                if (i == selected) {
                    wattron(drop, COLOR_PAIR(PAIR_MENU_SEL));
                    mvwhline(drop, i + 1, 1, ' ', width - 2);
                    wattroff(drop, COLOR_PAIR(PAIR_MENU_SEL));
                    if (txt[0]) {
                        wattron(drop, COLOR_PAIR(PAIR_MENU_HOT_SEL));
                        mvwaddch(drop, i + 1, 2, (unsigned char)txt[0]);
                        wattroff(drop, COLOR_PAIR(PAIR_MENU_HOT_SEL));
                        wattron(drop, COLOR_PAIR(PAIR_MENU_SEL));
                        mvwaddnstr(drop, i + 1, 3, txt + 1, width - 5);
                        wattroff(drop, COLOR_PAIR(PAIR_MENU_SEL));
                    }
                    wattron(drop, COLOR_PAIR(PAIR_MENU));
                } else {
                    wattron(drop, COLOR_PAIR(PAIR_MENU));
                    mvwhline(drop, i + 1, 1, ' ', width - 2);
                    wattroff(drop, COLOR_PAIR(PAIR_MENU));
                    if (txt[0]) {
                        wattron(drop, COLOR_PAIR(PAIR_MENU_HOT));
                        mvwaddch(drop, i + 1, 2, (unsigned char)txt[0]);
                        wattroff(drop, COLOR_PAIR(PAIR_MENU_HOT));
                        wattron(drop, COLOR_PAIR(PAIR_MENU));
                        mvwaddnstr(drop, i + 1, 3, txt + 1, width - 5);
                    }
                }
            }
            wattroff(drop, COLOR_PAIR(PAIR_MENU));
            touchwin(drop);
            wnoutrefresh(drop);
            doupdate();
            need_drop_redraw = 0;
        }

        key = wgetch(drop);
        if (key == 27 || key == 7 || key == ALT_M) {
            break;
        } else if (key == ALT_D) {
            cur_menu = 0; selected = 0;
        } else if (key == ALT_B) {
            cur_menu = 1; selected = 0;
        } else if (key == ALT_A) {
            cur_menu = 2; selected = 0;
        } else if (key == ALT_N || key == ALT_V) {
            cur_menu = 3; selected = 0;
        } else if (key == KEY_LEFT) {
            cur_menu = (cur_menu + 3) % 4;
            selected = 0;
        } else if (key == KEY_RIGHT) {
            cur_menu = (cur_menu + 1) % 4;
            selected = 0;
        } else if (key == KEY_UP) {
            do {
                selected = (selected + counts[cur_menu] - 1) % counts[cur_menu];
            } while (menus[cur_menu][selected].action < 0);
            need_drop_redraw = 1;
        } else if (key == KEY_DOWN) {
            do {
                selected = (selected + 1) % counts[cur_menu];
            } while (menus[cur_menu][selected].action < 0);
            need_drop_redraw = 1;
        } else if (key == '\n' || key == KEY_ENTER) {
            int act_id = menus[cur_menu][selected].action;
            if (act_id >= 0) {
                delwin(drop);
                app->active_menu = -1;
                draw_screen(app);
                execute_menu_action(app, cur_menu, act_id, done);
                return;
            }
        } else if (key > 32 && key < 127) {
            int low = tolower(key);
            for (int step = 1; step <= counts[cur_menu]; ++step) {
                int idx = (selected + step) % counts[cur_menu];
                if (menus[cur_menu][idx].action >= 0
                    && tolower((unsigned char)menus[cur_menu][idx].label[0]) == low) {
                    selected = idx;
                    need_drop_redraw = 1;
                    break;
                }
            }
        } else if (key == KEY_MOUSE) {
            MEVENT ev;
            if (nc_getmouse(&ev) == OK) {
                mmask_t act = ev.bstate & (BUTTON1_PRESSED | BUTTON1_RELEASED
                                           | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED
                                           | BUTTON1_TRIPLE_CLICKED);
                int is_hover = (act == 0);
                int is_release_only = (ev.bstate & BUTTON1_RELEASED)
                    && !(ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED));

                if (ev.y == 0) {
                    int hit = -1;
                    if (ev.x >= 0 && ev.x <= 3)
                        hit = 0;
                    for (int m = 0; m < 4 && hit < 0; ++m) {
                        if (ev.x >= app->geom.menu_x0[m] && ev.x <= app->geom.menu_x1[m]) {
                            hit = m;
                            break;
                        }
                    }
                    if (hit >= 0) {
                        if (is_hover) {
                            if (hit != cur_menu) {
                                cur_menu = hit;
                                selected = 0;
                                hovered_switched = 1;
                            }
                        } else if (ignore_bar_release && is_release_only) {
                            ignore_bar_release = 0;
                        } else if (ev.bstate & (BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED)) {
                            if (ignore_bar_release) {
                                ignore_bar_release = 0;
                            } else if (hit == cur_menu) {
                                if (hovered_switched)
                                    hovered_switched = 0;
                                else
                                    break;
                            } else {
                                cur_menu = hit;
                                selected = 0;
                                hovered_switched = 0;
                            }
                        } else if (ev.bstate & BUTTON1_PRESSED) {
                            if (hit == cur_menu) {
                                if (hovered_switched) {
                                    hovered_switched = 0;
                                    ignore_bar_release = 1;
                                } else {
                                    break;
                                }
                            } else {
                                cur_menu = hit;
                                selected = 0;
                                hovered_switched = 0;
                                ignore_bar_release = 1;
                            }
                        }
                    } else if (!is_hover && (ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED))) {
                        break;
                    }
                } else if (ev.y >= y + 1 && ev.y < y + height - 1
                           && ev.x > x && ev.x < x + width - 1) {
                    int idx = ev.y - (y + 1);
                    hovered_switched = 0;
                    if (idx < counts[cur_menu] && menus[cur_menu][idx].action >= 0) {
                        if (selected != idx) {
                            selected = idx;
                            need_drop_redraw = 1;
                        }
                        if (!is_hover && (ev.bstate & (BUTTON1_RELEASED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED))) {
                            int act_id = menus[cur_menu][idx].action;
                            delwin(drop);
                            app->active_menu = -1;
                            draw_screen(app);
                            execute_menu_action(app, cur_menu, act_id, done);
                            return;
                        }
                    }
                } else if (!is_hover && (ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED))) {
                    break;
                }
                if (ignore_bar_release && (ev.bstate & BUTTON1_RELEASED))
                    ignore_bar_release = 0;
            }
        }
    }
    if (drop)
        delwin(drop);
    app->active_menu = -1;
}

static void toggle_minimize_c(App *app, int pane_id)
{
    if (pane_id == 1) app->min_project = !app->min_project;
    else if (pane_id == 2) app->min_editor = !app->min_editor;
    else if (pane_id == 3) app->min_output = !app->min_output;
    if (app->maximized_pane == pane_id)
        app->maximized_pane = 0;
}

static void toggle_maximize_c(App *app, int pane_id)
{
    if (pane_id == 1) app->min_project = 0;
    else if (pane_id == 2) app->min_editor = 0;
    else if (pane_id == 3) app->min_output = 0;
    app->maximized_pane = (app->maximized_pane == pane_id) ? 0 : pane_id;
    app->focus_area = (pane_id == 1) ? PANE_PROJECT : (pane_id == 3 ? PANE_OUTPUT : PANE_EDITOR);
    app->output_focus = (pane_id == 3);
}

static void close_pane_c(App *app, int pane_id)
{
    if (pane_id == 2) {
        close_document(app);
        return;
    }
    if (pane_id == 1) app->project_visible = 0;
    else if (pane_id == 3) {
        app->output_visible = 0;
        app->output_focus = 0;
    }
    if (app->maximized_pane == pane_id)
        app->maximized_pane = 0;
    app->focus_area = PANE_EDITOR;
}

static int check_pane_controls(App *app, const PaneBox *box, int pane_id, int y, int x)
{
    if (box->w <= 0 || box->h <= 0 || y != box->y)
        return 0;
    if (x >= box->min_x0 && x <= box->min_x1) { toggle_minimize_c(app, pane_id); return 1; }
    if (x >= box->max_x0 && x <= box->max_x1) { toggle_maximize_c(app, pane_id); return 1; }
    if (x >= box->cls_x0 && x <= box->cls_x1) { close_pane_c(app, pane_id); return 1; }
    return 0;
}

static void place_cursor_from_click(App *app, int doc_idx, const PaneBox *box, int click_y, int click_x)
{
    Document *doc = &app->documents[doc_idx];
    int bh = box->h > 1 ? box->h - 1 : box->h;
    int visible = bh - 2;
    size_t cursor = 0, line_start = 0;
    int cursor_line = 0, first_line;
    if (visible <= 0)
        return;
    while (doc->text[cursor] && cursor < doc->cursor) {
        if (doc->text[cursor] == '\n')
            ++cursor_line;
        ++cursor;
    }
    first_line = cursor_line - visible / 2;
    if (first_line < 0) first_line = 0;
    int target_line = first_line + (click_y - (box->y + 1));
    int target_col = click_x - (box->x + 2);
    if (target_col < 0) target_col = 0;
    int line = 0;
    while (line < target_line && doc->text[line_start]) {
        if (doc->text[line_start++] == '\n')
            ++line;
    }
    int col = 0;
    while (col < target_col && doc->text[line_start] && doc->text[line_start] != '\n') {
        ++line_start;
        ++col;
    }
    doc->cursor = line_start;
    doc->selection_active = 0;
}

static int handle_mouse_event(App *app, int *done)
{
    MEVENT ev;
    int rows, cols;
    mmask_t action_mask = BUTTON1_PRESSED | BUTTON1_RELEASED | BUTTON1_CLICKED
        | BUTTON1_DOUBLE_CLICKED | BUTTON4_PRESSED | BUTTON5_PRESSED;
    if (nc_getmouse(&ev) != OK)
        return 0;
    if (app->drag_mode == 0 && (ev.bstate & action_mask) == 0)
        return 0;
    getmaxyx(stdscr, rows, cols);
    (void)cols;

    if (app->drag_mode != 0) {
        if (ev.bstate & BUTTON1_RELEASED) {
            app->drag_mode = 0;
            return 1;
        }
        if (app->drag_mode == 1)
            app->project_width = ev.x;
        else if (app->drag_mode == 2)
            app->split_width = ev.x - app->geom.editor.x;
        else if (app->drag_mode == 3)
            app->output_height = (rows - 1) - ev.y - 1;
        return 1;
    }

    if (ev.bstate & BUTTON1_PRESSED) {
        if (app->geom.sep_proj_x >= 0 && ev.x == app->geom.sep_proj_x
            && ev.y >= app->geom.sep_proj_y0 && ev.y <= app->geom.sep_proj_y1) {
            app->drag_mode = 1;
            return 1;
        }
        if (app->geom.sep_split_x >= 0 && ev.x == app->geom.sep_split_x
            && ev.y >= app->geom.sep_split_y0 && ev.y <= app->geom.sep_split_y1) {
            app->drag_mode = 2;
            return 1;
        }
        if (app->geom.sep_out_y >= 0 && ev.y == app->geom.sep_out_y
            && ev.x >= app->geom.sep_out_x0 && ev.x <= app->geom.sep_out_x1) {
            app->drag_mode = 3;
            return 1;
        }
    }

    /* 1. Menueleiste (Zeile 0) */
    if (ev.y == 0 && (ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED))) {
        if (ev.x >= 0 && ev.x <= 3) {
            menu_action(app, 0, (ev.bstate & BUTTON1_PRESSED) != 0, done);
            return 1;
        }
        for (int m = 0; m < 4; ++m) {
            if (ev.x >= app->geom.menu_x0[m] && ev.x <= app->geom.menu_x1[m]) {
                menu_action(app, m, (ev.bstate & BUTTON1_PRESSED) != 0, done);
                return 1;
            }
        }
    }

    int is_click = (ev.bstate & (BUTTON1_PRESSED | BUTTON1_CLICKED | BUTTON1_DOUBLE_CLICKED)) != 0;
    int is_wheel = (ev.bstate & (BUTTON4_PRESSED | BUTTON5_PRESSED)) != 0;
    if (!is_click && !is_wheel)
        return 0;

    /* 2. Reiterleiste (Zeile 1, falls mehrere Dateien offen) */
    if (app->count > 1 && ev.y == 1 && is_click) {
        for (int i = 0; i < app->count; ++i) {
            if (ev.x >= app->geom.tab_x0[i] && ev.x <= app->geom.tab_x1[i]) {
                app->active = i;
                app->min_editor = 0;
                app->focus_area = PANE_EDITOR;
                app->output_focus = 0;
                if (app->split && app->count > 1) {
                    int right = (app->split_left + 1) % app->count;
                    if (i != app->split_left && i != right)
                        app->split_left = i;
                    app->active_pane = (i == app->split_left) ? 0 : 1;
                }
                return 1;
            }
        }
    }

    /* 3. Fenster-Schaltflaechen [_][o][X] */
    if (is_click) {
        if (check_pane_controls(app, &app->geom.project, 1, ev.y, ev.x)) return 1;
        if (check_pane_controls(app, &app->geom.output, 3, ev.y, ev.x)) return 1;
        if (app->geom.sep_split_x >= 0) {
            if (check_pane_controls(app, &app->geom.editor_left, 2, ev.y, ev.x)) return 1;
            if (check_pane_controls(app, &app->geom.editor_right, 2, ev.y, ev.x)) return 1;
        } else {
            if (check_pane_controls(app, &app->geom.editor, 2, ev.y, ev.x)) return 1;
        }
    }

    /* 4. Projektbaum-Klicks & Scrollrad */
    {
        PaneBox *pb = &app->geom.project;
        if (pb->w > 0 && pb->h > 0 && !app->min_project
            && ev.x >= pb->x && ev.x < pb->x + pb->w - 1
            && ev.y >= pb->y && ev.y < pb->y + pb->h - 1) {
            app->focus_area = PANE_PROJECT;
            app->output_focus = 0;
            if (ev.bstate & BUTTON4_PRESSED) {
                if (app->tree_selected > 0) --app->tree_selected;
            } else if (ev.bstate & BUTTON5_PRESSED) {
                if (app->tree_selected + 1 < app->tree_count) ++app->tree_selected;
            } else if (is_click && ev.y >= pb->y + 2 && ev.y < pb->y + pb->h - 2) {
                int idx = app->tree_scroll + (ev.y - (pb->y + 2));
                if (idx >= 0 && idx < app->tree_count)
                    activate_tree_row(app, idx);
            }
            return 1;
        }
    }

    /* 5. Ausgabe-Klicks & Scrollrad */
    {
        PaneBox *ob = &app->geom.output;
        if (ob->w > 0 && ob->h > 0 && !app->min_output
            && ev.x >= ob->x && ev.x < ob->x + ob->w - 1
            && ev.y >= ob->y && ev.y < ob->y + ob->h - 1) {
            app->focus_area = PANE_OUTPUT;
            app->output_focus = 1;
            if (ev.bstate & BUTTON4_PRESSED && app->output_scroll > 0)
                --app->output_scroll;
            else if (ev.bstate & BUTTON5_PRESSED)
                ++app->output_scroll;
            return 1;
        }
    }

    /* 6. Editor-Klicks & Scrollrad */
    if (app->geom.sep_split_x >= 0) {
        PaneBox *boxes[2] = {&app->geom.editor_left, &app->geom.editor_right};
        int indices[2] = {app->split_left, (app->split_left + 1) % app->count};
        for (int s = 0; s < 2; ++s) {
            PaneBox *eb = boxes[s];
            if (ev.x >= eb->x && ev.x < eb->x + eb->w - 1
                && ev.y >= eb->y + 1 && ev.y < eb->y + eb->h - 2) {
                app->active_pane = s;
                app->active = indices[s];
                app->focus_area = PANE_EDITOR;
                app->output_focus = 0;
                if (ev.bstate & BUTTON4_PRESSED) edit_at_cursor(&app->documents[app->active], KEY_UP);
                else if (ev.bstate & BUTTON5_PRESSED) edit_at_cursor(&app->documents[app->active], KEY_DOWN);
                else if (is_click) place_cursor_from_click(app, app->active, eb, ev.y, ev.x);
                return 1;
            }
        }
    } else if (app->geom.editor.w > 0 && !app->min_editor) {
        PaneBox *eb = &app->geom.editor;
        if (ev.x >= eb->x && ev.x < eb->x + eb->w - 1
            && ev.y >= eb->y + 1 && ev.y < eb->y + eb->h - 2) {
            app->focus_area = PANE_EDITOR;
            app->output_focus = 0;
            if (ev.bstate & BUTTON4_PRESSED) edit_at_cursor(active_document(app), KEY_UP);
            else if (ev.bstate & BUTTON5_PRESSED) edit_at_cursor(active_document(app), KEY_DOWN);
            else if (is_click) place_cursor_from_click(app, app->active, eb, ev.y, ev.x);
            return 1;
        }
    }
    return 0;
}

int main(void)
{
    App *app_ptr = (App *)calloc(1, sizeof(App));
    int key, done = 0;
    if (!app_ptr) {
        fprintf(stderr, "Nicht genug Arbeitsspeicher.\n");
        return 1;
    }
    #define app (*app_ptr)
    snprintf(app.fqbn, sizeof(app.fqbn), "arduino:avr:nano");
    snprintf(app.port, sizeof(app.port), "COM7");
    app.baud = 9600;
    app.count = 1;
    app.project_visible = 1;
    app.output_visible = 1;
    app.output_height = 8;
    app.project_width = 25;
    app.active_menu = -1;
    GetCurrentDirectoryA(sizeof(app.project_root), app.project_root);
    rebuild_project_tree(&app);
    init_document(&app.documents[0]);
    set_message(&app, "F1 Hilfe  |  F3 Datei oeffnen  |  F4 Board und Port  |  Alt+P Projektbaum");
    if (!_isatty(_fileno(stdin)) || !_isatty(_fileno(stdout))) {
        fprintf(stderr, "RetroIDE-C benoetigt ein interaktives Terminal.\n");
        free_document(&app.documents[0]);
        free(app_ptr);
        return 1;
    }
    initscr();
    raw();
    noecho();
    keypad(stdscr, TRUE);
    mousemask(ALL_MOUSE_EVENTS | REPORT_MOUSE_POSITION, NULL);
    mouseinterval(0);
    {
        HANDLE h_in = GetStdHandle(STD_INPUT_HANDLE);
        DWORD con_mode = 0;
        if (h_in != INVALID_HANDLE_VALUE && GetConsoleMode(h_in, &con_mode)) {
            con_mode |= ENABLE_MOUSE_INPUT | ENABLE_EXTENDED_FLAGS;
            con_mode &= ~ENABLE_QUICK_EDIT_MODE;
            SetConsoleMode(h_in, con_mode);
        }
    }
    if (has_colors()) {
        start_color();
        init_pair(PAIR_EDITOR, COLOR_YELLOW, COLOR_BLUE);
        init_pair(PAIR_KW, COLOR_WHITE, COLOR_BLUE);
        init_pair(PAIR_STR, COLOR_CYAN, COLOR_BLUE);
        init_pair(PAIR_COM, COLOR_CYAN, COLOR_BLUE);
        init_pair(PAIR_PRE, COLOR_GREEN, COLOR_BLUE);
        init_pair(PAIR_NUM, COLOR_WHITE, COLOR_BLUE);
        init_pair(PAIR_HEADER, COLOR_BLACK, COLOR_CYAN);
        init_pair(PAIR_MENU, COLOR_BLACK, COLOR_WHITE);
        init_pair(PAIR_TAB_ACT, COLOR_WHITE, COLOR_BLUE);
        init_pair(PAIR_TREE_ROOT, COLOR_BLUE, COLOR_CYAN);
        init_pair(PAIR_SHADOW, COLOR_BLACK, COLOR_BLACK);
        init_pair(PAIR_OUTPUT, COLOR_BLACK, COLOR_CYAN);
        init_pair(PAIR_SEP, COLOR_CYAN, COLOR_BLUE);
        init_pair(PAIR_ED_BORDER, COLOR_WHITE, COLOR_BLUE);
        init_pair(PAIR_ED_CTRL, COLOR_GREEN, COLOR_BLUE);
        init_pair(PAIR_SCROLLBAR, COLOR_BLUE, COLOR_CYAN);
        init_pair(PAIR_MENU_HOT, COLOR_RED, COLOR_WHITE);
        init_pair(PAIR_MENU_SEL, COLOR_BLACK, COLOR_GREEN);
        init_pair(PAIR_DLG_BORDER, (COLORS >= 16) ? (COLOR_WHITE + 8) : COLOR_BLACK, COLOR_WHITE);
        init_pair(PAIR_DLG_CTRL, COLOR_GREEN, COLOR_WHITE);
        init_pair(PAIR_MENU_HOT_SEL, COLOR_RED, COLOR_GREEN);
        init_pair(PAIR_DLG_BTN, (COLORS >= 16) ? (COLOR_WHITE + 8) : COLOR_WHITE, COLOR_GREEN);
    }
    int need_redraw = 1;
    while (!done) {
        Document *doc;
        if (need_redraw)
            draw_screen(&app);
        need_redraw = 1;
        key = getch();
        doc = active_document(&app);
        if (key == KEY_RESIZE)
            continue;
        if (key == KEY_MOUSE) {
            need_redraw = handle_mouse_event(&app, &done);
            continue;
        }
        if (key == KEY_F(1)) {
            help_c(&app);
        } else if (key == KEY_F(2)) {
            save_document(&app, 0);
        } else if (key == KEY_F(3)) {
            open_dialog(&app);
        } else if (key == KEY_F(4)) {
            configure_board(&app);
        } else if (key == KEY_F(5)) {
            compile_document(&app, 0);
        } else if (key == KEY_F(6)) {
            compile_document(&app, 1);
        } else if (key == KEY_F(7)) {
            switch_focus_c(&app);
        } else if (key == KEY_F(8)) {
            save_document(&app, 1);
        } else if (key == KEY_F(9)) {
            new_document(&app);
        } else if (key == KEY_F(10) || key == 17) {
            if (confirm_quit(&app))
                done = 1;
        } else if (key == KEY_F(11)) {
            app.active = (app.active + 1) % app.count;
            if (app.split && app.count > 1)
                app.split_left = app.active;
        } else if (key == KEY_F(12)) {
            app.split = !app.split;
            app.split_left = app.active;
            set_message(&app, app.split ? "Geteilte Ansicht aktiviert." : "Geteilte Ansicht deaktiviert.");
        } else if (key == 23) {
            close_document(&app);
        } else if (key == 6) {
            search_text(&app);
        } else if (key == 18) {
            replace_all(&app);
        } else if (key == 7 || key == 12) {
            goto_line(&app);
        } else if (key == 14) {
            find_next(&app);
        } else if (key == 26) {
            restore_undo(doc, -1);
        } else if (key == 25) {
            restore_undo(doc, 1);
        } else if (key == 3) {
            clipboard(&app, 0);
        } else if (key == 24) {
            clipboard(&app, 1);
        } else if (key == 22) {
            paste_clipboard(&app);
        } else if (key == 0 && app.focus_area == PANE_EDITOR) {
            doc->selection_anchor = doc->cursor;
            doc->selection_active = 1;
            set_message(&app, "Markierung begonnen: Cursor bewegen, dann Ctrl+C oder Ctrl+X.");
        } else if (key == '\t' && app.split && app.count > 1 && app.focus_area == PANE_EDITOR) {
            app.active_pane = 1 - app.active_pane;
            app.active = (app.split_left + app.active_pane) % app.count;
        } else if (key == ALT_M) {
            menu_action(&app, 0, 0, &done);
        } else if (key == ALT_D) {
            menu_action(&app, 0, 0, &done);
        } else if (key == ALT_B) {
            menu_action(&app, 1, 0, &done);
        } else if (key == ALT_A) {
            menu_action(&app, 2, 0, &done);
        } else if (key == ALT_N || key == ALT_V) {
            menu_action(&app, 3, 0, &done);
        } else if (key == ALT_E) {
            show_build_diagnostics(&app);
        } else if (key == ALT_C) {
            complete_word(&app);
        } else if (key == ALT_R) {
            replace_all(&app);
        } else if (key == ALT_F) {
            format_document(&app);
        } else if (key == ALT_P) {
            show_project_pane(&app);
        } else if (key == 27) {
            nodelay(stdscr, TRUE);
            int next = getch();
            nodelay(stdscr, FALSE);
            if (next == 'm' || next == 'M' || next == 'd' || next == 'D')
                menu_action(&app, 0, 0, &done);
            else if (next == 'b' || next == 'B')
                menu_action(&app, 1, 0, &done);
            else if (next == 'a' || next == 'A')
                menu_action(&app, 2, 0, &done);
            else if (next == 'n' || next == 'N' || next == 'v' || next == 'V')
                menu_action(&app, 3, 0, &done);
            else if (next == 'e' || next == 'E')
                show_build_diagnostics(&app);
            else if (next == 'c' || next == 'C')
                complete_word(&app);
            else if (next == 'r' || next == 'R')
                replace_all(&app);
            else if (next == 'f' || next == 'F')
                format_document(&app);
            else if (next == 'p' || next == 'P')
                show_project_pane(&app);
            else
                doc->selection_active = 0;
        } else if (app.focus_area == PANE_PROJECT) {
            if (key == KEY_UP && app.tree_selected > 0) --app.tree_selected;
            else if (key == KEY_DOWN && app.tree_selected + 1 < app.tree_count) ++app.tree_selected;
            else if (key == KEY_RIGHT && app.tree_selected < app.tree_count && app.tree_rows[app.tree_selected].directory) {
                toggle_tree_dir(&app, app.tree_rows[app.tree_selected].path, 1);
                rebuild_project_tree(&app);
            } else if (key == KEY_LEFT && app.tree_selected < app.tree_count && app.tree_rows[app.tree_selected].directory) {
                toggle_tree_dir(&app, app.tree_rows[app.tree_selected].path, 0);
                rebuild_project_tree(&app);
            } else if (key == '\n' || key == KEY_ENTER) {
                activate_tree_row(&app, app.tree_selected);
            }
        } else if (app.focus_area == PANE_OUTPUT) {
            if (key == KEY_UP && app.output_scroll > 0) --app.output_scroll;
            else if (key == KEY_DOWN) ++app.output_scroll;
            else if (key == KEY_PPAGE) app.output_scroll = app.output_scroll > 5 ? app.output_scroll - 5 : 0;
            else if (key == KEY_NPAGE) app.output_scroll += 5;
            else if (key == '\n' || key == KEY_ENTER) { app.focus_area = PANE_EDITOR; app.output_focus = 0; }
        } else if (app.focus_area == PANE_EDITOR) {
            if (key == KEY_LEFT || key == KEY_RIGHT || key == KEY_UP
                || key == KEY_DOWN || key == KEY_HOME || key == KEY_END
                || key == KEY_BACKSPACE || key == 8 || key == 127
                || key == KEY_DC || key == KEY_ENTER
                || key == '\n' || key == '\t' || (key >= 32 && key <= 255)) {
                int mutating = (key >= 32 && key <= 255) || key == '\n'
                    || key == KEY_ENTER || key == KEY_BACKSPACE || key == 8
                    || key == 127 || key == KEY_DC || key == '\t';
                int selection_deleted = 0;
                if (mutating)
                    store_undo(doc);
                if (mutating && doc->selection_active
                    && doc->selection_anchor != doc->cursor) {
                    size_t from = doc->selection_anchor < doc->cursor
                        ? doc->selection_anchor : doc->cursor;
                    size_t to = doc->selection_anchor > doc->cursor
                        ? doc->selection_anchor : doc->cursor;
                    erase_range(doc, from, to);
                    doc->selection_active = 0;
                    selection_deleted = 1;
                }
                if (!(selection_deleted && (key == KEY_BACKSPACE || key == 8
                                            || key == 127 || key == KEY_DC)))
                    edit_at_cursor(doc, key);
            }
        }
    }
    endwin();
    for (int i = 0; i < app.count; ++i)
        free_document(&app.documents[i]);
    #undef app
    free(app_ptr);
    return 0;
}
