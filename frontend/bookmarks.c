#include "bookmarks.h"
#include "explorer.h"
#include <string.h>

// Paths are compared as Windows compares them: without regard to case there, exactly elsewhere.
static bool same_text(const char *a, const char *b) {
#ifdef _WIN32
    return !SDL_strcasecmp(a,b);
#else
    return !strcmp(a,b);
#endif
}

static bool starts_with(const char *text, const char *start, size_t n) {
#ifdef _WIN32
    return !SDL_strncasecmp(text,start,n);
#else
    return !strncmp(text,start,n);
#endif
}

static bool is_absolute(const char *path) {
    return path[0]=='/' || path[0]=='\\' || (path[0] && path[1]==':');
}

static void forward_slashes(char *path) {
    for (char *p=path; *p; p++) if (*p=='\\') *p='/';
}

// The file every project's bookmarks live in.
static char *store_path(void) {
    char *folder=SDL_GetPrefPath(NULL,"ge"), *path=NULL;
    if (folder && SDL_asprintf(&path,"%sbookmarks.txt",folder)<0) path=NULL;
    SDL_free(folder);
    return path;
}

static char *project_root(void) {
    char *root=SDL_GetCurrentDirectory();
    if (!root) return NULL;
    forward_slashes(root);
    size_t n=strlen(root);
    if (n && root[n-1]=='/') root[n-1]=0;
    return root;
}

void bookmarks_free(Bookmarks *b) {
    for (int i=0; i<b->count; i++) SDL_free(b->items[i].path);
    SDL_free(b->items);
    SDL_free(b->root);
    *b=(Bookmarks){0};
}

static bool append(Bookmarks *b, char *path, int line) {
    if (b->count==b->capacity) {
        int capacity=b->capacity ? 2*b->capacity : 16;
        Bookmark *grown=SDL_realloc(b->items,(size_t)capacity*sizeof *grown);
        if (!grown) return false;
        b->items=grown;
        b->capacity=capacity;
    }
    b->items[b->count++]=(Bookmark){path,line};
    return true;
}

// The next line of text, without its line break. False at the end.
static bool next_line(const char **at, const char *end, const char **line, size_t *n) {
    if (*at>=end) return false;
    const char *stop=memchr(*at,'\n',(size_t)(end-*at));
    if (!stop) stop=end;
    *line=*at;
    *n=(size_t)(stop-*at);
    if (*n && (*line)[*n-1]=='\r') (*n)--;
    *at=stop<end ? stop+1 : end;
    return true;
}

// A "[folder]" line: true, with the folder copied out.
static bool section(const char *line, size_t n, char *folder, size_t size) {
    if (n<2 || line[0]!='[' || line[n-1]!=']' || n-2>=size) return false;
    memcpy(folder,line+1,n-2);
    folder[n-2]=0;
    return true;
}

bool bookmarks_load(Bookmarks *b) {
    char *root=project_root();
    if (!root) return false;
    bookmarks_free(b);
    b->root=root;
    char *store=store_path();
    size_t length=0;
    char *text=store ? SDL_LoadFile(store,&length) : NULL;
    SDL_free(store);
    // No file yet just means no bookmarks yet.
    if (!text) return true;
    const char *at=text, *end=text+length, *line;
    size_t n;
    bool ours=false;
    char folder[1024];
    while (next_line(&at,end,&line,&n)) {
        if (section(line,n,folder,sizeof folder)) { ours=same_text(folder,root); continue; }
        if (!ours || !n || !SDL_isdigit((unsigned char)line[0])) continue;
        size_t digits=0;
        int number=0;
        while (digits<n && SDL_isdigit((unsigned char)line[digits])) {
            if (number<100000000) number=number*10+(line[digits]-'0');
            digits++;
        }
        if (digits+1>=n || line[digits]!=' ') continue;
        char *path=SDL_strndup(line+digits+1,n-digits-1);
        if (!path || !append(b,path,number)) { SDL_free(path); break; }
    }
    SDL_free(text);
    return true;
}

typedef struct { char *bytes; size_t length, capacity; bool failed; } Text;

static void add_text(Text *t, const char *bytes, size_t n) {
    if (t->failed) return;
    if (t->length+n+1>t->capacity) {
        size_t capacity=SDL_max(2*t->capacity,t->length+n+1024);
        char *grown=SDL_realloc(t->bytes,capacity);
        if (!grown) { t->failed=true; return; }
        t->bytes=grown;
        t->capacity=capacity;
    }
    memcpy(t->bytes+t->length,bytes,n);
    t->length+=n;
    t->bytes[t->length]=0;
}

