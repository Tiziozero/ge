#pragma once
#include "shell.h"
#include "terminal.h"
#include "chat.h"
#include "transcript.h"
#include "explorer.h"
#include "search.h"
#include "lsp.h"
#include "wallpaper.h"
#include "popup.h"
#include "textcache.h"
#include "complete.h"
#include "../engine/modal.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

typedef enum { PANEL_EDITOR, PANEL_EXPLORER, PANEL_TERMINAL, PANEL_IMAGE, PANEL_CHAT } PanelKind;
typedef struct {
    SDL_Texture *texture;
    float scale, pan_x, pan_y; /* zero scale fits the available pane */
} ImageView;

typedef struct Highlight Highlight;
typedef struct {
    PanelKind kind;
    unsigned id;      /* never reused, so work that finishes later can tell if its pane is still there */
    char *path;
    FileDiagnostics *diagnostics; /* the pane's own copy of what every server found in its file, or NULL */
    u64 diagnostics_key; /* which versions of the servers' lists that copy was made from */
    Highlight *highlight; /* where highlighting and line numbers stood at points down the file */
    Editor editor;
    union { Explorer explorer; Terminal *terminal; ImageView image; Transcript transcript; };
} Panel;
typedef struct { Tab layout; Panel panels[MAX_PANES]; } Page;
typedef struct { Page pages[MAX_TABS]; int active, count; } Workspace;

typedef struct {
    const char *heading, *detail, *buttons[3];
    int count, selected; /* zero count means no dialog is open */
    Rect boxes[3];
} Dialog;

typedef struct {
    Chat chat;
    unsigned chat_revision;
    Workspace *workspace;
    SDL_Renderer *renderer;
    TTF_Font *font, *ui_font;
    int cell, height, size, bar;
    int moving, drop;
    int dragging;
    Rect tabs[MAX_TABS];
    char sequence[48];
    Theme theme;
    Modal modal;
    Shell shell;
    Search search;
    FileAction file_action;
    char entry_name[1024];
    size_t entry_cursor, entry_anchor; /* text between them is selected */
    Dialog dialog;
    Popup popup;
    char notice[1024];
    char recording; /* the macro being recorded, or zero */
    char hint[128]; /* a quiet confirmation in the status bar */
    char *hover;    /* a language server's note on the name under the cursor, until the next key */
    Completion completion; /* words offered while typing, after ctrl+x */
    int caret_x, caret_y; /* where the focused file's cursor was last drawn */
    int caret_line;       /* its 0-based line, or -1 when this frame did not draw it */
    FileList clip;  /* files waiting to be pasted inside ge */
    Backdrop backdrop;
    const Keymap *keys; /* settings from init.lua, including syntax rules */
    unsigned config_serial; /* changes each time init.lua is loaded, so work kept from its rules is redone */
    TextCache *text;    /* text already rendered, for drawing again */
} View;

bool set_font(View *view,const char *path,int size);
int visible_rows(View *v, Rect box);
int explorer_rows(View *v, Rect box);
// How many rows of the popup fit on screen at once.
int popup_rows(View *v);
void draw(View *view);
void zoom_image(View *v, ImageView *image, Rect box, Command cmd);
int tab_at(const View *view, float x, float y);
int entry_at(const View *view, float x, float y);
void pointer(View *view, float x, float y, bool press);
Mode pane_mode(const View *v, const Panel *p);
const char *syntax_name(const Keymap *keys, const char *path);
// The highlighting rules for a file, chosen by its extension, or NULL.
const Syntax *syntax_for(const Keymap *keys, const char *path);
// Let go of what a pane kept for highlighting, as it closes.
void forget_highlight(Panel *p);
