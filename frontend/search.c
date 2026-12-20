#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#else
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif
#include "search.h"
#include "../engine/config.h"
#include <limits.h>
#include <string.h>

#ifndef _WIN32
// Links are not followed, so a link to a parent folder cannot make the listing go round forever.
static bool linked_path(const char *path) {
    struct stat info;
    return lstat(path,&info)!=0 || S_ISLNK(info.st_mode);
}
#endif

static bool stopped(Search *s) {
    return SDL_GetAtomicInt(&s->cancel) || SDL_GetAtomicInt(&s->count)>=RESULT_LIMIT;
}

// Publish a row only after its contents are complete.
static void result(Search *s, const char *path, size_t offset, int line, const char *preview, int mark, int mark_len) {
    int index=SDL_GetAtomicInt(&s->count);
    Match *row=&s->hits[index];
    row->path=SDL_strdup(path);
    if (!row->path) return;
    row->offset=offset;
    row->line=line;
    SDL_strlcpy(row->excerpt,preview,sizeof row->excerpt);
    row->excerpt[strcspn(row->excerpt,"\r\n")]=0;
    size_t shown=strlen(row->excerpt);
    row->mark=(unsigned char)SDL_min((size_t)mark,shown);
    row->mark_len=(unsigned char)SDL_min((size_t)mark_len,shown-row->mark);
    SDL_SetAtomicInt(&s->count,index+1);
}

// Smart case: a query in lower case ignores case; any capital makes it exact.
static bool ignore_case(const char *query) {
    for (const char *p=query; *p; p++) if (*p>='A' && *p<='Z') return false;
    return true;
}

static bool same(char a, char b, bool fold) {
    if (fold) {
        if (a>='A' && a<='Z') a+=32;
        if (b>='A' && b<='Z') b+=32;
    }
    return a==b;
}

static const char *find(const char *text, size_t length, const char *term, size_t n, bool fold) {
    if (!n || n>length) return n ? NULL : text;
    for (size_t i=0; i+n<=length; i++) {
        size_t j=0;
        while (j<n && same(text[i+j],term[j],fold)) j++;
        if (j==n) return text+i;
    }
    return NULL;
}

// .gitignore at the top of the folder. Patterns with a slash before their end are matched against
// the whole path from there; others against the name alone. Lines starting with ! are not supported.
enum { MAX_RULES=256 };
typedef struct { char pattern[128]; bool folder, anchored; } Rule;

static bool glob(const char *p, const char *t) {
    if (!*p) return !*t;
    if (p[0]=='*' && p[1]=='*') {
        while (*p=='*') p++;
        if (*p=='/') p++;
        for (;; t++) {
            if (glob(p,t)) return true;
            if (!*t) return false;
        }
    }
    if (*p=='*') {
        for (;; t++) {
            if (glob(p+1,t)) return true;
            if (!*t || *t=='/') return false;
        }
    }
    if (!*t || (*p!='?' && *p!=*t) || (*p=='?' && *t=='/')) return false;
    return glob(p+1,t+1);
}

static int read_rules(Rule *rules) {
    size_t length=0;
    char *data=SDL_LoadFile(".gitignore",&length);
    if (!data) return 0;
    int count=0;
    for (char *line=data, *next; line && count<MAX_RULES; line=next) {
        next=strchr(line,'\n');
        if (next) *next++=0;
        line[strcspn(line,"\r")]=0;
        while (*line==' ' || *line=='\t') line++;
        size_t n=strlen(line);
        while (n && (line[n-1]==' ' || line[n-1]=='\t')) line[--n]=0;
        if (!n || *line=='#' || *line=='!') continue;
        Rule *r=&rules[count];
        r->folder=line[n-1]=='/';
        if (r->folder) line[--n]=0;
        if (!strncmp(line,"**/",3)) line+=3;
        r->anchored=*line=='/' || strchr(line,'/');
        if (*line=='/') line++;
        if (!*line || strlen(line)>=sizeof r->pattern) continue;
        strcpy(r->pattern,line);
        count++;
    }
    SDL_free(data);
    return count;
}

