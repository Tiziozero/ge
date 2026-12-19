#pragma once
#include "pty_backend.h"
#include "../engine/modal.h"
#include <vterm.h>

// One cell of a line that scrolled off the top of the screen.
typedef struct {
    uint32_t ch;
    VTermColor fg, bg;
    bool reverse;
    unsigned char width;
} TermCell;
typedef struct { TermCell *cells; int count; } TermLine;
// Lines are counted from the oldest one kept: history first, then the screen.
typedef struct { int line, col; } TermPos;

typedef struct {
    Pty *pty;
    char *start_dir;
    VTerm *vt;
    VTermScreen *screen;
    int rows, cols;
    bool dragging;
    bool readline;  /* word keys for bash, zsh and fish rather than PowerShell */
    char *queue;
    size_t queued, offset, capacity;
    TermLine *history;    /* a ring of up to limit lines, the oldest at first */
    int kept, first, limit;
    int scroll;           /* how many lines the view sits above the live screen */
    bool browsing;        /* keys move a cursor over the text instead of going to the shell */
    bool selected, whole; /* a selection exists; whole: it takes entire lines */
    TermPos cursor, anchor, end;
    int want;             /* the column up and down try to keep */
    char query[256];      /* the last search, for n and N */
    bool backward;        /* it went up (?), so n goes up too */
    TermPos found;        /* the match on show, found_len characters long */
    int found_len;
} Terminal;

typedef enum { TERM_IGNORED, TERM_DONE, TERM_COPIED, TERM_COPY_FAILED, TERM_NOT_FOUND } TermResult;

Terminal *terminal_open(int cols,int rows,const char *dir);
void terminal_close(Terminal *t);
void terminal_size(Terminal *t,int cols,int rows);
void terminal_limit(Terminal *t,int lines);
bool terminal_poll(Terminal *t);
void terminal_input(Terminal *t,const char *key,bool text);
bool terminal_copy(Terminal *t);
void terminal_paste(Terminal *t,char *text);
int terminal_top(const Terminal *t);
void terminal_cell(Terminal *t,int line,int col,VTermScreenCell *out);
bool terminal_chosen(const Terminal *t,int line,int col);
void terminal_browse(Terminal *t,bool on);
TermResult terminal_command(Terminal *t,Command cmd,unsigned count,int margin,bool center);
void terminal_wheel(Terminal *t,int lines,int margin);
void terminal_point(Terminal *t,int row,int col,bool press);
bool terminal_find(Terminal *t,const char *query,bool back,int margin);
