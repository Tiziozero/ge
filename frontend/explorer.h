#pragma once
#include <SDL3/SDL.h>

typedef struct { char *name; bool directory; } Entry;
typedef struct {
    char *dir;
    Entry *entries;
    int count, capacity, selected, top;
} Explorer;

bool browse(Explorer *x, const char *path);
void clear_explorer(Explorer *x);
char *explorer_key(Explorer *x, const char *key);