typedef struct { Search *s; Rule rules[MAX_RULES]; int rules_count; } Listing;

static bool ignored(const Listing *l, const char *relative, const char *name, bool folder) {
    if (!strcmp(name,".git") || !strcmp(name,"node_modules")) return true;
    for (int i=0; i<l->rules_count; i++) {
        const Rule *r=&l->rules[i];
        if (r->folder && !folder) continue;
        if (glob(r->pattern,r->anchored ? relative : name)) return true;
    }
    return false;
}

static void add_file(Search *s, const char *path) {
    if (s->file_count==s->file_capacity) {
        int capacity=s->file_capacity ? 2*s->file_capacity : 1024;
        char **grown=SDL_realloc(s->files,(size_t)capacity*sizeof *grown);
        if (!grown) return;
        s->files=grown;
        s->file_capacity=capacity;
    }
    char *copy=SDL_strdup(path);
    if (copy) s->files[s->file_count++]=copy;
}

static bool listing_stopped(const Listing *l) {
    return SDL_GetAtomicInt(&l->s->stop_listing) || l->s->file_count>=500000;
}

// Folders more than 48 deep are not entered.
static int folder_depth(const char *relative) {
    int depth=0;
    for (const char *p=relative; *p; p++) depth+=*p=='/';
    return depth;
}

