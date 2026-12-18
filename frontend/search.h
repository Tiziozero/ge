#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

enum { RESULT_LIMIT=1000 };
typedef struct {
    char *path;
    size_t offset;
    int line;
    char excerpt[128];
    unsigned char mark, mark_len; /* where the match sits in the excerpt */
} Match;

typedef struct {
    Command mode;
    char query[256];
    size_t cursor, anchor; /* where typing goes in query */
    Pane origin;
    bool found, failed, reverse;
    int selected;
    SDL_Thread *thread;
    SDL_AtomicInt cancel, count, done;
    Match hits[RESULT_LIMIT];
    // Files under the folder, listed once while the box is open, skipping what .gitignore names.
    SDL_Thread *lister;
    SDL_AtomicInt listed, stop_listing;
    char **files;
    int file_count, file_capacity;
} Search;

void search_reset(Search *s);
void search_update(Search *s, Editor *e);
void search_key(Search *s, Editor *e, const char *text, Command cmd);
void search_marks(const Search *s, const char *path, bool *marked);
