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

const char *choice_text(const Choice *choice) {
    return choice->insert ? choice->insert : choice->label;
}

static const char *choice_filter(const Choice *choice) {
    return choice->filter ? choice->filter : choice->label;
}

void completion_free_choice(Choice *choice) {
    SDL_free(choice->label);
    SDL_free(choice->insert);
    SDL_free(choice->filter);
    SDL_free(choice->detail);
}

void completion_close(Completion *c) {
    for (int i=0;i<c->count;i++) completion_free_choice(&c->items[i]);
    SDL_free(c->items);
    *c=(Completion){0};
}

static bool grow(Completion *c) {
    if (c->count<c->capacity) return true;
    int capacity=c->capacity ? 2*c->capacity : 64;
    Choice *grown=SDL_realloc(c->items,(size_t)capacity*sizeof *grown);
    if (!grown) return false;
    c->items=grown;
    c->capacity=capacity;
    return true;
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

void completion_open(Completion *c, unsigned panel, const Document *current, size_t start, size_t cursor,
                     const Document *const *others, int other_count) {
    completion_close(c);
    c->panel=panel;
    c->start=start;
    const char *prefix=current->bytes+start;
    size_t n=cursor-start;
    Finds f={0};
    bool ok=scan(&f,current,prefix,n,start,cursor,0);
    for (int i=0;ok && i<other_count;i++)
        ok=scan(&f,others[i],prefix,n,SIZE_MAX,0,((size_t)1<<48)*(size_t)(i+1));
    // Each word once, where it is nearest.
    SDL_qsort(f.items,(size_t)f.count,sizeof *f.items,by_text);
    int kept=0;
    for (int i=0;i<f.count;i++) {
        const Found *w=&f.items[i];
        if (kept && f.items[kept-1].length==w->length && !memcmp(f.items[kept-1].at,w->at,w->length)) continue;
        f.items[kept++]=*w;
    }
    SDL_qsort(f.items,(size_t)kept,sizeof *f.items,by_distance);
    for (int i=0;i<kept && grow(c);i++) {
        char *word=SDL_malloc(f.items[i].length+1);
        if (!word) break;
        memcpy(word,f.items[i].at,f.items[i].length);
        word[f.items[i].length]=0;
        c->items[c->count++]=(Choice){.label=word,.start=start};
    }
    SDL_free(f.items);
}

static char *copy(const char *text) {
    return text ? SDL_strdup(text) : NULL;
}

bool completion_choice(Choice *out, const char *label, const char *insert, const char *filter,
                       const char *detail, size_t start) {
    *out=(Choice){.label=copy(label),.insert=insert && strcmp(insert,label) ? copy(insert) : NULL,
                  .filter=filter && strcmp(filter,label) ? copy(filter) : NULL,
                  .detail=detail && *detail ? copy(detail) : NULL,.start=start,.server=true};
    bool ok=out->label && (!insert || !strcmp(insert,label) || out->insert) &&
            (!filter || !strcmp(filter,label) || out->filter);
    if (!ok) completion_free_choice(out);
    return ok;
}

static int by_label(const void *x, const void *y) {
    return strcmp(*(const char *const *)x,*(const char *const *)y);
}

bool completion_add(Completion *c, Choice *batch, int count) {
    if (!count) return true;
    // The texts the batch inserts, sorted, so each word is checked against them quickly.
    const char **texts=SDL_malloc((size_t)count*sizeof *texts);
    if (!texts) return false;
    for (int i=0;i<count;i++) texts[i]=choice_text(&batch[i]);
    SDL_qsort(texts,(size_t)count,sizeof *texts,by_label);
    int kept=0;
    for (int i=0;i<c->count;i++) {
        const char *label=c->items[i].label;
        if (!c->items[i].server && SDL_bsearch(&label,texts,(size_t)count,sizeof *texts,by_label)) {
            completion_free_choice(&c->items[i]);
            continue;
        }
        c->items[kept++]=c->items[i];
    }
    c->count=kept;
    SDL_free(texts);
    if (c->count+count>c->capacity) {
        Choice *grown=SDL_realloc(c->items,(size_t)(c->count+count)*sizeof *grown);
        if (!grown) return false;
        c->items=grown;
        c->capacity=c->count+count;
    }
    memmove(&c->items[count],c->items,(size_t)c->count*sizeof *c->items);
    memcpy(c->items,batch,(size_t)count*sizeof *batch);
    c->count+=count;
    return true;
}

// Words must go on past what is typed and match it exactly. Server suggestions are matched
// without regard to case, as servers match them, and may equal what is typed.
bool completion_fits(const Choice *choice, const Document *d, size_t cursor) {
    if (choice->start>cursor) return false;
    size_t n=cursor-choice->start;
    const char *typed=d->bytes+choice->start, *filter=choice_filter(choice);
    if (memchr(typed,'\n',n)) return false;
    if (!choice->server) return strlen(filter)>n && !memcmp(filter,typed,n);
    return strlen(filter)>=n && !SDL_strncasecmp(filter,typed,n);
}

bool completion_narrow(Completion *c, const Document *d, size_t cursor) {
    if (cursor<c->start && !c->count) { completion_close(c); return false; }
    const Choice *chosen=c->count ? &c->items[c->selected] : NULL;
    int kept=0, selected=0;
    for (int i=0;i<c->count;i++) {
        if (!completion_fits(&c->items[i],d,cursor)) { completion_free_choice(&c->items[i]); continue; }
        if (&c->items[i]==chosen) selected=kept;
        c->items[kept++]=c->items[i];
    }
    c->count=kept;
    c->selected=selected;
    c->top=0;
    if (!kept && !c->waiting) { completion_close(c); return false; }
    return true;
}
