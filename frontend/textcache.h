#pragma once
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>

// Text drawn every frame is rendered once and kept on the graphics card.
// The monospaced font is kept glyph by glyph in atlas textures, so any line, token or terminal
// row is drawn from what is already there. Other text, such as the interface font, is kept as
// whole strings, since its letters are spaced as pairs. Both are rendered in white and tinted
// as they are drawn, so one copy serves every color.
typedef struct TextCache TextCache;

TextCache *text_cache_create(void);
void text_cache_destroy(TextCache *c);
// Forget everything, as when the font changes or the graphics device was reset.
void text_cache_clear(TextCache *c);
// Draw text in a monospaced font, glyph by glyph from the atlas. Returns the x after it.
int text_cache_glyphs(TextCache *c, SDL_Renderer *r, TTF_Font *font, int x, int y,
                      const char *text, size_t n, SDL_Color color);
// Between these two, glyphs are collected and drawn together, in one call for each atlas,
// rather than one call each time. Nothing else may be drawn under or over them meanwhile.
void text_cache_batch(TextCache *c);
void text_cache_flush(TextCache *c, SDL_Renderer *r);
// Draw a whole string as one texture. A wrap of -1 keeps it on one line; otherwise it is wrapped
// as TTF_RenderText_Blended_Wrapped does (0 breaks only at newlines).
void text_cache_string(TextCache *c, SDL_Renderer *r, TTF_Font *font, int x, int y,
                       const char *text, size_t n, int wrap, SDL_Color color);
// The width of a string as TTF_GetStringSize measures it, remembered like the strings themselves,
// so the same label is not measured again every frame.
int text_cache_width(TextCache *c, TTF_Font *font, const char *text, size_t n);
// Call once a frame is presented: strings that stopped being drawn are let go.
void text_cache_frame(TextCache *c);
