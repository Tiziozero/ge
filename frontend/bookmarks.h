#pragma once
#include <stdbool.h>

// Files marked for quick return, one list per project folder (the folder ge runs in).
// The list grows as needed; Alt+Shift+1 to 9 reach the first nine.
//
// All projects share one text file in the user's app data folder (on Windows,
// %APPDATA%\ge\bookmarks.txt), so nothing is written into the projects themselves:
//
//     [C:/Users/you/code/ge]
//     1220 frontend/main.c
//     1 engine/editor.c
//
// A folder in brackets starts each project. Each bookmark is the line to return to, a space,
// then the path: relative to the project when it is inside it, otherwise in full.

typedef struct {
    char *path; /* as stored: forward slashes, relative to the project where possible */
    int line;   /* counted from 1; 0 when not known */
} Bookmark;

typedef struct {
    char *root; /* the project folder: full path, forward slashes, no slash at the end */
    Bookmark *items;
    int count, capacity;
} Bookmarks;

// Read this project's bookmarks again, so changes from another ge window are not lost.
bool bookmarks_load(Bookmarks *b);
// Write this project's bookmarks, keeping every other project's as they were.
bool bookmarks_save(const Bookmarks *b);
void bookmarks_free(Bookmarks *b);

// The stored form of a path: relative to the project when inside it. Free with SDL_free.
char *bookmark_name(const Bookmarks *b, const char *path);
// The full path to open for a bookmark. Free with SDL_free.
char *bookmark_path(const Bookmarks *b, int index);
// The bookmark for a file, or -1. path may be in any form a pane holds.
int bookmark_find(const Bookmarks *b, const char *path);

bool bookmark_add(Bookmarks *b, const char *path, int line);
bool bookmark_rename(Bookmarks *b, int index, const char *path);
void bookmark_remove(Bookmarks *b, int index);
void bookmark_swap(Bookmarks *b, int first, int second);
