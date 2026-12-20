#include "textcache.h"
#include <string.h>

// Atlas pages are square. A full set of pages is emptied and refilled, which only a file
// using thousands of different characters at a very large font size would ever cause.
enum { PAGE_SIZE=1024, MAX_PAGES=8, GAP=1, BUCKETS=1024 };

typedef struct {
    Uint32 codepoint;
    bool used;                 /* this slot of the table holds a glyph */
    Uint8 page;
    Sint16 x, y, w, h;         /* where its image sits in the atlas; no width means nothing to draw */
    Sint16 dx, dy;             /* from the pen to the image's top left corner */
    Sint16 advance;            /* how far the pen moves after it */
} Glyph;

typedef struct Entry {
    struct Entry *next;
    TTF_Font *font;
    int wrap, w, h;
    int measured;              /* its width as TTF_GetStringSize gives it, or -1 until asked */
    Uint32 hash;
    size_t length;
    SDL_Texture *texture;
    Uint64 frame;              /* the last frame that drew it */
    char text[];
} Entry;

struct TextCache {
    TTF_Font *font;                    /* the font the atlas holds */
    SDL_Texture *pages[MAX_PAGES];
    int page_count, shelf_x, shelf_y, shelf_h; /* packing rows of glyphs onto the newest page */
    Glyph *glyphs;                     /* found by codepoint; the capacity is a power of two */
    int glyph_count, glyph_capacity;
    SDL_Vertex *vertices;              /* glyphs waiting to be drawn, four corners each */
    int *indices;
    int quads, quad_capacity, quad_page;
    bool batching;
    Entry *buckets[BUCKETS];
    int entry_count;
    Uint64 frame;
};

TextCache *text_cache_create(void) {
    return SDL_calloc(1,sizeof(TextCache));
}

static void forget_atlas(TextCache *c) {
    for (int i=0;i<c->page_count;i++) SDL_DestroyTexture(c->pages[i]);
    c->page_count=c->shelf_x=c->shelf_y=c->shelf_h=0;
    if (c->glyphs) memset(c->glyphs,0,(size_t)c->glyph_capacity*sizeof *c->glyphs);
    c->glyph_count=0;
    c->quads=0;
    c->font=NULL;
}

void text_cache_clear(TextCache *c) {
    if (!c) return;
    forget_atlas(c);
    for (int i=0;i<BUCKETS;i++) {
        while (c->buckets[i]) {
            Entry *e=c->buckets[i];
            c->buckets[i]=e->next;
            if (e->texture) SDL_DestroyTexture(e->texture);
            SDL_free(e);
        }
    }
    c->entry_count=0;
}

void text_cache_destroy(TextCache *c) {
    if (!c) return;
    text_cache_clear(c);
    SDL_free(c->glyphs);
    SDL_free(c->vertices);
    SDL_free(c->indices);
    SDL_free(c);
}

// Glyphs ----------------------------------------------------------------------------------------

static Uint32 spread(Uint32 codepoint) {
    return codepoint*2654435761u;
}

static Glyph *find_slot(Glyph *table, int capacity, Uint32 codepoint) {
    Uint32 mask=(Uint32)capacity-1;
    for (Uint32 i=spread(codepoint)&mask;;i=(i+1)&mask)
        if (!table[i].used || table[i].codepoint==codepoint) return &table[i];
}

static bool grow_glyphs(TextCache *c) {
    int capacity=c->glyph_capacity ? 2*c->glyph_capacity : 256;
    Glyph *table=SDL_calloc((size_t)capacity,sizeof *table);
    if (!table) return false;
    for (int i=0;i<c->glyph_capacity;i++)
        if (c->glyphs[i].used) *find_slot(table,capacity,c->glyphs[i].codepoint)=c->glyphs[i];
    SDL_free(c->glyphs);
    c->glyphs=table;
    c->glyph_capacity=capacity;
    return true;
}

static void draw_quads(TextCache *c, SDL_Renderer *r) {
    if (!c->quads) return;
    SDL_RenderGeometry(r,c->pages[c->quad_page],c->vertices,4*c->quads,c->indices,6*c->quads);
    c->quads=0;
}

static bool new_page(TextCache *c, SDL_Renderer *r) {
    if (c->page_count==MAX_PAGES) return false;
    SDL_Texture *page=SDL_CreateTexture(r,SDL_PIXELFORMAT_ARGB8888,SDL_TEXTUREACCESS_STATIC,PAGE_SIZE,PAGE_SIZE);
    if (!page) return false;
    SDL_SetTextureBlendMode(page,SDL_BLENDMODE_BLEND);
    // Glyphs are drawn at their own size on whole pixels, so nothing between them is ever sampled.
    SDL_SetTextureScaleMode(page,SDL_SCALEMODE_NEAREST);
    c->pages[c->page_count++]=page;
    c->shelf_x=c->shelf_y=c->shelf_h=0;
    return true;
}

