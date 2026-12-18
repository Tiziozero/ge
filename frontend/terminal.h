#pragma once
#include "pty_backend.h"
#include <vterm.h>

typedef struct {
    Pty *pty;
    VTerm *vt;
    VTermScreen *screen;
    int rows, cols, anchor, end;
    bool dragging;
    bool readline;  /* word keys for bash, zsh and fish rather than PowerShell */
    char *queue;
    size_t queued, offset, capacity;
} Terminal;

Terminal *terminal_open(int cols,int rows);
void terminal_close(Terminal *t);
void terminal_size(Terminal *t,int cols,int rows);
bool terminal_poll(Terminal *t);
void terminal_input(Terminal *t,const char *key,bool text);
bool terminal_copy(Terminal *t);
void terminal_paste(Terminal *t,char *text);
