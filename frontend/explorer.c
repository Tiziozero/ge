#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include "explorer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#ifdef _WIN32
#include <windows.h>
#include <wchar.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

void clear_explorer(Explorer *x) {
    for (int i=0;i<x->total;i++) SDL_free(x->entries[i].name);
    SDL_free(x->visible);
    SDL_free(x->entries);
    SDL_free(x->dir);
    *x=(Explorer){0};
}

static SDL_EnumerationResult SDLCALL collect(void *data, const char *dir, const char *name) {
    Explorer *x=data;
    if (!strcmp(name,".") || !strcmp(name,"..")) return SDL_ENUM_CONTINUE;
    if (x->total==x->capacity) {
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
    x->entries[x->total++]=(Entry){copy,info.type==SDL_PATHTYPE_DIRECTORY};
    return SDL_ENUM_CONTINUE;
}

static int compare_entries(const void *left,const void *right) {
    const Entry *a=left,*b=right;
    if (a->directory!=b->directory) return b->directory-a->directory;
    return SDL_strcasecmp(a->name,b->name);
}

Entry visible_entry(const Explorer *x,int index) {
    return x->entries[x->visible[index]];
}

void filter_entries(Explorer *x,const char *query) {
    int selected=x->count ? x->visible[x->selected] : -1;
    x->top=x->selected=x->count=0;
    for (int i=0;i<x->total;i++) {
        if (*query && !SDL_strcasestr(x->entries[i].name,query)) continue;
        if (i==selected) x->selected=x->count;
        x->visible[x->count++]=i;
    }
}

#ifdef _WIN32
static wchar_t *wide_path(const char *path) {
    return (wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",path,SDL_strlen(path)+1);
}
#endif

// Relative directories need a full path, otherwise "parent" has nowhere to go.
static char *absolute_path(const char *path) {
    char *full=NULL;
#ifdef _WIN32
    wchar_t *wide=wide_path(path);
    wchar_t *found=wide ? _wfullpath(NULL,wide,0) : NULL;
    if (found) full=SDL_iconv_string("UTF-8","UTF-16LE",(const char *)found,
                                     (wcslen(found)+1)*sizeof *found);
    SDL_free(wide);
#else
    char *found=realpath(path,NULL);
    if (found) full=SDL_strdup(found);
#endif
    free(found);
    return full;
}

bool browse(Explorer *x,const char *path) {
    Explorer next={0};
    if (path && *path) {
        bool relative=path[0]!='/' && path[0]!='\\' && path[1]!=':';
        char *full=relative ? absolute_path(path) : SDL_strdup(path);
        if (!full) return SDL_SetError("Cannot open %s.",path);
        size_t n=strlen(full);
        bool slash=full[n-1]=='/' || full[n-1]=='\\';
        int made=SDL_asprintf(&next.dir,"%s%s",full,slash ? "" : "/");
        SDL_free(full);
        if (made<0) return false;
    } else next.dir=SDL_GetCurrentDirectory();
    if (!next.dir || !SDL_EnumerateDirectory(next.dir,collect,&next)) {
        clear_explorer(&next);
        return false;
    }
    if (next.total) {
        next.visible=SDL_malloc(sizeof *next.visible*next.total);
        if (!next.visible) { clear_explorer(&next); return false; }
        qsort(next.entries,next.total,sizeof(Entry),compare_entries);
    }
    if (x->dir && !strcmp(x->dir,next.dir)) SDL_strlcpy(next.filter,x->filter,sizeof next.filter);
    filter_entries(&next,next.filter);
    clear_explorer(x);
    *x=next;
    return true;
}

static void select_index(Explorer *x,int index) {
    x->selected=SDL_clamp(index,0,SDL_max(0,x->count-1));
}

static void select_name(Explorer *x,const char *name) {
    for (int i=0;i<x->count;i++)
        if (!strcmp(visible_entry(x,i).name,name)) { x->selected=i; return; }
}

static bool open_parent(Explorer *x) {
    char *path=SDL_strdup(x->dir);
    if (!path) return false;
    size_t n=strlen(path);
    if (n && (path[n-1]=='/' || path[n-1]=='\\')) path[--n]=0;
    while (n && path[n-1]!='/' && path[n-1]!='\\') n--;
    char *child=n ? SDL_strdup(path+n) : NULL;
    path[n]=0;
    bool ok=child && browse(x,path);
    if (ok) select_name(x,child);
    SDL_free(child);
    SDL_free(path);
    return ok;
}

// Jump to the next name starting with target, wrapping at either end.
void explorer_seek(Explorer *x,const char *target,bool back,unsigned count) {
    size_t n=strlen(target);
    if (!n || !x->count) return;
    int step=back ? x->count-1 : 1, at=x->selected;
    for (unsigned i=0;i<SDL_max(count,1u);i++) {
        int start=at;
        do at=(at+step)%x->count;
        while (at!=start && SDL_strncasecmp(visible_entry(x,at).name,target,n));
        if (at==start) break;
    }
    x->selected=at;
}

// A zero count means no count was typed.
char *explorer_action(Explorer *x,Command cmd,unsigned count,int rows) {
    int times=count ? (int)count : 1, half=SDL_max(rows/2,1);
    bool elsewhere=cmd==ACCEPT_RIGHT || cmd==ACCEPT_TAB;
    switch (cmd) {
    case MOVE_DOWN: select_index(x,x->selected+times); break;
    case MOVE_UP: select_index(x,x->selected-times); break;
    case HALF_DOWN: select_index(x,x->selected+half); break;
    case HALF_UP: select_index(x,x->selected-half); break;
    case FIRST_LINE: select_index(x,times-1); break;
    case LAST_LINE: select_index(x,count ? times-1 : x->count-1); break;
    case PARENT_DIR:
        while (times-->0 && open_parent(x)) {}
        break;
    case REFRESH_DIR: {
        char *name=x->count ? SDL_strdup(visible_entry(x,x->selected).name) : NULL;
        if (browse(x,x->dir) && name) select_name(x,name);
        SDL_free(name);
        break;
    }
    case ACCEPT: case ACCEPT_RIGHT: case ACCEPT_TAB: {
        if (!x->count) break;
        Entry item=visible_entry(x,x->selected);
        char *path=NULL;
        if (SDL_asprintf(&path,"%s%s%s",x->dir,item.name,item.directory ? "/" : "")<0) return NULL;
        if (!item.directory || elsewhere) return path;
        browse(x,path);
        SDL_free(path);
        break;
    }
    default: break;
    }
    return NULL;
}

#ifndef _WIN32
// Resolve parent-directory aliases while keeping a symlink entry distinct from its target.
static char *entry_path(const char *path) {
    const char *slash=strrchr(path,'/');
    if (slash && !slash[1]) return realpath(path,NULL);
    char *parent=slash ? strndup(path,slash==path ? 1 : (size_t)(slash-path)) : strdup(".");
    if (!parent) return NULL;
    char *dir=realpath(parent,NULL);
    free(parent);
    if (!dir) return NULL;
    const char *name=slash ? slash+1 : path;
    size_t bytes=strlen(dir)+strlen(name)+2;
    char *full=malloc(bytes);
    if (full) snprintf(full,bytes,"%s/%s",dir,name);
    free(dir);
    return full;
}
#endif

bool same_path(const char *first,const char *second) {
    if (!first || !second) return false;
    if (!strcmp(first,second)) return true;
#ifdef _WIN32
    wchar_t *a=wide_path(first), *b=wide_path(second);
    wchar_t *left=a ? _wfullpath(NULL,a,0) : NULL;
    wchar_t *right=b ? _wfullpath(NULL,b,0) : NULL;
    bool same=left && right && !_wcsicmp(left,right);
    SDL_free(a);
    SDL_free(b);
#else
    char *left=entry_path(first), *right=entry_path(second);
    bool same=left && right && !strcmp(left,right);
#endif
    free(left);
    free(right);
    return same;
}

bool change_entry(FileAction action,const char *oldpath,const char *path) {
#ifdef _WIN32
    wchar_t *dest=wide_path(path);
    if (!dest) return false;
    bool ok=false;
    if (action==ENTRY_FILE_CREATE) {
        HANDLE file=CreateFileW(dest,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if (file!=INVALID_HANDLE_VALUE) ok=CloseHandle(file)!=0;
    } else if (action==ENTRY_FOLDER_CREATE) ok=CreateDirectoryW(dest,NULL)!=0;
    else if (action==ENTRY_FILE_DELETE) ok=DeleteFileW(dest)!=0;
    else if (action==ENTRY_FILE_RENAME) {
        wchar_t *source=wide_path(oldpath);
        if (!source) { SDL_free(dest); return false; }
        ok=MoveFileW(source,dest)!=0;
        DWORD code=GetLastError();
        SDL_free(source);
        SetLastError(code);
    }
    DWORD code=GetLastError();
    SDL_free(dest);
    if (!ok) return SDL_SetError("File operation failed (Windows error %lu).",(unsigned long)code);
#else
    int result=-1;
    if (action==ENTRY_FILE_CREATE) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
        if (fd>=0) result=close(fd);
    } else if (action==ENTRY_FOLDER_CREATE) result=mkdir(path,0777);
    else if (action==ENTRY_FILE_DELETE) result=unlink(path);
    else if (action==ENTRY_FILE_RENAME) {
#if defined(__linux__)
        result=renameat2(AT_FDCWD,oldpath,AT_FDCWD,path,RENAME_NOREPLACE);
#elif defined(__APPLE__)
        result=renamex_np(oldpath,path,RENAME_EXCL);
#else
        errno=ENOTSUP;
#endif
    }
    if (result<0) return SDL_SetError("%s",strerror(errno));
#endif
    return true;
}
