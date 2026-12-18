#pragma once
#include "../engine/modal.h"
#include <SDL3/SDL.h>

typedef struct {
    Wallpaper settings;
    char **files;
    int count, index;
    SDL_Texture *now, *before;  /* before fades or slides out during a transition */
    Uint64 shown;               /* when the current image appeared */
} Backdrop;

// True for names ending in an image type ge can show.
bool picture(const char *name);
SDL_Texture *load_picture(SDL_Renderer *renderer, const char *path);
bool backdrop_set(Backdrop *b, SDL_Renderer *renderer, const Wallpaper *settings);
int backdrop_wait(const Backdrop *b);
bool backdrop_tick(Backdrop *b, SDL_Renderer *renderer);
void backdrop_draw(Backdrop *b, SDL_Renderer *renderer, int w, int h);
void backdrop_clear(Backdrop *b);
