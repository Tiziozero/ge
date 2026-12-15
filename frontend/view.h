#pragma once
#include "shell.h"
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
    union { Explorer explorer; Shell *terminal; };
} Panel;
typedef struct { Tab layout; Panel panels[MAX_PANES]; } Page;
typedef struct { Page pages[MAX_TABS]; int active, count; } Workspace;

typedef struct {
    Workspace *workspace;
    SDL_Renderer *renderer;
    TTF_Font *font;
    int cell, height;
    int dragging, tab_width;
    char sequence[48];
    Modal modal;
    Shell shell;
    Search search;
} View;

bool open_font(View *view);
enum { BAR=34 };
int visible_rows(View *v, Rect box);
void draw(View *view);
void pointer(View *view, float x, float y, bool press);
