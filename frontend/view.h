#pragma once
#include "shell.h"
#include "terminal.h"
#include "explorer.h"
#include "search.h"
#include "lsp.h"
#include "wallpaper.h"
#include "../engine/modal.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

typedef enum { PANEL_EDITOR, PANEL_EXPLORER, PANEL_TERMINAL, PANEL_IMAGE } PanelKind;
typedef struct {
    SDL_Texture *texture;
    float scale, pan_x, pan_y; /* zero scale fits the available pane */
} ImageView;

typedef struct {
    PanelKind kind;
    char *path;
    const FileDiagnostics *diagnostics; /* from a language server, refreshed every frame */
    Editor editor;
    union { Explorer explorer; Terminal *terminal; ImageView image; };
} Panel;
typedef struct { Tab layout; Panel panels[MAX_PANES]; } Page;
typedef struct { Page pages[MAX_TABS]; int active, count; } Workspace;

typedef struct {
    const char *heading, *detail, *buttons[3];
    int count, selected; /* zero count means no dialog is open */
    Rect boxes[3];
} Dialog;

typedef struct {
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
    char notice[1024];
    char recording; /* the macro being recorded, or zero */
    char hint[128]; /* a quiet confirmation in the status bar */
    char *hover;    /* a language server's note on the name under the cursor, until the next key */
    int caret_x, caret_y; /* where the focused file's cursor was last drawn */
    FileList clip;  /* files waiting to be pasted inside ge */
    Backdrop backdrop;
    const Keymap *keys; /* settings from init.lua, including syntax rules */
} View;

bool set_font(View *view,const char *path,int size);
int visible_rows(View *v, Rect box);
int explorer_rows(View *v, Rect box);
void draw(View *view);
void zoom_image(View *v, ImageView *image, Rect box, Command cmd);
int tab_at(const View *view, float x, float y);
int entry_at(const View *view, float x, float y);
void pointer(View *view, float x, float y, bool press);
Mode pane_mode(const View *v, const Panel *p);
const char *syntax_name(const Keymap *keys, const char *path);