// Find room for a w by h image, on a new row or a new page when the current one is full.
static bool place(TextCache *c, SDL_Renderer *r, int w, int h, int *x, int *y) {
    if (w+GAP>PAGE_SIZE || h+GAP>PAGE_SIZE) return false;
    if (c->page_count && c->shelf_x+w+GAP>PAGE_SIZE) {
        c->shelf_x=0;
        c->shelf_y+=c->shelf_h;
        c->shelf_h=0;
    }
    if (!c->page_count || c->shelf_y+h+GAP>PAGE_SIZE) {
        if (!new_page(c,r)) return false;
    }
    *x=c->shelf_x;
    *y=c->shelf_y;
    c->shelf_x+=w+GAP;
    c->shelf_h=SDL_max(c->shelf_h,h+GAP);
    return true;
}

// Render a character as SDL_ttf would at the start of a line of text, and note how far that
// image sits from the pen: lines start further right when a glyph reaches left of the pen,
// and lower when one reaches above the font's ascent.
static Glyph *add_glyph(TextCache *c, SDL_Renderer *r, TTF_Font *font, Uint32 codepoint) {
    if (2*(c->glyph_count+1)>c->glyph_capacity && !grow_glyphs(c)) return NULL;
    Glyph g={.codepoint=codepoint,.used=true};
    char utf8[5];
    size_t length=(size_t)(SDL_UCS4ToUTF8(codepoint,utf8)-utf8);
    int minx=0, maxy=0, advance=0;
    if (!TTF_GetGlyphMetrics(font,codepoint,&minx,NULL,NULL,&maxy,&advance)) {
        minx=maxy=0;
        TTF_GetStringSize(font,utf8,length,&advance,NULL);
    }
    g.advance=(Sint16)advance;
    g.dx=(Sint16)-SDL_max(0,-minx);
    g.dy=(Sint16)-SDL_max(0,maxy-TTF_GetFontAscent(font));
    static const SDL_Color white={255,255,255,255};
    SDL_Surface *image=TTF_RenderText_Blended(font,utf8,length,white);
    if (image && image->format!=SDL_PIXELFORMAT_ARGB8888) {
        SDL_Surface *converted=SDL_ConvertSurface(image,SDL_PIXELFORMAT_ARGB8888);
        SDL_DestroySurface(image);
        image=converted;
    }
    int x=-1, y=0;
    if (image && !place(c,r,image->w,image->h,&x,&y)) {
        x=-1;
        if (c->page_count==MAX_PAGES) {
            // Every page is full: start again. Glyphs already waiting are drawn first.
            draw_quads(c,r);
            forget_atlas(c);
            c->font=font;
            if (!place(c,r,image->w,image->h,&x,&y)) x=-1;
        }
    }
    if (x>=0 && SDL_UpdateTexture(c->pages[c->page_count-1],
            &(SDL_Rect){x,y,image->w,image->h},image->pixels,image->pitch)) {
        g.page=(Uint8)(c->page_count-1);
        g.x=(Sint16)x;
        g.y=(Sint16)y;
        g.w=(Sint16)image->w;
        g.h=(Sint16)image->h;
    }
    SDL_DestroySurface(image);
    Glyph *slot=find_slot(c->glyphs,c->glyph_capacity,codepoint);
    *slot=g;
    c->glyph_count++;
    return slot;
}

static bool add_quad(TextCache *c, SDL_Renderer *r, const Glyph *g, float x, float y, SDL_FColor color) {
    if (c->quads && g->page!=c->quad_page) draw_quads(c,r);
    if (c->quads==c->quad_capacity) {
        int capacity=c->quad_capacity ? 2*c->quad_capacity : 256;
        SDL_Vertex *vertices=SDL_realloc(c->vertices,(size_t)capacity*4*sizeof *vertices);
        if (vertices) c->vertices=vertices;
        int *indices=SDL_realloc(c->indices,(size_t)capacity*6*sizeof *indices);
        if (indices) c->indices=indices;
        if (!vertices || !indices) return false;
        c->quad_capacity=capacity;
    }
    c->quad_page=g->page;
    float u0=(float)g->x/PAGE_SIZE, v0=(float)g->y/PAGE_SIZE;
    float u1=(float)(g->x+g->w)/PAGE_SIZE, v1=(float)(g->y+g->h)/PAGE_SIZE;
    float x1=x+g->w, y1=y+g->h;
    SDL_Vertex *v=&c->vertices[4*c->quads];
    v[0]=(SDL_Vertex){{x,y},color,{u0,v0}};
    v[1]=(SDL_Vertex){{x1,y},color,{u1,v0}};
    v[2]=(SDL_Vertex){{x1,y1},color,{u1,v1}};
    v[3]=(SDL_Vertex){{x,y1},color,{u0,v1}};
    int *i=&c->indices[6*c->quads], first=4*c->quads;
    i[0]=first; i[1]=first+1; i[2]=first+2;
    i[3]=first; i[4]=first+2; i[5]=first+3;
    c->quads++;
    return true;
}

