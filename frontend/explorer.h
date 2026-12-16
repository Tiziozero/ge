#pragma once
#include <SDL3/SDL.h>
#include "../engine/modal.h"

typedef struct { char *name; bool directory; } Entry;
typedef struct {
    char *dir;
    Entry *entries;
    int *visible;
    int count, total, capacity, selected, top;
    char filter[256];
} Explorer;

typedef enum {
    ENTRY_FILE_IDLE, ENTRY_FILE_CREATE, ENTRY_FOLDER_CREATE, ENTRY_FILE_RENAME,
    ENTRY_FILE_DELETE, ENTRY_FILTER, ENTRY_OPEN, ENTRY_SAVE
} FileAction;

bool browse(Explorer *x, const char *path);
void clear_explorer(Explorer *x);
char *explorer_action(Explorer *x, Command cmd, unsigned count, int rows);
void explorer_seek(Explorer *x, const char *target, bool back, unsigned count);
void filter_entries(Explorer *x,const char *query);
Entry visible_entry(const Explorer *x,int index);
bool change_entry(FileAction action,const char *oldpath,const char *path);
bool same_path(const char *first,const char *second);
