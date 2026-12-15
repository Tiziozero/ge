#pragma once
#include <SDL3/SDL.h>

typedef struct {
    SDL_Process *process;
    char command[4096], output[16384];
    size_t used, received;
    bool editing, visible, persistent;
    char input[4100];
    size_t sent, queued;
    int status;
} Shell;

void shell_start(Shell *s);
void shell_poll(Shell *s);
void shell_input(Shell *s, const char *token, bool printable);
void terminal_open(Shell *s);