int text_cache_glyphs(TextCache *c, SDL_Renderer *r, TTF_Font *font, int x, int y,
                      const char *text, size_t n, SDL_Color color) {
    if (font!=c->font) {
        draw_quads(c,r);
        forget_atlas(c);
        c->font=font;
    }
    SDL_FColor tint={color.r/255.0f,color.g/255.0f,color.b/255.0f,color.a/255.0f};
    while (n) {
        Uint32 codepoint=SDL_StepUTF8(&text,&n);
        Glyph *g=c->glyph_capacity ? find_slot(c->glyphs,c->glyph_capacity,codepoint) : NULL;
        if (!g || !g->used) g=add_glyph(c,r,font,codepoint);
        if (!g) continue;
        if (g->w) add_quad(c,r,g,(float)(x+g->dx),(float)(y+g->dy),tint);
        x+=g->advance;
    }
    if (!c->batching) draw_quads(c,r);
    return x;
}

void text_cache_batch(TextCache *c) {
    c->batching=true;
}

void text_cache_flush(TextCache *c, SDL_Renderer *r) {
    draw_quads(c,r);
    c->batching=false;
}

// Whole strings -------------------------------------------------------------------------------

static Uint32 hash_text(TTF_Font *font, int wrap, const char *text, size_t n) {
    Uint32 h=2166136261u^(Uint32)(uintptr_t)font^(Uint32)wrap*16777619u;
    for (size_t i=0;i<n;i++) h=(h^(unsigned char)text[i])*16777619u;
    return h;
}

// The entry for a string, made without an image when it is new. NULL when out of memory.
static Entry *find_entry(TextCache *c, TTF_Font *font, int wrap, const char *text, size_t n) {
    Uint32 hash=hash_text(font,wrap,text,n);
    Entry **bucket=&c->buckets[hash%BUCKETS], *e=*bucket;
    while (e && !(e->hash==hash && e->font==font && e->wrap==wrap && e->length==n && !memcmp(e->text,text,n)))
        e=e->next;
    if (!e) {
        e=SDL_malloc(sizeof *e+n+1);
        if (!e) return NULL;
        *e=(Entry){.next=*bucket,.font=font,.wrap=wrap,.hash=hash,.length=n,.measured=-1};
        memcpy(e->text,text,n);
        e->text[n]=0;
        *bucket=e;
        c->entry_count++;
    }
    e->frame=c->frame;
    return e;
}

int text_cache_width(TextCache *c, TTF_Font *font, const char *text, size_t n) {
    if (!n) return 0;
    Entry *e=c ? find_entry(c,font,-1,text,n) : NULL;
    if (e && e->measured>=0) return e->measured;
    int width=0;
    TTF_GetStringSize(font,text,n,&width,NULL);
    if (e) e->measured=width;
    return width;
}

void text_cache_string(TextCache *c, SDL_Renderer *r, TTF_Font *font, int x, int y,
                       const char *text, size_t n, int wrap, SDL_Color color) {
    if (!n) return;
    // Glyphs collected so far were meant to go under this.
    draw_quads(c,r);
    Entry *e=find_entry(c,font,wrap,text,n);
    if (!e) return;
    if (!e->texture) {
        static const SDL_Color white={255,255,255,255};
        SDL_Surface *s=wrap>=0 ? TTF_RenderText_Blended_Wrapped(font,text,n,white,wrap)
                              : TTF_RenderText_Blended(font,text,n,white);
        if (!s) return;
        e->texture=SDL_CreateTextureFromSurface(r,s);
        e->w=s->w;
        e->h=s->h;
        SDL_DestroySurface(s);
        if (!e->texture) return;
    }
    SDL_SetTextureColorMod(e->texture,color.r,color.g,color.b);
    SDL_SetTextureAlphaMod(e->texture,color.a);
    SDL_FRect dst={(float)x,(float)y,(float)e->w,(float)e->h};
    SDL_RenderTexture(r,e->texture,NULL,&dst);
}

// Strings not drawn for a while go, and so does anything not on screen once there are many.
void text_cache_frame(TextCache *c) {
    if (!c) return;
    enum { IDLE_FRAMES=120, MOST=1024 };
    Uint64 oldest=c->frame>IDLE_FRAMES ? c->frame-IDLE_FRAMES : 0;
    if (c->entry_count>MOST) oldest=c->frame;
    for (int i=0;i<BUCKETS;i++) {
        for (Entry **at=&c->buckets[i];*at;) {
            Entry *e=*at;
            if (e->frame>=oldest) { at=&e->next; continue; }
            *at=e->next;
            if (e->texture) SDL_DestroyTexture(e->texture);
            SDL_free(e);
            c->entry_count--;
        }
    }
    c->frame++;
}
