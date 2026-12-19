#include "complete.h"
#include <SDL3/SDL.h>
#include <string.h>

// Names hold letters, digits, underscores and any non-ASCII character, as in word motions.
static bool word_byte(char c) {
    unsigned char u=(unsigned char)c;
    return SDL_isalnum(u) || u=='_' || u>=128;
}

size_t completion_start(const Document *d, size_t pos) {
    while (pos && word_byte(d->bytes[pos-1])) pos--;
    return pos;
}

typedef struct { const char *at; size_t length, distance; } Found;
typedef struct { Found *items; int count, capacity; } Finds;

static bool add_found(Finds *f, const char *at, size_t length, size_t distance) {
    if (f->count==f->capacity) {
        int capacity=f->capacity ? 2*f->capacity : 256;
        Found *grown=SDL_realloc(f->items,(size_t)capacity*sizeof *grown);
        if (!grown) return false;
        f->items=grown;
        f->capacity=capacity;
    }
    f->items[f->count++]=(Found){at,length,distance};
    return true;
}

// Every word in d longer than the prefix that starts with it, except the one starting at skip.
// Words in the current file are as far as they are from the cursor; words in other files come
// after all of those, in the order they appear.
static bool scan(Finds *f, const Document *d, const char *prefix, size_t n, size_t skip,
                 size_t cursor, size_t base) {
    const char *b=d->bytes;
    for (size_t i=0;i<d->length;) {
        if (!word_byte(b[i])) { i++; continue; }
        size_t j=i;
        while (j<d->length && word_byte(b[j])) j++;
        if (i!=skip && j-i>n && !memcmp(b+i,prefix,n)) {
            size_t distance=base ? base+i : i<cursor ? cursor-i : i-cursor;
            if (!add_found(f,b+i,j-i,distance)) return false;
        }
        i=j;
    }
    return true;
}

static int by_text(const void *x, const void *y) {
    const Found *a=x, *b=y;
    int order=memcmp(a->at,b->at,SDL_min(a->length,b->length));
    if (order) return order;
    if (a->length!=b->length) return a->length<b->length ? -1 : 1;
    return a->distance<b->distance ? -1 : a->distance>b->distance;
}

static int by_distance(const void *x, const void *y) {
    const Found *a=x, *b=y;
    if (a->distance!=b->distance) return a->distance<b->distance ? -1 : 1;
    return by_text(x,y);
}

void completion_close(Completion *c) {
    SDL_free(c->words);
    SDL_free(c->block);
    *c=(Completion){0};
}

bool completion_open(Completion *c, unsigned panel, const Document *current, size_t start, size_t cursor,
                     const Document *const *others, int other_count) {
    completion_close(c);
    const char *prefix=current->bytes+start;
    size_t n=cursor-start;
    Finds f={0};
    bool ok=scan(&f,current,prefix,n,start,cursor,0);
    for (int i=0;ok && i<other_count;i++)
        ok=scan(&f,others[i],prefix,n,SIZE_MAX,0,((size_t)1<<48)*(size_t)(i+1));
    if (!ok || !f.count) {
        SDL_free(f.items);
        return false;
    }
    // Each word once, where it is nearest.
    SDL_qsort(f.items,(size_t)f.count,sizeof *f.items,by_text);
    int kept=0;
    size_t bytes=0;
    for (int i=0;i<f.count;i++) {
        const Found *w=&f.items[i];
        if (kept && f.items[kept-1].length==w->length && !memcmp(f.items[kept-1].at,w->at,w->length)) continue;
        f.items[kept++]=*w;
        bytes+=w->length+1;
    }
    SDL_qsort(f.items,(size_t)kept,sizeof *f.items,by_distance);
    c->words=SDL_malloc((size_t)kept*sizeof *c->words);
    c->block=SDL_malloc(bytes);
    if (!c->words || !c->block) {
        SDL_free(f.items);
        completion_close(c);
        return false;
    }
    char *at=c->block;
    for (int i=0;i<kept;i++) {
        memcpy(at,f.items[i].at,f.items[i].length);
        at[f.items[i].length]=0;
        c->words[i]=at;
        at+=f.items[i].length+1;
    }
    SDL_free(f.items);
    c->count=kept;
    c->panel=panel;
    c->start=start;
    return true;
}

bool completion_narrow(Completion *c, const Document *d, size_t cursor) {
    if (cursor<c->start) { completion_close(c); return false; }
    size_t n=cursor-c->start;
    const char *prefix=d->bytes+c->start;
    for (size_t i=0;i<n;i++)
        if (!word_byte(prefix[i])) { completion_close(c); return false; }
    const char *chosen=c->words[c->selected];
    int kept=0, selected=0;
    for (int i=0;i<c->count;i++) {
        char *w=c->words[i];
        if (strlen(w)<=n || memcmp(w,prefix,n)) continue;
        if (w==chosen) selected=kept;
        c->words[kept++]=w;
    }
    if (!kept) { completion_close(c); return false; }
    c->count=kept;
    c->selected=selected;
    c->top=0;
    return true;
}
