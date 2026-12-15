#pragma once
#include "shell.h"
#include "terminal.h"
#include "explorer.h"
#include "search.h"
#include "../engine/modal.h"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

typedef enum { PANEL_EDITOR, PANEL_EXPLORER, PANEL_TERMINAL } PanelKind;
typedef struct {
    PanelKind kind;
    char *path;
    Editor editor;
    union { Explorer explorer; Terminal *terminal; };
} Panel;
typedef struct { Tab layout; Panel panels[MAX_PANES]; } Page;
typedef struct { Page pages[MAX_TABS]; int active, count; } Workspace;

typedef struct {
    Workspace *workspace;
    SDL_Renderer *renderer;
    TTF_Font *font;
    int cell, height, size, bar;
    int moving, drop;
    int dragging, tab_width;
    char sequence[48];
    Theme theme;
    Modal modal;
    Shell shell;
    Search search;
} View;

bool set_font(View *view,const char *path,int size);
int visible_rows(View *v, Rect box);
void draw(View *view);
void pointer(View *view, float x, float y, bool press);
