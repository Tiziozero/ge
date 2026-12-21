#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

// Earlier commands for Up and Down to bring back. A history with a file keeps them there, so they
// outlast ge and are shared by every window: remembering one reads the file, adds it and writes
// the file back, and history_load reads in what other windows have added since.
typedef struct {
    char *entries[200];
    int count, at;
    char draft[4096];
    char *file;  /* where it is kept, or NULL to keep it for this window only */
} CommandHistory;

// Keep the history in a file of this name in ge's folder of user data, and read it in.
void history_keep(CommandHistory *h,const char *name);
void history_load(CommandHistory *h);
void history_remember(CommandHistory *h,const char *command);
const char *history_recall(CommandHistory *h,const char *draft,bool back);
void history_clear(CommandHistory *h);

typedef struct {
#ifdef _WIN32
    void *process, *pipe;
#else
    SDL_Process *process;
#endif
    char command[4096], output[16384];
    size_t cursor, anchor;  /* where typing goes in command */
    CommandHistory history;
    char dir[1024]; /* where the command runs, or empty for the current directory */
    size_t used, received;
    bool editing, visible;
    int status;
} Shell;

void shell_start(Shell *s);
void shell_poll(Shell *s);
void shell_open(Shell *s);
void shell_input(Shell *s, const char *text, Command cmd);

void shell_destroy(Shell *s);