#ifdef _WIN32
// One folder, relative to the current one with forward slashes and ending in one ("" for the
// top). Each name arrives with its kind, so nothing more is asked of the disk per file.
// Links and junctions (reparse points) are not followed.
static void walk(Listing *l, const char *relative) {
    char *pattern=NULL;
    if (SDL_asprintf(&pattern,"%s*",*relative ? relative : "./")<0) return;
    int chars=MultiByteToWideChar(CP_UTF8,0,pattern,-1,NULL,0);
    wchar_t *wide=chars>0 ? SDL_malloc((size_t)chars*sizeof *wide) : NULL;
    if (wide && !MultiByteToWideChar(CP_UTF8,0,pattern,-1,wide,chars)) { SDL_free(wide); wide=NULL; }
    SDL_free(pattern);
    if (!wide) return;
    WIN32_FIND_DATAW found;
    HANDLE search=FindFirstFileExW(wide,FindExInfoBasic,&found,FindExSearchNameMatch,NULL,FIND_FIRST_EX_LARGE_FETCH);
    SDL_free(wide);
    if (search==INVALID_HANDLE_VALUE) return;
    do {
        const wchar_t *n=found.cFileName;
        if (!wcscmp(n,L".") || !wcscmp(n,L"..") || (found.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) continue;
        char name[MAX_PATH*3];
        if (!WideCharToMultiByte(CP_UTF8,0,n,-1,name,(int)sizeof name,NULL,NULL)) continue;
        bool folder=(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)!=0;
        char *path=NULL;
        if (SDL_asprintf(&path,"%s%s",relative,name)<0) continue;
        if (!ignored(l,path,name,folder)) {
            if (!folder) add_file(l->s,path);
            else if (folder_depth(path)<48) {
                char *inside=NULL;
                if (SDL_asprintf(&inside,"%s/",path)>=0) walk(l,inside);
                SDL_free(inside);
            }
        }
        SDL_free(path);
    } while (!listing_stopped(l) && FindNextFileW(search,&found));
    FindClose(search);
}
#else
static SDL_EnumerationResult SDLCALL visit(void *user, const char *dir, const char *name) {
    Listing *l=user;
    Search *s=l->s;
    if (listing_stopped(l)) return SDL_ENUM_SUCCESS;
    if (!strcmp(name,".") || !strcmp(name,"..")) return SDL_ENUM_CONTINUE;
    char *path=NULL;
    if (SDL_asprintf(&path,"%s%s",dir,name)<0) return SDL_ENUM_CONTINUE;
    // Paths are kept relative to the folder, with forward slashes.
    char *relative=path;
    if (relative[0]=='.' && (relative[1]=='/' || relative[1]=='\\')) relative+=2;
    for (char *p=relative; *p; p++) if (*p=='\\') *p='/';
    SDL_PathInfo info;
    if (!linked_path(path) && SDL_GetPathInfo(path,&info)) {
        bool folder=info.type==SDL_PATHTYPE_DIRECTORY;
        if (!ignored(l,relative,name,folder)) {
            if (folder) {
                if (folder_depth(relative)<48) SDL_EnumerateDirectory(path,visit,l);
            } else if (info.type==SDL_PATHTYPE_FILE) add_file(s,relative);
        }
    }
    SDL_free(path);
    return SDL_GetAtomicInt(&s->stop_listing) ? SDL_ENUM_SUCCESS : SDL_ENUM_CONTINUE;
}
#endif

static int SDLCALL compare_paths(const void *a, const void *b) {
    return SDL_strcasecmp(*(char *const *)a,*(char *const *)b);
}

static int SDLCALL list_files(void *user) {
    Search *s=user;
    Listing *l=SDL_calloc(1,sizeof *l);
    if (l) {
        l->s=s;
        l->rules_count=read_rules(l->rules);
#ifdef _WIN32
        walk(l,"");
#else
        SDL_EnumerateDirectory(".",visit,l);
#endif
        SDL_free(l);
        SDL_qsort(s->files,(size_t)s->file_count,sizeof *s->files,compare_paths);
    }
    SDL_SetAtomicInt(&s->listed,1);
    return 0;
}

// Searches start once the files are listed, or give up when typing moves on.
static bool wait_for_files(Search *s) {
    while (!SDL_GetAtomicInt(&s->listed)) {
        if (SDL_GetAtomicInt(&s->cancel)) return false;
        SDL_Delay(2);
    }
    return true;
}

static const char *base_name(const char *path) {
    const char *name=path;
    for (const char *p=path; *p; p++) if (*p=='/') name=p+1;
    return name;
}

static bool boundary(const char *text, const char *at) {
    return at==text || strchr("/._- ",at[-1]) ||
           (at[-1]>='a' && at[-1]<='z' && at[0]>='A' && at[0]<='Z');
}

// The term's letters in order with gaps between them. Letters together, or starting words,
// score higher. Returns -1 when they do not all appear; marks the letters of the best match.
static int fuzzy(const char *text, const char *term, size_t n, bool fold, bool *marked) {
    int best=-1;
    size_t best_start=0;
    for (const char *start=text; *start; start++) {
        if (!same(*start,term[0],fold)) continue;
        int score=0;
        size_t j=0;
        const char *last=NULL;
        for (const char *at=start; *at && j<n; at++) {
            if (!same(*at,term[j],fold)) continue;
            score+=10;
            if (last && at==last+1) score+=15;
            else if (last) score-=(int)SDL_min(at-last-1,10);
            if (boundary(text,at)) score+=20;
            last=at;
            j++;
        }
        if (j<n) break; /* later starts cannot find more */
        if (score>best) { best=score; best_start=(size_t)(start-text); }
    }
    if (best>=0 && marked) {
        size_t j=0;
        for (size_t i=best_start; text[i] && j<n; i++)
            if (same(text[i],term[j],fold)) { marked[i]=true; j++; }
    }
    return best<0 ? -1 : SDL_clamp(best,0,999);
}

// From strictest to loosest: the whole name, its start, inside it, inside the path,
// then the letters in order through the name, then through the path.
static int term_score(const char *path, const char *term, size_t n, bool fold, bool *marked) {
    const char *name=base_name(path);
    size_t name_length=strlen(name), offset=(size_t)(name-path);
    const char *at=find(name,name_length,term,n,fold);
    int score=-1;
    if (at && name_length==n) score=6000;
    else if (at==name) score=5000;
    else if (at) score=4000+(boundary(name,at) ? 100 : 0);
    else if ((at=find(path,strlen(path),term,n,fold))) score=3000+(boundary(path,at) ? 100 : 0);
    if (score>=0) {
        if (marked) for (size_t i=0; i<n; i++) marked[(size_t)(at-path)+i]=true;
        return score;
    }
    int q=fuzzy(name,term,n,fold,marked ? marked+offset : NULL);
    if (q>=0) return 2000+q;
    q=fuzzy(path,term,n,fold,marked);
    return q>=0 ? 1000+q : -1;
}

// Words in the query, split by spaces, must all match, in any order. LONG_MIN means no match.
static long file_score(const char *query, const char *path, bool fold, bool *marked) {
    long total=0;
    for (const char *p=query; *p; ) {
        while (*p==' ') p++;
        size_t n=strcspn(p," ");
        if (!n) break;
        int score=term_score(path,p,n,fold,marked);
        if (score<0) return LONG_MIN;
        total+=score;
        p+=n;
    }
    return total*256-(long)SDL_min(strlen(path),255);
}

void search_marks(const Search *s, const char *path, bool *marked) {
    memset(marked,0,strlen(path));
    if (s->mode==FIND_FILE) file_score(s->query,path,ignore_case(s->query),marked);
}

typedef struct { long score; int index; } Ranked;

static int SDLCALL compare_ranked(const void *a, const void *b) {
    const Ranked *x=a, *y=b;
    return x->score<y->score ? 1 : x->score>y->score ? -1 : x->index-y->index;
}

static int SDLCALL rank_files(void *user) {
    Search *s=user;
    Ranked *ranked=NULL;
    if (!wait_for_files(s) || !(ranked=SDL_malloc(((size_t)s->file_count+1)*sizeof *ranked))) goto done;
    bool fold=ignore_case(s->query);
    int found=0;
    for (int i=0; i<s->file_count && !SDL_GetAtomicInt(&s->cancel); i++) {
        long score=file_score(s->query,s->files[i],fold,NULL);
        if (score!=LONG_MIN) ranked[found++]=(Ranked){score,i};
    }
    SDL_qsort(ranked,(size_t)found,sizeof *ranked,compare_ranked);
    for (int i=0; i<found && !stopped(s); i++) result(s,s->files[ranked[i].index],0,0,"",0,0);
done:
    SDL_free(ranked);
    SDL_SetAtomicInt(&s->done,1);
    return 0;
}

// The line around the match, so a match far along a long line still shows.
static void excerpt(Search *s, const char *path, const char *data, const char *line, const char *hit, int number) {
    while (*line==' ' || *line=='\t') line++;
    const char *from=line, *end=line+strcspn(line,"\r\n");
    char text[128]="";
    size_t used=0;
    if (hit-line>40) {
        from=hit-30;
        while ((*from&0xc0)==0x80) from++;
        strcpy(text,"\xe2\x80\xa6");
        used=3;
    }
    size_t n=SDL_min((size_t)(end-from),sizeof text-1-used);
    while (n && from+n<end && (from[n]&0xc0)==0x80) n--;
    memcpy(text+used,from,n);
    text[used+n]=0;
    result(s,path,(size_t)(hit-data),number,text,(int)(used+(size_t)(hit-from)),(int)strlen(s->query));
}

static void grep_file(Search *s, const char *path, bool fold) {
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path,&info) || info.size>8*1024*1024) return;
    size_t length=0, n=strlen(s->query);
    char *data=SDL_LoadFile(path,&length);
    if (!data) return;
    if (!memchr(data,0,length)) {
        int line=1;
        for (char *start=data; *start && !stopped(s); line++) {
            char *next=strchr(start,'\n');
            size_t width=next ? (size_t)(next-start) : strlen(start);
            const char *hit=find(start,width,s->query,n,fold);
            if (hit) excerpt(s,path,data,start,hit,line);
            if (!next) break;
            start=next+1;
        }
    }
    SDL_free(data);
}

