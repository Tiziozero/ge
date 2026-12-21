#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "types.h"

typedef struct {
    char *bytes;
    size_t length, capacity;
    bool dirty, crlf;
    u64 changes; /* counts edits, so a language server knows when to look again */
    size_t edited_from;    /* the first byte any edit touched since the view last caught up; SIZE_MAX for none */
} Document;

typedef struct {
    size_t cursor, top, left;
} Pane;

enum { MAX_PANES=16, MAX_TABS=9 };
typedef struct { int x, y, w, h; } Rect;
typedef struct {
    int first, second;
    bool stacked;
    float ratio;
    Rect area, divider;
} Branch;

typedef struct {
    Rect boxes[MAX_PANES];
    Branch branches[MAX_PANES-1];
    int count, focus, root;
} Tab;

typedef struct Edit Edit;
typedef struct {
    Edit *roots, *current, *saved, *allocated;
    bool joining, linewise, backward; /* backward: the last search went up */
    char *reg;
    Document doc;
    Pane caret;
    char query[256];
} Editor;


typedef enum { LEFT, RIGHT, UP, DOWN, HOME, END, BACKSPACE, DELETE_NEXT } Action;

bool init_editor(Editor *e, const char *bytes, size_t length);
Pane *focused(Editor *e);
size_t next_char(const Document *d, size_t pos);
size_t line_start(const Document *d, size_t pos);
size_t line_end(const Document *d, size_t pos);
size_t column(const Document *d, size_t pos);
size_t at_column(const Document *d, size_t start, size_t col);
// How many columns a tab character spans (the tab_width setting), and the column after a tab at col.
void set_tab_width(int width);
size_t tab_stop(size_t col);
// The 0-based line that pos sits on.
int line_of(const Document *d, size_t pos);
bool insert(Editor *e, const char *text);
void action(Editor *e, Action key);
bool split(Tab *tab, bool stacked);
void close_pane(Tab *tab);
void layout(Tab *tab, Rect area);
void focus_direction(Tab *tab, Action dir);
void half_page(Editor *e, int rows, bool down);
void reveal_cursor(const Document *d, Pane *p, int rows, size_t cols, int margin);
void center_cursor(const Document *d, Pane *p, int rows);
size_t previous(const Document *d, size_t pos);
bool replace(Editor *e, size_t first, size_t last, const char *text);
void destroy_editor(Editor *e);
void history_step(Editor *e, bool redo, bool alternate);
bool find_match(Editor *e, const char *query, bool reverse, bool inclusive);
void resize_pane(Tab *t, bool vertical, int pixels);
int pane_at(const Tab *tab, int x, int y);
void swap_panes(Tab *tab, int first, int second);
void move_pane(Tab *tab, Action direction);
void drag_divider(Tab *tab, int index, int position);
int reveal_line(int top, int line, int rows, int margin, int max_top);
int line_in_view(int line, int top, int rows, int margin, int max_top);
void scroll_view(Editor *e, int lines, int rows, int margin);
bool set_register(Editor *e, const char *text, bool linewise);
size_t offset_at(const Document *d, int line, int col);
