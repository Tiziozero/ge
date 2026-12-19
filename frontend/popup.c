#include "popup.h"
#include <SDL3/SDL.h>

void popup_clear_rows(Popup *p) {
    for (int i=0; i<p->count; i++) {
        SDL_free(p->rows[i].text);
        SDL_free(p->rows[i].detail);
    }
    p->count=0;
}

void popup_open(Popup *p, PopupKind kind, const char *title, const char *empty, bool numbered) {
    popup_clear_rows(p);
    p->kind=kind;
    SDL_strlcpy(p->title,title ? title : "",sizeof p->title);
    SDL_strlcpy(p->empty,empty ? empty : "",sizeof p->empty);
    p->numbered=numbered;
    p->selected=p->top=0;
    p->ref=0;
    p->serial++;
}

void popup_close(Popup *p) {
    popup_clear_rows(p);
    SDL_free(p->rows);
    unsigned serial=p->serial+1;
    *p=(Popup){.serial=serial};
}

bool popup_add(Popup *p, const char *text, const char *detail) {
    if (p->count==p->capacity) {
        int capacity=p->capacity ? 2*p->capacity : 16;
        PopupRow *grown=SDL_realloc(p->rows,(size_t)capacity*sizeof *grown);
        if (!grown) return false;
        p->rows=grown;
        p->capacity=capacity;
    }
    PopupRow row={SDL_strdup(text ? text : ""),detail && *detail ? SDL_strdup(detail) : NULL};
    if (!row.text || (detail && *detail && !row.detail)) {
        SDL_free(row.text);
        SDL_free(row.detail);
        return false;
    }
    p->rows[p->count++]=row;
    return true;
}

void popup_select(Popup *p, int index) {
    p->selected=SDL_clamp(index,0,SDL_max(0,p->count-1));
}

bool popup_move(Popup *p, Command cmd, int rows) {
    int half=SDL_max(1,rows/2);
    switch (cmd) {
    case MOVE_UP: popup_select(p,p->selected-1); return true;
    case MOVE_DOWN: popup_select(p,p->selected+1); return true;
    case FIRST_LINE: case TOP_OF_FILE: popup_select(p,0); return true;
    case LAST_LINE: case END_OF_FILE: popup_select(p,p->count-1); return true;
    case HALF_UP: popup_select(p,p->selected-half); return true;
    case HALF_DOWN: popup_select(p,p->selected+half); return true;
    default: return false;
    }
}