static int SDLCALL grep_files(void *user) {
    Search *s=user;
    if (wait_for_files(s)) {
        bool fold=ignore_case(s->query);
        for (int i=0; i<s->file_count && !stopped(s); i++) grep_file(s,s->files[i],fold);
    }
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
    if (s->lister) {
        SDL_SetAtomicInt(&s->stop_listing,1);
        SDL_WaitThread(s->lister,NULL);
    }
    for (int i=0; i<s->file_count; i++) SDL_free(s->files[i]);
    SDL_free(s->files);
    *s=(Search){0};
}

// List the bindings that would win in the pane where the palette opened.
static void palette_results(Search *s) {
    const Keymap *map=s->palette_map;
    s->failed=false;
    bool seen[COMMAND_COUNT]={false};
    int count=0;
    for (int i=0;i<map->count && count<RESULT_LIMIT;i++) {
        const Binding *b=&map->entries[i];
        Command cmd=b->command;
        if ((b->scope!=S_GLOBAL && b->scope!=s->palette_scope) ||
            (b->mode!=ANY && b->mode!=s->palette_mode) || cmd==NONE ||
            cmd==COMMAND_PALETTE || seen[cmd] || SDL_strstr(b->key,"Mouse")) continue;
        if (lookup(map,s->palette_scope,s->palette_mode,b->key)!=cmd ||
            (cmd==RUN_LUA && lookup_ref!=b->ref)) continue;
        const char *name=cmd==RUN_LUA ? "Lua action" : command_name(cmd);
        char label[64];
        SDL_strlcpy(label,name,sizeof label);
        for (char *c=label;*c;c++) if (*c=='_') *c=' ';
        label[0]=(char)SDL_toupper((unsigned char)label[0]);
        if (!SDL_strcasestr(label,s->query) && !SDL_strcasestr(name,s->query) &&
            !SDL_strcasestr(b->key,s->query)) continue;
        Match *hit=&s->hits[count];
        hit->path=SDL_strdup(label);
        if (!hit->path) { s->failed=true; break; }
        hit->binding=i;
        SDL_strlcpy(hit->excerpt,b->key,sizeof hit->excerpt);
        if (cmd!=RUN_LUA) seen[cmd]=true;
        count++;
    }
    SDL_SetAtomicInt(&s->count,count);
}

