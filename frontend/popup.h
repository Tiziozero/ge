#pragma once
#include "../engine/modal.h"

// A floating list in the middle of the window: a title, rows to pick from, and a selection.
// Bookmarks use it, and so can init.lua through ge.popup. Only one is open at a time.

typedef enum { POPUP_NONE, POPUP_BOOKMARKS, POPUP_LUA, POPUP_SESSIONS } PopupKind;

typedef struct {
    char *text;   /* in the main text color */
    char *detail; /* dimmer, after the text; may be NULL */
} PopupRow;

typedef struct {
    PopupKind kind;
    char title[128];
    char empty[128];  /* shown in place of rows when there are none */
    PopupRow *rows;
    int count, capacity;
    int selected, top; /* top: the first row on show, kept up to date while drawing */
    bool numbered;     /* rows show their number, and typing 1 to 9 picks one */
    int ref;           /* POPUP_LUA: the table that describes it, in the Lua registry */
    unsigned serial;   /* changes whenever a popup opens or closes */
} Popup;

// Start a popup of this kind, replacing any rows from before. The caller adds rows next.
void popup_open(Popup *p, PopupKind kind, const char *title, const char *empty, bool numbered);
// Close the popup and free its rows. The caller releases anything kind-specific first.
void popup_close(Popup *p);
// Remove the rows but keep the popup open, so they can be filled in again.
void popup_clear_rows(Popup *p);
bool popup_add(Popup *p, const char *text, const char *detail);
// Keep the selection on a row, or at zero when there are none.
void popup_select(Popup *p, int index);
// Up, down, first, last and half a list (rows on show) move the selection. True when cmd was one of those.
bool popup_move(Popup *p, Command cmd, int rows);
