#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

// Language servers: programs such as clangd that report errors and find definitions.
// ge talks to each one over its standard input and output (the Language Server Protocol).

typedef struct {
    int line, col, end_line, end_col; /* 0-based; columns count bytes */
    int severity;                     /* 1 error, 2 warning, 3 information, 4 hint */
    char *message;
} Diagnostic;

typedef struct {
    char *path;
    Diagnostic *items;
    int count, errors, warnings;
    u64 stamp; /* new each time the list changes, so a copy can tell it is out of date */
} FileDiagnostics;

// Free the list's items and messages (not the path or the struct itself).
void lsp_free_diagnostics(FileDiagnostics *f);

typedef struct Lsp Lsp;

// Posted when a server has sent something, to wake the main loop.
extern Uint32 lsp_event;

// root is the project folder, or NULL for the folder ge runs in.
Lsp *lsp_start(const LspServer *server, const char *root);
void lsp_stop(Lsp *l);
const char *lsp_failure(Lsp *l); /* why the server stopped, or NULL while it runs */
// Handle what the server sent. True when something on screen may have changed.
bool lsp_poll(Lsp *l);
// Keep the server's copy of an open file current. Call for every open file each frame:
// changes go out after a short pause, or at once when now is set.
void lsp_sync(Lsp *l, const char *path, const char *language, const Document *d, bool now);
// Close the server's copies of files that were not synced since the last call.
void lsp_forget_unseen(Lsp *l);
const FileDiagnostics *lsp_diagnostics(const Lsp *l, const char *path);
// Ask where the name at a 0-based line and byte column is defined.
bool lsp_definition(Lsp *l, const char *path, int line, int col);
// The answer to the last definition request, once it has come: true when there is one.
// found is false when the server knew of no definition. path is relative to the folder where possible.
bool lsp_take_definition(Lsp *l, bool *found, char *path, size_t size, int *line, int *col);
bool lsp_busy(const Lsp *l);
bool lsp_same_file(const Lsp *l, const char *a, const char *b);
// Ask what the name at a 0-based line and byte column is: its type, signature and docs.
bool lsp_hover(Lsp *l, const char *path, int line, int col);
// The answer, once it has come (answered is then true). The caller frees the text with SDL_free;
// it is NULL when the server had nothing to say.
char *lsp_take_hover(Lsp *l, bool *answered);
// A suggestion for the text at the cursor, from textDocument/completion.
typedef struct {
    char *label;    /* shown in the list */
    char *insert;   /* what goes in its place */
    char *filter;   /* what the typed text is matched against */
    char *detail;   /* a type or signature, or NULL */
    char *sort;     /* the server's order */
    int line, col;  /* 0-based, columns in bytes: where the text it replaces starts; line -1 for no place given */
} LspCompletion;

// Ask for suggestions at a 0-based line and byte column.
bool lsp_completion(Lsp *l, const char *path, int line, int col);
// The answer, once it has come (answered is then true), in the server's order. The caller frees it
// with lsp_free_completions. NULL with answered set means the server had none.
LspCompletion *lsp_take_completion(Lsp *l, bool *answered, int *count);
void lsp_free_completions(LspCompletion *items, int count);
// An error the server asked ge to show (window/showMessage), once; the caller frees it with SDL_free.
char *lsp_take_message(Lsp *l);

// Tell the server a file was saved; some run their full checks only then.
void lsp_saved(Lsp *l, const char *path);
