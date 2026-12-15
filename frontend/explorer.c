#include "explorer.h"
#include <stdlib.h>
#include <string.h>

void clear_explorer(Explorer *x) {
    for (int i=0;i<x->count;i++) SDL_free(x->entries[i].name);
    SDL_free(x->entries);
    SDL_free(x->dir);
    *x=(Explorer){0};
}

static SDL_EnumerationResult SDLCALL collect(void *data, const char *dir, const char *name) {
    Explorer *x=data;
    if (!strcmp(name,".") || !strcmp(name,"..")) return SDL_ENUM_CONTINUE;
    if (x->count==x->capacity) {
        int cap=x->capacity ? x->capacity*2 : 32;
        Entry *entries=SDL_realloc(x->entries,cap*sizeof *entries);
        if (!entries) return SDL_ENUM_FAILURE;
        x->entries=entries;
        x->capacity=cap;
    }
    char *path=NULL;
    if (SDL_asprintf(&path,"%s%s",dir,name)<0) return SDL_ENUM_FAILURE;
    SDL_PathInfo info;
    bool ok=SDL_GetPathInfo(path,&info);
    SDL_free(path);
    if (!ok) return SDL_ENUM_CONTINUE;
    char *copy=SDL_strdup(name);
    if (!copy) return SDL_ENUM_FAILURE;
    x->entries[x->count++]=(Entry){copy,info.type==SDL_PATHTYPE_DIRECTORY};
    return SDL_ENUM_CONTINUE;
}

static int compare_entries(const void *left,const void *right) {
    const Entry *a=left,*b=right;
    if (a->directory!=b->directory) return b->directory-a->directory;
    return SDL_strcasecmp(a->name,b->name);
}

bool browse(Explorer *x,const char *path) {
    Explorer next={0};
    next.dir=path ? SDL_strdup(path) : SDL_GetCurrentDirectory();
    if (!next.dir || !SDL_EnumerateDirectory(next.dir,collect,&next)) {
        clear_explorer(&next);
        return false;
    }
    if (next.count>1) qsort(next.entries,next.count,sizeof(Entry),compare_entries);
    clear_explorer(x);
    *x=next;
    return true;
}

char *explorer_key(Explorer *x,const char *key) {
    if (!strcmp(key,"j") || !strcmp(key,"Down")) {
        if (x->selected+1<x->count) x->selected++;
    } else if (!strcmp(key,"k") || !strcmp(key,"Up")) {
        if (x->selected) x->selected--;
    } else if (!strcmp(key,"r")) browse(x,x->dir);
    else if (!strcmp(key,"h") || !strcmp(key,"Backspace") || !strcmp(key,"Left")) {
        char *parent=SDL_strdup(x->dir);
        if (!parent) return NULL;
        size_t n=strlen(parent);
        if (n && (parent[n-1]=='/' || parent[n-1]=='\\')) n--;
        while (n && parent[n-1]!='/' && parent[n-1]!='\\') n--;
        parent[n]=0;
        if (n) browse(x,parent);
        SDL_free(parent);
    } else if (x->count && (!strcmp(key,"Return") || !strcmp(key,"l") || !strcmp(key,"Right"))) {
        Entry item=x->entries[x->selected];
        char *path=NULL;
        if (SDL_asprintf(&path,"%s%s%s",x->dir,item.name,item.directory ? "/" : "")<0) return NULL;
        if (!item.directory) return path;
        browse(x,path);
        SDL_free(path);
    }
    return NULL;
}
