#ifndef _WIN32
#define _GNU_SOURCE
#endif
#include "explorer.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wchar.h>
#else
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

void format_size(char *out, size_t n, Uint64 bytes) {
    static const char *units[]={"B","KB","MB","GB","TB"};
    double value=(double)bytes;
    size_t unit=0;
    while (value>=1000 && unit+1<SDL_arraysize(units)) { value/=1024; unit++; }
    SDL_snprintf(out,n,unit && value<9.95 ? "%.1f %s" : "%.0f %s",value,units[unit]);
}

// This year's dates show the time instead of the year.
static void format_date(char *out, size_t n, SDL_Time time, int this_year) {
    static const char *months[]={"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
    SDL_DateTime at;
    *out=0;
    if (!time || !SDL_TimeToDateTime(time,&at,true)) return;
    if (at.year==this_year) SDL_snprintf(out,n,"%d %s %02d:%02d",at.day,months[at.month-1],at.hour,at.minute);
    else SDL_snprintf(out,n,"%d %s %d",at.day,months[at.month-1],at.year);
}

static int current_year(void) {
    SDL_Time now=0;
    SDL_DateTime today;
    return SDL_GetCurrentTime(&now) && SDL_TimeToDateTime(now,&today,true) ? today.year : 0;
}

// Takes ownership of name.
static bool add_entry(Explorer *x, char *name, bool directory, Uint64 size, SDL_Time modified, int this_year) {
    if (x->total==x->capacity) {
        int cap=x->capacity ? x->capacity*2 : 64;
        Entry *entries=SDL_realloc(x->entries,(size_t)cap*sizeof *entries);
        if (!entries) { SDL_free(name); return false; }
        x->entries=entries;
        x->capacity=cap;
    }
    Entry *e=&x->entries[x->total++];
    *e=(Entry){.name=name,.directory=directory,.size=size,.modified=modified};
    if (!directory) format_size(e->size_text,sizeof e->size_text,size);
    format_date(e->date_text,sizeof e->date_text,modified,this_year);
    return true;
}

#ifdef _WIN32
static wchar_t *wide_path(const char *path);

// One call to the system for each batch of names, which also brings their kind, size and date.
// Asking for those a file at a time, as a portable listing must, costs a trip to the disk each.
static bool list_directory(Explorer *x, const char *dir) {
    char *pattern=NULL;
    size_t n=strlen(dir);
    bool slash=n && (dir[n-1]=='/' || dir[n-1]=='\\');
    if (SDL_asprintf(&pattern,"%s%s*",dir,slash ? "" : "/")<0) return false;
    wchar_t *wide=wide_path(pattern);
    SDL_free(pattern);
    if (!wide) return false;
    WIN32_FIND_DATAW found;
    HANDLE search=FindFirstFileExW(wide,FindExInfoBasic,&found,FindExSearchNameMatch,NULL,FIND_FIRST_EX_LARGE_FETCH);
    SDL_free(wide);
    if (search==INVALID_HANDLE_VALUE) {
        DWORD code=GetLastError();
        // An empty drive root has no entries at all, not even . and ..
        return code==ERROR_FILE_NOT_FOUND ? true : SDL_SetError("Cannot open %s (Windows error %" PRIu32 ").",dir,(u32)code);
    }
    int this_year=current_year();
    bool ok=true;
    do {
        const wchar_t *n=found.cFileName;
        if (!wcscmp(n,L".") || !wcscmp(n,L"..")) continue;
        int bytes=WideCharToMultiByte(CP_UTF8,0,n,-1,NULL,0,NULL,NULL);
        char *name=bytes>0 ? SDL_malloc((size_t)bytes) : NULL;
        if (!name || !WideCharToMultiByte(CP_UTF8,0,n,-1,name,bytes,NULL,NULL)) { SDL_free(name); ok=false; break; }
        bool directory=(found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)!=0;
        Uint64 size=directory ? 0 : ((Uint64)found.nFileSizeHigh<<32)|found.nFileSizeLow;
        SDL_Time modified=SDL_TimeFromWindows(found.ftLastWriteTime.dwLowDateTime,found.ftLastWriteTime.dwHighDateTime);
        if (!add_entry(x,name,directory,size,modified,this_year)) { ok=false; break; }
    } while (FindNextFileW(search,&found));
    FindClose(search);
    return ok;
}
#else
typedef struct { Explorer *x; int this_year; } Listing;

static SDL_EnumerationResult SDLCALL collect(void *data, const char *dir, const char *name) {
    Listing *list=data;
    if (!strcmp(name,".") || !strcmp(name,"..")) return SDL_ENUM_CONTINUE;
    char *path=NULL;
    if (SDL_asprintf(&path,"%s%s",dir,name)<0) return SDL_ENUM_FAILURE;
    SDL_PathInfo info;
    // Keep entries that cannot be read, such as broken links, so they can still be deleted.
    if (!SDL_GetPathInfo(path,&info)) info=(SDL_PathInfo){0};
    SDL_free(path);
    char *copy=SDL_strdup(name);
    if (!copy) return SDL_ENUM_FAILURE;
    bool directory=info.type==SDL_PATHTYPE_DIRECTORY;
    if (!add_entry(list->x,copy,directory,directory ? 0 : info.size,info.modify_time,list->this_year))
        return SDL_ENUM_FAILURE;
    return SDL_ENUM_CONTINUE;
}

static bool list_directory(Explorer *x, const char *dir) {
    Listing list={x,current_year()};
    return SDL_EnumerateDirectory(dir,collect,&list);
}
#endif

static int compare_names(const void *left,const void *right) {
    const Entry *a=left,*b=right;
    if (a->directory!=b->directory) return b->directory-a->directory;
    int order=SDL_strcasecmp(a->name,b->name);
    return order ? order : strcmp(a->name,b->name);
}

// Newest and largest come first.
static int compare_modified(const void *left,const void *right) {
    const Entry *a=left,*b=right;
    if (a->directory!=b->directory || a->modified==b->modified) return compare_names(a,b);
    return a->modified<b->modified ? 1 : -1;
}

static int compare_sizes(const void *left,const void *right) {
    const Entry *a=left,*b=right;
    if (a->directory!=b->directory || a->directory || a->size==b->size) return compare_names(a,b);
    return a->size<b->size ? 1 : -1;
}

static void order_entries(Explorer *x) {
    static int (*const orders[])(const void *,const void *)={
        [SORT_NAME]=compare_names,[SORT_MODIFIED]=compare_modified,[SORT_SIZE]=compare_sizes
    };
    if (x->total) SDL_qsort(x->entries,(size_t)x->total,sizeof(Entry),orders[x->sort]);
}

Entry visible_entry(const Explorer *x,int index) {
    return x->entries[x->visible[index]];
}

bool entry_chosen(const Explorer *x,int index) {
    if (x->entries[x->visible[index]].marked) return true;
    int from=x->range-1;
    return x->range && index>=SDL_min(from,x->selected) && index<=SDL_max(from,x->selected);
}

int chosen_count(const Explorer *x) {
    int n=0;
    for (int i=0;i<x->count;i++) n+=entry_chosen(x,i);
    return n;
}

// Turn the range into ordinary marks, which survive sorting and filtering.
void commit_range(Explorer *x) {
    for (int i=0;x->range && i<x->count;i++)
        if (entry_chosen(x,i)) x->entries[x->visible[i]].marked=true;
    x->range=0;
}

void clear_marks(Explorer *x) {
    for (int i=0;i<x->total;i++) x->entries[i].marked=false;
    x->range=0;
}

void filter_entries(Explorer *x,const char *query) {
    commit_range(x);
    int selected=x->count ? x->visible[x->selected] : -1;
    x->top=x->selected=x->count=0;
    for (int i=0;i<x->total;i++) {
        if (*query && !SDL_strcasestr(x->entries[i].name,query)) continue;
        if (x->hide_dots && x->entries[i].name[0]=='.') continue;
        if (i==selected) x->selected=x->count;
        x->visible[x->count++]=i;
    }
}

void select_name(Explorer *x,const char *name) {
    for (int i=0;i<x->count;i++)
        if (!strcmp(visible_entry(x,i).name,name)) { x->selected=i; return; }
}

#ifdef _WIN32
static wchar_t *wide_path(const char *path) {
    return (wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",path,SDL_strlen(path)+1);
}
#endif

// Relative directories need a full path, otherwise "parent" has nowhere to go.
char *absolute_path(const char *path) {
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

// Keep the path of an open document independent of later directory changes.
char *document_path(const char *path) {
#ifdef _WIN32
    return absolute_path(path);
#else
    if (*path=='/') return SDL_strdup(path);
    char *dir=SDL_GetCurrentDirectory(), *full=NULL;
    if (dir) SDL_asprintf(&full,"%s%s",dir,path);
    SDL_free(dir);
    return full;
#endif
}

bool set_working_directory(const char *path) {
#ifdef _WIN32
    wchar_t *wide=(wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",path,strlen(path)+1);
    if (!wide) return false;
    int result=_wchdir(wide);
    int why=errno;
    SDL_free(wide);
#else
    int result=chdir(path);
    int why=errno;
#endif
    return result==0 || SDL_SetError("%s",strerror(why));
}

// Opening the folder already shown refreshes it and keeps the selection.
bool browse(Explorer *x,const char *path) {
    Explorer next={.sort=x->sort,.hide_dots=x->hide_dots};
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
    if (!next.dir || !list_directory(&next,next.dir)) {
        clear_explorer(&next);
        return false;
    }
    if (next.total) {
        next.visible=SDL_malloc(sizeof *next.visible*next.total);
        if (!next.visible) { clear_explorer(&next); return false; }
        order_entries(&next);
    }
    bool refresh=x->dir && !strcmp(x->dir,next.dir);
    if (refresh) {
        SDL_strlcpy(next.filter,x->filter,sizeof next.filter);
        commit_range(x);
        for (int i=0;i<x->total;i++) {
            if (!x->entries[i].marked) continue;
            for (int j=0;j<next.total;j++)
                if (!strcmp(x->entries[i].name,next.entries[j].name)) { next.entries[j].marked=true; break; }
        }
    }
    filter_entries(&next,next.filter);
    if (refresh && x->count) {
        next.top=x->top;
        next.selected=SDL_clamp(x->selected,0,SDL_max(0,next.count-1));
        select_name(&next,visible_entry(x,x->selected).name);
    }
    clear_explorer(x);
    *x=next;
    return true;
}

void sort_entries(Explorer *x) {
    commit_range(x);
    // Entries move, so the selection is found again by name.
    char *selected=x->count ? SDL_strdup(visible_entry(x,x->selected).name) : NULL;
    order_entries(x);
    filter_entries(x,x->filter);
    if (selected) select_name(x,selected);
    SDL_free(selected);
}

static void select_index(Explorer *x,int index) {
    x->selected=SDL_clamp(index,0,SDL_max(0,x->count-1));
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
    case SORT_DIR:
        x->sort=(x->sort+1)%SORT_COUNT;
        sort_entries(x);
        break;
    case TOGGLE_HIDDEN:
        x->hide_dots=!x->hide_dots;
        filter_entries(x,x->filter);
        break;
    case REFRESH_DIR: browse(x,x->dir); break;
    case SELECT_CHAR:
        if (x->range) commit_range(x);
        else if (x->count) x->range=x->selected+1;
        break;
    case EXTEND_UP: case EXTEND_DOWN:
        if (!x->range && x->count) x->range=x->selected+1;
        select_index(x,x->selected+(cmd==EXTEND_DOWN ? times : -times));
        break;
    case MARK_ENTRY:
        commit_range(x);
        while (times-->0 && x->count) {
            Entry *item=&x->entries[x->visible[x->selected]];
            item->marked=!item->marked;
            if (x->selected==x->count-1) break;
            x->selected++;
        }
        break;
    case MARK_ALL:
        commit_range(x);
        for (int i=0;i<x->count;i++) x->entries[x->visible[i]].marked=true;
        break;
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

static const char *suffix_below(const char *folder,const char *path) {
    size_t n=strlen(folder);
#ifdef _WIN32
    bool inside=!SDL_strncasecmp(folder,path,n) && (path[n]=='/' || path[n]=='\\');
#else
    bool inside=!strncmp(folder,path,n) && path[n]=='/';
#endif
    return inside ? path+n : NULL;
}

// Return the part of path below folder, such as "/sub/file.c", or NULL if it lies elsewhere.
char *path_below(const char *folder,const char *path) {
    if (!folder || !path) return NULL;
    const char *suffix=suffix_below(folder,path);
    if (suffix) return SDL_strdup(suffix);
#ifdef _WIN32
    char *outer=absolute_path(folder), *inner=absolute_path(path);
#else
    char *outer=entry_path(folder), *inner=entry_path(path);
#endif
    suffix=outer && inner ? suffix_below(outer,inner) : NULL;
    char *result=suffix ? SDL_strdup(suffix) : NULL;
#ifdef _WIN32
    SDL_free(outer);
    SDL_free(inner);
#else
    free(outer);
    free(inner);
#endif
    return result;
}

#ifdef _WIN32
static bool windows_error(DWORD code) {
    if (code==ERROR_ALREADY_EXISTS || code==ERROR_FILE_EXISTS)
        return SDL_SetError("That name is already in use.");
    if (code==ERROR_SHARING_VIOLATION)
        return SDL_SetError("Another program is using this file or folder.");
    if (code==ERROR_ACCESS_DENIED) return SDL_SetError("Access denied.");
    return SDL_SetError("File operation failed (Windows error %" PRIu32 ").",(u32)code);
}
#else
static bool posix_error(void) {
    if (errno==EEXIST) return SDL_SetError("That name is already in use.");
    return SDL_SetError("%s",strerror(errno));
}
#endif

// Never overwrites. Sets elsewhere when the destination is on another drive.
static bool move_path(const char *from,const char *to,bool *elsewhere) {
    *elsewhere=false;
#ifdef _WIN32
    wchar_t *source=wide_path(from), *dest=wide_path(to);
    bool ok=source && dest && MoveFileExW(source,dest,0);
    DWORD code=GetLastError();
    SDL_free(source);
    SDL_free(dest);
    if (ok) return true;
    *elsewhere=code==ERROR_NOT_SAME_DEVICE;
    return windows_error(code);
#else
#if defined(__linux__)
    int result=renameat2(AT_FDCWD,from,AT_FDCWD,to,RENAME_NOREPLACE);
#elif defined(__APPLE__)
    int result=renamex_np(from,to,RENAME_EXCL);
#else
    int result=-1;
    errno=ENOTSUP;
#endif
    if (!result) return true;
    *elsewhere=errno==EXDEV;
    return posix_error();
#endif
}

bool change_entry(FileAction action,const char *oldpath,const char *path) {
    bool elsewhere;
    if (action==ENTRY_FILE_RENAME) return move_path(oldpath,path,&elsewhere);
#ifdef _WIN32
    wchar_t *dest=wide_path(path);
    if (!dest) return false;
    bool ok=false;
    if (action==ENTRY_FILE_CREATE) {
        HANDLE file=CreateFileW(dest,GENERIC_WRITE,0,NULL,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,NULL);
        if (file!=INVALID_HANDLE_VALUE) ok=CloseHandle(file)!=0;
    } else if (action==ENTRY_FOLDER_CREATE) ok=CreateDirectoryW(dest,NULL)!=0;
    else if (action==ENTRY_FILE_DELETE) ok=DeleteFileW(dest)!=0;
    DWORD code=GetLastError();
    SDL_free(dest);
    if (!ok) return windows_error(code);
#else
    int result=-1;
    if (action==ENTRY_FILE_CREATE) {
        int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
        if (fd>=0) result=close(fd);
    } else if (action==ENTRY_FOLDER_CREATE) result=mkdir(path,0777);
    else if (action==ENTRY_FILE_DELETE) result=unlink(path);
    if (result<0) return posix_error();
#endif
    return true;
}

// Write through a temporary file renamed over the old one, so a failure never leaves half a file.
// On Linux and macOS the new file keeps the old one's permissions.
bool write_file(const char *path,const void *bytes,size_t length) {
    char *temp=NULL;
    if (SDL_asprintf(&temp,"%s.ge-%" PRIu64 ".tmp",path,(u64)SDL_GetTicksNS())<0)
        return SDL_SetError("Out of memory.");
    bool written=SDL_SaveFile(temp,bytes,length);
#ifndef _WIN32
    struct stat info;
    if (written && stat(path,&info)==0 && chmod(temp,info.st_mode & 0777)!=0) {
        SDL_SetError("%s",strerror(errno));
        written=false;
    }
#endif
    bool ok=written && SDL_RenamePath(temp,path);
    if (!ok) {
        char why[256];
        SDL_strlcpy(why,SDL_GetError(),sizeof why);
        SDL_RemovePath(temp);
        SDL_SetError("%s",why);
    }
    SDL_free(temp);
    return ok;
}

const char *base_name(const char *path) {
    const char *name=path;
    for (const char *p=path;*p;p++)
        if ((*p=='/' || *p=='\\') && p[1]) name=p+1;
    return name;
}

typedef enum { NODE_NONE, NODE_FILE, NODE_FOLDER, NODE_LINK, NODE_OTHER } Node;

// Links are reported as links, never as what they point to.
static Node node_kind(const char *path) {
#ifdef _WIN32
    wchar_t *wide=wide_path(path);
    if (!wide) return NODE_NONE;
    DWORD attrs=GetFileAttributesW(wide);
    Node kind=attrs==INVALID_FILE_ATTRIBUTES ? NODE_NONE :
              attrs & FILE_ATTRIBUTE_DIRECTORY ? NODE_FOLDER : NODE_FILE;
    // Cloud files are reparse points too, but only links stand in for another name.
    if (kind && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
        WIN32_FIND_DATAW found;
        HANDLE search=FindFirstFileW(wide,&found);
        if (search!=INVALID_HANDLE_VALUE) {
            if (IsReparseTagNameSurrogate(found.dwReserved0)) kind=NODE_LINK;
            FindClose(search);
        }
    }
    SDL_free(wide);
    return kind;
#else
    struct stat info;
    if (lstat(path,&info)) return NODE_NONE;
    return S_ISLNK(info.st_mode) ? NODE_LINK : S_ISDIR(info.st_mode) ? NODE_FOLDER :
           S_ISREG(info.st_mode) ? NODE_FILE : NODE_OTHER;
#endif
}

bool path_exists(const char *path) { return node_kind(path)!=NODE_NONE; }

static bool remove_folder(const char *path) {
#ifdef _WIN32
    wchar_t *wide=wide_path(path);
    if (!wide) return false;
    SetFileAttributesW(wide,FILE_ATTRIBUTE_NORMAL);
    bool ok=RemoveDirectoryW(wide)!=0;
    DWORD code=GetLastError();
    SDL_free(wide);
    return ok || windows_error(code);
#else
    return !rmdir(path) || posix_error();
#endif
}

static bool remove_file(const char *path) {
#ifdef _WIN32
    wchar_t *wide=wide_path(path);
    if (!wide) return false;
    DWORD attrs=GetFileAttributesW(wide);
    if (attrs & FILE_ATTRIBUTE_READONLY) SetFileAttributesW(wide,attrs & ~(DWORD)FILE_ATTRIBUTE_READONLY);
    SDL_free(wide);
    if (attrs!=INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY)) return remove_folder(path);
#endif
    return change_entry(ENTRY_FILE_DELETE,NULL,path);
}

static bool cancelled(FileJob *job) {
    if (!job || !SDL_GetAtomicInt(&job->cancel)) return false;
    SDL_SetError("Cancelled.");
    return true;
}

// Pass a NULL job to finish regardless of cancellation.
static bool remove_tree(FileJob *job,const char *path) {
    if (cancelled(job)) return false;
    if (node_kind(path)!=NODE_FOLDER) {
        if (!remove_file(path)) return false;
        if (job) SDL_AddAtomicInt(&job->progress,1);
        return true;
    }
    // List first: deleting while a folder is being read can skip entries.
    Explorer list={0};
    bool ok=list_directory(&list,path);
    for (int i=0;ok && i<list.total;i++) {
        char *child=NULL;
        ok=SDL_asprintf(&child,"%s/%s",path,list.entries[i].name)>=0 && remove_tree(job,child);
        SDL_free(child);
    }
    clear_explorer(&list);
    return ok && remove_folder(path);
}

// The destination must not exist. A failed copy leaves nothing behind.
static bool copy_tree(FileJob *job,const char *from,const char *to) {
    if (cancelled(job)) return false;
    Node kind=node_kind(from);
    bool ok=true;
    if (kind==NODE_NONE) return SDL_SetError("%s no longer exists.",base_name(from));
    if (kind==NODE_OTHER) return SDL_SetError("%s is not a regular file.",base_name(from));
#ifdef _WIN32
    if (kind==NODE_LINK) return SDL_SetError("%s is a link, which cannot be copied.",base_name(from));
#else
    if (kind==NODE_LINK) {
        char target[4096];
        ssize_t n=readlink(from,target,sizeof target-1);
        if (n<0) return posix_error();
        target[n]=0;
        return !symlink(target,to) || posix_error();
    }
#endif
    if (kind==NODE_FOLDER) {
        if (!change_entry(ENTRY_FOLDER_CREATE,NULL,to)) return false;
        Explorer list={0};
        ok=list_directory(&list,from);
        for (int i=0;ok && i<list.total;i++) {
            char *source=NULL, *dest=NULL;
            ok=SDL_asprintf(&source,"%s/%s",from,list.entries[i].name)>=0 &&
               SDL_asprintf(&dest,"%s/%s",to,list.entries[i].name)>=0 && copy_tree(job,source,dest);
            SDL_free(source);
            SDL_free(dest);
        }
        clear_explorer(&list);
    } else {
        ok=SDL_CopyFile(from,to);
        SDL_AddAtomicInt(&job->progress,1);
    }
#ifndef _WIN32
    struct stat info;
    if (ok && !stat(from,&info)) chmod(to,info.st_mode & 0777);
#endif
    if (ok) return true;
    char why[512];
    SDL_strlcpy(why,SDL_GetError(),sizeof why);
    if (path_exists(to)) remove_tree(NULL,to);
    return SDL_SetError("%s",why);
}

// "notes.txt" becomes "notes (2).txt". Folders keep dots in their names.
static char *free_name(const char *dir,const char *name,bool folder) {
    const char *dot=folder ? NULL : strrchr(name,'.');
    int stem=dot && dot!=name ? (int)(dot-name) : (int)strlen(name);
    for (int i=2;i<10000;i++) {
        char *path=NULL;
        if (SDL_asprintf(&path,"%s%.*s (%d)%s",dir,stem,name,i,name+stem)<0) return NULL;
        if (!path_exists(path)) return path;
        SDL_free(path);
    }
    SDL_SetError("No free name for %s.",name);
    return NULL;
}

static bool transfer(FileJob *job,int index) {
    const char *from=job->files->paths[index], *name=base_name(from);
    Node kind=node_kind(from);
    size_t length=strlen(name);
    if (!length || name[length-1]=='/' || name[length-1]=='\\')
        return SDL_SetError("A whole drive cannot be copied or moved.");
    if (kind==NODE_NONE) return SDL_SetError("%s no longer exists.",name);
    if (kind==NODE_FOLDER) {
        char *below=path_below(from,job->dir);
        SDL_free(below);
        if (below) return SDL_SetError("%s cannot go inside itself.",name);
    }
    char *to=NULL;
    if (SDL_asprintf(&to,"%s%s",job->dir,name)<0) return false;
    bool same=same_path(from,to), ok=false, replacing=false;
    if (same && job->kind==JOB_MOVE) { SDL_free(to); return true; }
    if (path_exists(to)) {
        replacing=job->replace && !same && kind==NODE_FILE && node_kind(to)==NODE_FILE;
        // Two sources can share a name. The second must not replace the first.
        for (int i=0;i<index;i++) if (same_path(job->results[i],to)) replacing=false;
        if (!replacing) {
            SDL_free(to);
            to=free_name(job->dir,name,kind==NODE_FOLDER);
            if (!to) return false;
        }
    }
    if (replacing) {
        // Finish the new file before the old one is replaced.
        char *temp=NULL;
        bool renamed=job->kind==JOB_MOVE && SDL_RenamePath(from,to);
        ok=renamed || (SDL_asprintf(&temp,"%s.ge-%" PRIu64 ".tmp",job->dir,(u64)SDL_GetTicksNS())>=0 &&
                       copy_tree(job,from,temp));
        if (ok && !renamed && !SDL_RenamePath(temp,to)) {
            char why[512];
            SDL_strlcpy(why,SDL_GetError(),sizeof why);
            remove_file(temp);
            ok=SDL_SetError("%s",why);
        }
        SDL_free(temp);
        if (ok && !renamed && job->kind==JOB_MOVE) ok=remove_file(from);
    } else if (job->kind==JOB_MOVE) {
        bool elsewhere;
        ok=move_path(from,to,&elsewhere);
        if (ok) SDL_AddAtomicInt(&job->progress,1);
        else if (elsewhere) ok=copy_tree(job,from,to) && remove_tree(NULL,from);
    } else ok=copy_tree(job,from,to);
    if (!ok) { SDL_free(to); return false; }
    job->results[index]=to;
    return true;
}

#ifdef _WIN32
// The Shell wants full paths with backslashes, each ended by a NUL and the list by another.
static wchar_t *path_list(const FileList *files,size_t *chars) {
    wchar_t *list=NULL;
    size_t used=0;
    for (int i=0;i<files->count;i++) {
        wchar_t *wide=wide_path(files->paths[i]);
        wchar_t *full=wide ? _wfullpath(NULL,wide,0) : NULL;
        SDL_free(wide);
        size_t n=full ? wcslen(full)+1 : 0;
        wchar_t *grown=n ? SDL_realloc(list,(used+n+1)*sizeof *list) : NULL;
        if (!grown) { free(full); SDL_free(list); return NULL; }
        list=grown;
        memcpy(list+used,full,n*sizeof *list);
        used+=n;
        list[used]=0;
        free(full);
    }
    *chars=used+1;
    return list;
}

static bool recycle(const FileList *files) {
    size_t chars;
    wchar_t *list=path_list(files,&chars);
    if (!list) return SDL_SetError("Out of memory.");
    SHFILEOPSTRUCTW op={.wFunc=FO_DELETE,.pFrom=list,
        .fFlags=FOF_ALLOWUNDO|FOF_NOCONFIRMATION|FOF_SILENT|FOF_NOERRORUI|FOF_WANTNUKEWARNING};
    int code=SHFileOperationW(&op);
    SDL_free(list);
    if (op.fAnyOperationsAborted) return SDL_SetError("Not everything was deleted.");
    return !code || SDL_SetError("Could not move to the Recycle Bin (Windows error %d).",code);
}
#endif

int SDLCALL run_file_job(void *data) {
    FileJob *job=data;
    const FileList *files=job->files;
    bool ok=true;
#ifdef _WIN32
    if (job->kind==JOB_DELETE) ok=recycle(files);
#endif
    for (int i=0;i<files->count;i++) {
        if (job->kind==JOB_DELETE) {
#ifndef _WIN32
            ok=ok && remove_tree(job,files->paths[i]);
#endif
            if (!path_exists(files->paths[i])) job->results[i]=SDL_strdup("");
        } else if (!cancelled(job) && transfer(job,i)) continue;
        else ok=false;
        // Report the first problem, then carry on with the other files.
        if (!ok && !*job->error) SDL_strlcpy(job->error,SDL_GetError(),sizeof job->error);
    }
    SDL_SetAtomicInt(&job->done,1);
    return 0;
}

static bool add_file(FileList *files,char *path) {
    char **grown=path ? SDL_realloc(files->paths,(files->count+1)*sizeof *grown) : NULL;
    if (!grown) { SDL_free(path); return false; }
    files->paths=grown;
    files->paths[files->count++]=path;
    return true;
}

void free_files(FileList *files) {
    for (int i=0;i<files->count;i++) SDL_free(files->paths[i]);
    SDL_free(files->paths);
    *files=(FileList){0};
}

// The selection, or the current entry when nothing is selected.
bool chosen_files(const Explorer *x,FileList *out) {
    *out=(FileList){0};
    bool any=chosen_count(x)>0;
    for (int i=0;i<x->count;i++) {
        if (any ? !entry_chosen(x,i) : i!=x->selected) continue;
        char *path=NULL;
        SDL_asprintf(&path,"%s%s",x->dir,visible_entry(x,i).name);
        if (!add_file(out,path)) { free_files(out); return false; }
    }
    return out->count>0;
}

#ifdef _WIN32
bool files_to_os(const FileList *files) {
    size_t chars;
    wchar_t *list=path_list(files,&chars);
    if (!list) return SDL_SetError("Out of memory.");
    HGLOBAL drop=GlobalAlloc(GHND,sizeof(DROPFILES)+chars*sizeof *list);
    HGLOBAL effect=GlobalAlloc(GHND,sizeof(DWORD));
    bool ok=drop && effect;
    if (ok) {
        DROPFILES *head=GlobalLock(drop);
        head->pFiles=sizeof *head;
        head->fWide=TRUE;
        memcpy(head+1,list,chars*sizeof *list);
        GlobalUnlock(drop);
        *(DWORD *)GlobalLock(effect)=files->cut ? 2 : 1; // DROPEFFECT_MOVE or DROPEFFECT_COPY
        GlobalUnlock(effect);
        ok=OpenClipboard(GetActiveWindow())!=0;
    }
    SDL_free(list);
    if (ok) {
        EmptyClipboard();
        // The clipboard owns each block once it accepts it.
        if (SetClipboardData(CF_HDROP,drop)) drop=NULL;
        else ok=false;
        if (SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"),effect)) effect=NULL;
        CloseClipboard();
    }
    if (drop) GlobalFree(drop);
    if (effect) GlobalFree(effect);
    return ok || SDL_SetError("Could not use the clipboard.");
}

bool files_from_os(FileList *out) {
    *out=(FileList){0};
    if (!OpenClipboard(GetActiveWindow())) return SDL_SetError("Could not use the clipboard.");
    HDROP drop=GetClipboardData(CF_HDROP);
    UINT count=drop ? DragQueryFileW(drop,0xffffffff,NULL,0) : 0;
    bool ok=true;
    for (UINT i=0;ok && i<count;i++) {
        size_t n=DragQueryFileW(drop,i,NULL,0)+1;
        wchar_t *wide=SDL_malloc(n*sizeof *wide);
        ok=wide && DragQueryFileW(drop,i,wide,(UINT)n) &&
           add_file(out,SDL_iconv_string("UTF-8","UTF-16LE",(const char *)wide,n*sizeof *wide));
        SDL_free(wide);
    }
    HANDLE data=GetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"));
    DWORD *effect=data ? GlobalLock(data) : NULL;
    if (effect) {
        out->cut=(*effect & 3)==2;
        GlobalUnlock(data);
    }
    CloseClipboard();
    if (!ok) free_files(out);
    return out->count || SDL_SetError("No files on the clipboard.");
}

void clear_os_files(void) {
    if (!OpenClipboard(GetActiveWindow())) return;
    EmptyClipboard();
    CloseClipboard();
}
#else
static const char *const file_types[]={"x-special/gnome-copied-files","text/uri-list"};
typedef struct { char *text[2]; } Offer;

static const void *SDLCALL offer_files(void *data,const char *type,size_t *size) {
    Offer *offer=data;
    const char *text=type ? offer->text[strcmp(type,file_types[0])!=0] : NULL;
    *size=text ? strlen(text) : 0;
    return text;
}

static void SDLCALL drop_offer(void *data) {
    Offer *offer=data;
    SDL_free(offer->text[0]);
    SDL_free(offer->text[1]);
    SDL_free(offer);
}

bool files_to_os(const FileList *files) {
    Offer *offer=SDL_calloc(1,sizeof *offer);
    size_t capacity=16;
    for (int i=0;i<files->count;i++) capacity+=3*strlen(files->paths[i])+16;
    if (!offer || !(offer->text[0]=SDL_malloc(capacity)) || !(offer->text[1]=SDL_malloc(capacity))) {
        if (offer) drop_offer(offer);
        return false;
    }
    char *gnome=offer->text[0]+SDL_snprintf(offer->text[0],capacity,files->cut ? "cut" : "copy");
    char *list=offer->text[1];
    for (int i=0;i<files->count;i++) {
        char *start=list;
        list+=sprintf(list,"file://");
        for (const unsigned char *p=(const unsigned char *)files->paths[i];*p;p++)
            list+=sprintf(list,SDL_isalnum(*p) || strchr("/-_.~",*p) ? "%c" : "%%%02X",*p);
        gnome+=sprintf(gnome,"\n%s",start);
        list+=sprintf(list,"\r\n");
    }
    return SDL_SetClipboardData(offer_files,drop_offer,offer,(const char **)file_types,2);
}

bool files_from_os(FileList *out) {
    *out=(FileList){0};
    size_t size;
    char *text=SDL_GetClipboardData(file_types[0],&size);
    if (!text) text=SDL_GetClipboardData(file_types[1],&size);
    char *rest=NULL;
    for (char *line=text ? SDL_strtok_r(text,"\r\n",&rest) : NULL;line;line=SDL_strtok_r(NULL,"\r\n",&rest)) {
        if (!strcmp(line,"cut")) out->cut=true;
        if (strncmp(line,"file://",7)) continue;
        char *from=strchr(line+7,'/'), *to=from;
        if (!from) continue;
        char *path=from;
        while (*from) {
            char hex[3]={from[0]=='%' ? from[1] : 0,0,0};
            if (hex[0]) hex[1]=from[2];
            if (SDL_isxdigit((unsigned char)hex[0]) && SDL_isxdigit((unsigned char)hex[1])) {
                *to++=(char)strtol(hex,NULL,16);
                from+=3;
            } else *to++=*from++;
        }
        *to=0;
        if (to>path+1 && to[-1]=='/') to[-1]=0;
        if (!add_file(out,SDL_strdup(path))) break;
    }
    SDL_free(text);
    return out->count || SDL_SetError("No files on the clipboard.");
}

void clear_os_files(void) { SDL_ClearClipboardData(); }
#endif

// Start another ge, which asks for a folder before opening.
bool start_new_window(void) {
    char *exe=NULL;
#ifdef _WIN32
    wchar_t path[32768];
    DWORD n=GetModuleFileNameW(NULL,path,32768);
    if (n && n<32768) exe=SDL_iconv_string("UTF-8","UTF-16LE",(const char *)path,(n+1)*sizeof *path);
#else
    char *found=realpath("/proc/self/exe",NULL);
    if (found) exe=SDL_strdup(found);
    free(found);
#endif
    if (!exe) return SDL_SetError("Could not locate the running ge executable.");
    const char *args[]={exe,"--pick",NULL};
    SDL_Process *process=SDL_CreateProcess(args,false);
    SDL_free(exe);
    // Letting go of the handle leaves the new window running.
    if (process) SDL_DestroyProcess(process);
    return process!=NULL;
}

// Windows 11 rounds the corners of a window that asks. Earlier versions have no such option.
void round_corners(SDL_Window *window) {
#ifdef _WIN32
    HWND hwnd=SDL_GetPointerProperty(SDL_GetWindowProperties(window),SDL_PROP_WINDOW_WIN32_HWND_POINTER,NULL);
    HMODULE dwm=LoadLibraryW(L"dwmapi.dll");
    typedef HRESULT (WINAPI *SetAttribute)(HWND,DWORD,LPCVOID,DWORD);
    SetAttribute set=dwm ? (SetAttribute)(void (*)(void))GetProcAddress(dwm,"DwmSetWindowAttribute") : NULL;
    DWORD round=2;   // DWMWCP_ROUND
    if (hwnd && set) set(hwnd,33,&round,sizeof round);   // 33 is DWMWA_WINDOW_CORNER_PREFERENCE
    if (dwm) FreeLibrary(dwm);
#else
    (void)window;
#endif
}