void search_update(Search *s, Editor *e) {
    stop_scan(s);
    if (s->mode==COMMAND_PALETTE) { palette_results(s); return; }
    if (s->mode==FIND_TEXT && s->terminal) {
        // Each change searches again from where the cursor started.
        s->terminal->cursor=s->term_origin;
        s->terminal->scroll=s->term_scroll;
        s->found=terminal_find(s->terminal,s->query,s->reverse,s->margin);
        return;
    }
    if (s->mode==FIND_TEXT) {
        e->caret=s->origin;
        s->found=find_match(e,s->query,s->reverse,!s->reverse);
        return;
    }
    if (!s->lister) s->lister=SDL_CreateThread(list_files,"ge-files",s);
    s->failed=!s->lister;
    // A single letter matches most lines, so grep waits for two.
    if (s->failed || (s->mode==GREP_FILES && strlen(s->query)<2)) return;
    s->thread=SDL_CreateThread(s->mode==FIND_FILE ? rank_files : grep_files,"ge-search",s);
    s->failed=!s->thread;
}

void search_key(Search *s, Editor *e, const char *name, Command cmd) {
    char *clip=NULL;
    if (cmd==PASTE) {
        clip=SDL_GetClipboardText();
        if (!clip) return;
        clip[strcspn(clip,"\r\n")]=0;
        name=clip;
    }
    // Edit a copy: a running search reads the query, so it stops before the query changes.
    char query[sizeof s->query];
    size_t cursor=s->cursor, anchor=s->anchor;
    memcpy(query,s->query,sizeof query);
    int changed=edit_line(query,sizeof query,&cursor,&anchor,name,name ? NONE : cmd);
    SDL_free(clip);
    if (changed>=0) {
        if (changed) {
            stop_scan(s);
            memcpy(s->query,query,sizeof query);
        }
        s->cursor=cursor;
        s->anchor=anchor;
        if (changed) search_update(s,e);
        return;
    }
    int step=cmd==MOVE_DOWN ? 1 : cmd==MOVE_UP ? -1 : 0;
    if (!step) return;
    if (s->mode==FIND_TEXT && s->terminal) s->found=terminal_find(s->terminal,s->query,step<0,s->margin);
    else if (s->mode==FIND_TEXT) s->found=find_match(e,s->query,step<0,false);
    else {
        int total=SDL_GetAtomicInt(&s->count);
        if (total) s->selected=(s->selected+step+total)%total;
    }
}
