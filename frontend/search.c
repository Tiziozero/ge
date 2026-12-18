#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "search.h"
#include <string.h>

static bool linked_path(const char *path) {
#ifdef _WIN32
    int chars=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,NULL,0);
    if (!chars) return true;
    wchar_t *wide=SDL_malloc((size_t)chars*sizeof *wide);
    if (!wide) return true;
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,path,-1,wide,chars)) {
        SDL_free(wide);
        return true;
    }
    DWORD attrs=GetFileAttributesW(wide);
    SDL_free(wide);
    return attrs==INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat info;
    return lstat(path,&info)!=0 || S_ISLNK(info.st_mode);
#endif
}

static bool stopped(Search *s) {
    return SDL_GetAtomicInt(&s->cancel) || SDL_GetAtomicInt(&s->count)>=RESULT_LIMIT;
}

// Publish a row only after its contents are complete.
static void result(Search *s, const char *path, size_t offset, int line, const char *preview) {
    int index=SDL_GetAtomicInt(&s->count);
    Match *row=&s->hits[index];
    row->path=SDL_strdup(path);
    if (!row->path) return;
    row->offset=offset;
    row->line=line;
    SDL_strlcpy(row->excerpt,preview,sizeof row->excerpt);
    row->excerpt[strcspn(row->excerpt,"\r\n")]=0;
    SDL_SetAtomicInt(&s->count,index+1);
}

static void grep_file(Search *s, const char *path) {
    size_t length=0;
    char *data=SDL_LoadFile(path,&length);
    if (!data) return;
    if (!memchr(data,0,length)) {
        int line=1;
        char *start=data;
        while (*start && !stopped(s)) {
            char *next=strchr(start,'\n');
            if (next) *next=0;
            char *hit=strstr(start,s->query);
            if (hit) {
                while (*start==' ' || *start=='\t') start++;
                result(s,path,(size_t)(hit-data),line,start);
            }
            if (!next) break;
            start=next+1;
            line++;
        }
    }
    SDL_free(data);
}

static SDL_EnumerationResult SDLCALL visit(void *user, const char *dir, const char *name) {
    Search *s=user;
    if (stopped(s)) return SDL_ENUM_SUCCESS;
    if (!strcmp(name,".") || !strcmp(name,"..") || !strcmp(name,".git") ||
        !strcmp(name,"node_modules")) return SDL_ENUM_CONTINUE;
    char *path=NULL;
    if (SDL_asprintf(&path,"%s%s",dir,name)<0) return SDL_ENUM_CONTINUE;
    SDL_PathInfo info;
    if (!linked_path(path) && SDL_GetPathInfo(path,&info)) {
        if (info.type==SDL_PATHTYPE_DIRECTORY) {
            int depth=0;
            for (char *p=path; *p; p++) if (*p=='/' || *p=='\\') depth++;
            if (depth<48) SDL_EnumerateDirectory(path,visit,s);
        } else if (info.type==SDL_PATHTYPE_FILE) {
            if (s->mode==FIND_FILE) {
                if (!*s->query || SDL_strcasestr(path,s->query)) result(s,path,0,0,"");
            } else if (info.size<=8*1024*1024) grep_file(s,path);
        }
    }
    SDL_free(path);
    return stopped(s) ? SDL_ENUM_SUCCESS : SDL_ENUM_CONTINUE;
}

static int SDLCALL scan(void *user) {
    Search *s=user;
    SDL_EnumerateDirectory(".",visit,s);
    SDL_SetAtomicInt(&s->done,1);
    return 0;
}

static void stop_scan(Search *s) {
    if (s->thread) {
        SDL_SetAtomicInt(&s->cancel,1);
        SDL_WaitThread(s->thread,NULL);
        s->thread=NULL;
    }
    for (int i=0; i<SDL_GetAtomicInt(&s->count); i++) SDL_free(s->hits[i].path);
    SDL_SetAtomicInt(&s->count,0);
    SDL_SetAtomicInt(&s->cancel,0);
    SDL_SetAtomicInt(&s->done,0);
    s->selected=0;
}

void search_reset(Search *s) {
    stop_scan(s);
    *s=(Search){0};
}

void search_update(Search *s, Editor *e) {
    stop_scan(s);
    if (s->mode==FIND_TEXT) {
        e->caret=s->origin;
        s->found=find_match(e,s->query,s->reverse,!s->reverse);
    } else if (s->mode==FIND_FILE || *s->query) {
        s->thread=SDL_CreateThread(scan,"ge-search",s);
        s->failed=!s->thread;
    }
}

void search_key(Search *s, Editor *e, const char *name, Command cmd) {
    size_t len=strlen(s->query);
    if (name) {
        if (strlen(name)>=sizeof s->query-len) return;
        stop_scan(s);
        strcpy(s->query+len,name);
    } else if (cmd==ERASE && len) {
        stop_scan(s);
        do { len--; } while (len && (s->query[len]&0xc0)==0x80);
        s->query[len]=0;
    } else if ((cmd==ERASE_WORD || cmd==ERASE_LINE) && len) {
        stop_scan(s);
        s->query[cmd==ERASE_LINE ? 0 : word_edge(s->query,len,len,true)]=0;
    } else if (cmd==PASTE) {
        char *text=SDL_GetClipboardText();
        if (text) {
            text[strcspn(text,"\r\n")]=0;
            search_key(s,e,text,NONE);
            SDL_free(text);
        }
        return;
    } else {
        int step=0;
        if (cmd==MOVE_DOWN) step=1;
        if (cmd==MOVE_UP) step=-1;
        if (!step) return;
        if (s->mode==FIND_TEXT) s->found=find_match(e,s->query,step<0,false);
        else {
            int total=SDL_GetAtomicInt(&s->count);
            if (total) s->selected=(s->selected+step+total)%total;
        }
        return;
    }
    search_update(s,e);
}
