#pragma once
#include <SDL3/SDL.h>
#include "../engine/modal.h"

typedef struct {
    char *name;
    bool directory, marked;
    Uint64 size;
    SDL_Time modified;
    char size_text[12], date_text[20]; /* as the explorer shows them, written once when listed */
} Entry;
typedef enum { SORT_NAME, SORT_MODIFIED, SORT_SIZE, SORT_COUNT } SortMode;
typedef struct {
    char *dir;
    Entry *entries;
    int *visible;
    int count, total, capacity, selected, top;
    int range; /* one past the visible row where a range selection began, or zero */
    SortMode sort;
    bool hide_dots;
    char filter[256];
} Explorer;

typedef enum {
    ENTRY_FILE_IDLE, ENTRY_FILE_CREATE, ENTRY_FOLDER_CREATE, ENTRY_FILE_RENAME,
    ENTRY_FILE_DELETE, ENTRY_FILTER, ENTRY_OPEN, ENTRY_SAVE, ENTRY_MOVE,
    ENTRY_CWD, ENTRY_BOOKMARK_ADD, ENTRY_BOOKMARK_EDIT, ENTRY_LUA, ENTRY_COMMAND
} FileAction;

typedef struct { char **paths; int count; bool cut; } FileList;

// A copy, move or delete that runs on its own thread.
typedef enum { JOB_COPY, JOB_MOVE, JOB_DELETE } JobKind;
typedef struct {
    JobKind kind;
    bool replace;       /* otherwise a clashing name gets a number */
    const FileList *files;
    const char *dir;    /* destination, ending in a slash */
    char **results;     /* new path of each finished item, NULL when untouched */
    char error[512];
    SDL_AtomicInt cancel, progress, done;
} FileJob;

bool browse(Explorer *x, const char *path);
// Sort again after x->sort changed, keeping the selection on the same entry. Nothing is reread.
void sort_entries(Explorer *x);
// A size as the explorer shows it, such as "4.2 MB".
void format_size(char *out, size_t n, Uint64 bytes);
void clear_explorer(Explorer *x);
char *explorer_action(Explorer *x, Command cmd, unsigned count, int rows);
void explorer_seek(Explorer *x, const char *target, bool back, unsigned count);
void filter_entries(Explorer *x,const char *query);
Entry visible_entry(const Explorer *x,int index);
bool change_entry(FileAction action,const char *oldpath,const char *path);
bool same_path(const char *first,const char *second);
char *path_below(const char *folder,const char *path);

const char *base_name(const char *path);
// The full path of a file or folder, relative ones taken from the current folder. Free with SDL_free.
char *absolute_path(const char *path);
char *document_path(const char *path);
bool set_working_directory(const char *path);
bool write_file(const char *path,const void *bytes,size_t length);
bool path_exists(const char *path);
bool entry_chosen(const Explorer *x,int index);
int chosen_count(const Explorer *x);
void commit_range(Explorer *x);
void clear_marks(Explorer *x);
void select_name(Explorer *x,const char *name);
bool chosen_files(const Explorer *x,FileList *out);
void free_files(FileList *files);
int SDLCALL run_file_job(void *job);
bool files_to_os(const FileList *files);
bool files_from_os(FileList *out);
void clear_os_files(void);
bool start_new_window(void);
void round_corners(SDL_Window *window);
