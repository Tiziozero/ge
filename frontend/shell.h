#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

typedef struct {
    char *entries[50];
    int count, at;
    char draft[4096];
} CommandHistory;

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