static void add_string(Text *t, const char *s) { add_text(t,s,strlen(s)); }

static void add_ours(Text *t, const Bookmarks *b) {
    if (!b->count) return;
    if (t->length) add_string(t,"\n");
    add_string(t,"[");
    add_string(t,b->root);
    add_string(t,"]\n");
    for (int i=0; i<b->count; i++) {
        char number[16];
        SDL_snprintf(number,sizeof number,"%d ",SDL_max(b->items[i].line,0));
        add_string(t,number);
        add_string(t,b->items[i].path);
        add_string(t,"\n");
    }
}

bool bookmarks_save(const Bookmarks *b) {
    if (!b->root) return SDL_SetError("No project folder for bookmarks.");
    char *store=store_path();
    if (!store) return false;
    size_t length=0;
    char *old=SDL_LoadFile(store,&length);
    Text out={0};
    add_string(&out,"# Bookmarks for ge: a [folder] per project, then a line number and a path per bookmark.\n");
    // Copy every other project as it was, putting this one where it was, or at the end.
    bool written=false, ours=false;
    const char *at=old, *end=old ? old+length : NULL, *line;
    size_t n;
    char folder[1024];
    while (old && next_line(&at,end,&line,&n)) {
        if (section(line,n,folder,sizeof folder)) {
            ours=same_text(folder,b->root);
            if (ours && !written) { add_ours(&out,b); written=true; }
            if (!ours) {
                add_string(&out,"\n");
                add_text(&out,line,n);
                add_string(&out,"\n");
            }
            continue;
        }
        if (ours || !n || line[0]=='#') continue;
        add_text(&out,line,n);
        add_string(&out,"\n");
    }
    if (!written) add_ours(&out,b);
    SDL_free(old);
    bool ok=!out.failed && write_file(store,out.bytes,out.length);
    if (out.failed) SDL_SetError("Out of memory.");
    SDL_free(out.bytes);
    SDL_free(store);
    return ok;
}

char *bookmark_name(const Bookmarks *b, const char *path) {
    char *full=absolute_path(path);
    // A file that does not exist yet has no full path on some systems, so build one.
    if (!full && !is_absolute(path) && b->root) SDL_asprintf(&full,"%s/%s",b->root,path);
    if (!full) full=SDL_strdup(path);
    if (!full) return NULL;
    forward_slashes(full);
    size_t n=b->root ? strlen(b->root) : 0;
    if (n && starts_with(full,b->root,n) && full[n]=='/' && full[n+1]) {
        char *inside=SDL_strdup(full+n+1);
        SDL_free(full);
        return inside;
    }
    return full;
}

char *bookmark_path(const Bookmarks *b, int index) {
    if (index<0 || index>=b->count) return NULL;
    const char *path=b->items[index].path;
    char *full=NULL;
    if (is_absolute(path) || !b->root) return SDL_strdup(path);
    if (SDL_asprintf(&full,"%s/%s",b->root,path)<0) return NULL;
    return full;
}

int bookmark_find(const Bookmarks *b, const char *path) {
    if (!path) return -1;
    char *name=bookmark_name(b,path);
    int found=-1;
    for (int i=0; name && i<b->count && found<0; i++)
        if (same_text(b->items[i].path,name)) found=i;
    SDL_free(name);
    return found;
}

bool bookmark_add(Bookmarks *b, const char *path, int line) {
    char *name=bookmark_name(b,path);
    if (!name) return false;
    if (!append(b,name,line)) { SDL_free(name); return false; }
    return true;
}

bool bookmark_rename(Bookmarks *b, int index, const char *path) {
    if (index<0 || index>=b->count) return false;
    char *name=bookmark_name(b,path);
    if (!name) return false;
    if (!same_text(name,b->items[index].path)) b->items[index].line=0;
    SDL_free(b->items[index].path);
    b->items[index].path=name;
    return true;
}

void bookmark_remove(Bookmarks *b, int index) {
    if (index<0 || index>=b->count) return;
    SDL_free(b->items[index].path);
    memmove(b->items+index,b->items+index+1,(size_t)(b->count-index-1)*sizeof *b->items);
    b->count--;
}

void bookmark_swap(Bookmarks *b, int first, int second) {
    if (first<0 || second<0 || first>=b->count || second>=b->count) return;
    Bookmark kept=b->items[first];
    b->items[first]=b->items[second];
    b->items[second]=kept;
}
