#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

enum { RESULT_LIMIT=256 };
typedef struct {
    char *path;
    size_t offset;
    int line;
    char excerpt[128];
} Match;

typedef struct {
    Command mode;
    char query[256];
    Pane origin;
    bool found, failed, reverse;
    int selected;
    SDL_Thread *thread;
    SDL_AtomicInt cancel, count, done;
    Match hits[RESULT_LIMIT];
} Search;

void search_reset(Search *s);
void search_update(Search *s, Editor *e);
void search_key(Search *s, Editor *e, const char *text, Command cmd);
