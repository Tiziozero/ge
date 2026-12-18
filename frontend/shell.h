#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

typedef struct {
#ifdef _WIN32
    void *process, *pipe;
#else
    SDL_Process *process;
#endif
    char command[4096], output[16384];
    size_t cursor, anchor;  /* where typing goes in command */
    char *history[50];      /* earlier commands, oldest first */
    int history_count, history_at;
    char draft[4096];       /* what was being typed before going back through history */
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
