#include "shell.h"
#include "../engine/types.h"
#include <string.h>

static void append(Shell *s, const char *bytes, size_t n) {
    size_t limit=sizeof s->output-1;
    if (n>limit) { bytes+=n-limit; n=limit; }
    if (s->used+n>limit) {
        size_t drop=s->used+n-limit;
        memmove(s->output,s->output+drop,s->used-drop);
        s->used-=drop;
    }
    memcpy(s->output+s->used,bytes,n);
    s->used+=n;
    s->received+=n;
    s->output[s->used]=0;
}

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

// One-shot commands need redirected output but no console or terminal session.
void shell_start(Shell *s) {
    s->editing=false;
    if (!*s->command || s->process) return;
    s->visible=true;
    s->output[0]=0;
    s->used=0;
    s->status=-1;
    SECURITY_ATTRIBUTES security={sizeof security,NULL,TRUE};
    STARTUPINFOW start={0};
    PROCESS_INFORMATION proc={0};
    HANDLE read_end=NULL,write_end=NULL,input=INVALID_HANDLE_VALUE;
    wchar_t exe[MAX_PATH],command[8192],text[4096],dir[1024];
    UINT n=GetSystemDirectoryW(exe,MAX_PATH);
    if (!n || n+9>=MAX_PATH) goto finish;
    wcscat(exe,L"\\cmd.exe");
    if (!MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s->command,-1,text,4096) ||
        !MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s->dir,-1,dir,1024)) goto finish;
    swprintf(command,8192,L"cmd.exe /d /s /c \"%ls\"",text);
    if (!CreatePipe(&read_end,&write_end,&security,0)) goto finish;
    if (!SetHandleInformation(read_end,HANDLE_FLAG_INHERIT,0)) goto finish;
    input=CreateFileW(L"NUL",GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE,
                      &security,OPEN_EXISTING,0,NULL);
    if (input==INVALID_HANDLE_VALUE) goto finish;
    start.cb=sizeof start;
    start.dwFlags=STARTF_USESTDHANDLES;
    start.hStdInput=input;
    start.hStdOutput=start.hStdError=write_end;
    if (CreateProcessW(exe,command,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,
                       *dir ? dir : NULL,&start,&proc)) {
        CloseHandle(proc.hThread);
        s->process=proc.hProcess;
        s->pipe=read_end;
        read_end=NULL;
    }
finish:
    if (!s->process)
        SDL_snprintf(s->output,sizeof s->output,"Cannot start cmd.exe (%" PRIu32 ")",(u32)GetLastError());
    s->used=strlen(s->output);
    if (input!=INVALID_HANDLE_VALUE) CloseHandle(input);
    if (write_end) CloseHandle(write_end);
    if (read_end) CloseHandle(read_end);
}

void shell_destroy(Shell *s) {
    history_clear(&s->history);
    if (s->pipe) CloseHandle(s->pipe);
    if (s->process) CloseHandle(s->process);
    s->process=s->pipe=NULL;
}

void shell_poll(Shell *s) {
    char data[4096];
    for (int i=0;i<32;i++) {
        DWORD avail=0,n=0;
        bool exited=WaitForSingleObject(s->process,0)==WAIT_OBJECT_0;
        if (!PeekNamedPipe(s->pipe,NULL,0,NULL,&avail,NULL) || !avail) {
            if (exited) {
                DWORD status=0;
                GetExitCodeProcess(s->process,&status);
                s->status=(int)status;
                shell_destroy(s);
            }
            return;
        }
        if (!ReadFile(s->pipe,data,SDL_min(avail,sizeof data),&n,NULL) || !n) return;
        append(s,data,n);
    }
}
#else
void shell_start(Shell *s) {
    s->editing=false;
    if (!*s->command || s->process) return;
    const char *args[]={"/bin/sh","-c",s->command,NULL};
    SDL_PropertiesID props=SDL_CreateProperties();
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,args);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props,SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN,true);
    if (*s->dir) SDL_SetStringProperty(props,SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING,s->dir);
    s->used=0;
    s->output[0]=0;
    s->visible=true;
    s->process=SDL_CreateProcessWithProperties(props);
    if (!s->process) {
        s->status=-1;
        const char *message=SDL_GetError();
        append(s,message,strlen(message));
    }
    SDL_DestroyProperties(props);
}

void shell_poll(Shell *s) {
    SDL_IOStream *stream=SDL_GetProcessOutput(s->process);
    char buf[4096];
    for (int i=0; i<32; i++) {
        size_t n=SDL_ReadIO(stream,buf,sizeof buf);
        if (!n) {
            if (!SDL_WaitProcess(s->process,false,&s->status)) return;
            // Flush data written between the last read and process exit.
            while ((n=SDL_ReadIO(stream,buf,sizeof buf))) append(s,buf,n);
            SDL_DestroyProcess(s->process);
            s->process=NULL;
            return;
        }
        append(s,buf,n);
    }
}

void shell_destroy(Shell *s) {
    history_clear(&s->history);
    if (s->process) SDL_DestroyProcess(s->process);
    s->process=NULL;
}
#endif

// Add a command to the end, unless it repeats the last one, dropping the oldest when full.
static void add_entry(CommandHistory *h,const char *command) {
    if (!*command || strchr(command,'\n') || strchr(command,'\r')) return;
    if (h->count && !strcmp(h->entries[h->count-1],command)) return;
    char *copy=SDL_strdup(command);
    if (!copy) return;
    if (h->count==(int)SDL_arraysize(h->entries)) {
        SDL_free(h->entries[0]);
        memmove(h->entries,h->entries+1,(h->count-1)*sizeof *h->entries);
        h->count--;
    }
    h->entries[h->count++]=copy;
}

static void drop_entries(CommandHistory *h) {
    for (int i=0;i<h->count;i++) SDL_free(h->entries[i]);
    h->count=h->at=0;
}

// Replace the entries with the file's, one command a line, oldest first. A missing file is an
// empty history; one that is there but cannot be read leaves the entries as they are.
void history_load(CommandHistory *h) {
    if (!h->file) return;
    size_t length=0;
    char *text=SDL_LoadFile(h->file,&length);
    if (!text && SDL_GetPathInfo(h->file,NULL)) return;
    drop_entries(h);
    for (char *line=text;line && *line;) {
        char *end=line+strcspn(line,"\r\n");
        bool last=!*end;
        *end=0;
        add_entry(h,line);
        line=last ? end : end+1;
    }
    SDL_free(text);
    h->at=h->count;
}

// Written beside the file and then moved over it, so another window never reads half a file.
static void save_entries(const CommandHistory *h) {
    size_t length=0;
    for (int i=0;i<h->count;i++) length+=strlen(h->entries[i])+1;
    char *text=SDL_malloc(length+1), *temporary=NULL;
    if (!text || SDL_asprintf(&temporary,"%s.new",h->file)<0) { SDL_free(text); return; }
    char *at=text;
    for (int i=0;i<h->count;i++) {
        size_t n=strlen(h->entries[i]);
        memcpy(at,h->entries[i],n);
        at[n]='\n';
        at+=n+1;
    }
    if (SDL_SaveFile(temporary,text,length) && !SDL_RenamePath(temporary,h->file)) SDL_RemovePath(temporary);
    SDL_free(temporary);
    SDL_free(text);
}

void history_keep(CommandHistory *h,const char *name) {
    char *folder=SDL_GetPrefPath("","ge");
    SDL_free(h->file);
    h->file=NULL;
    if (folder && SDL_asprintf(&h->file,"%s%s",folder,name)<0) h->file=NULL;
    SDL_free(folder);
    history_load(h);
}

// Keep a command for Up to bring back. Other windows may have added to the file since it was
// read, so it is read again first and theirs are kept too.
void history_remember(CommandHistory *h,const char *command) {
    history_load(h);
    add_entry(h,command);
    if (h->file) save_entries(h);
    h->at=h->count;
}

// Down past the newest entry restores the text present before the first Up.
const char *history_recall(CommandHistory *h,const char *draft,bool back) {
    int at=h->at+(back ? -1 : 1);
    if (at<0 || at>h->count) return NULL;
    if (h->at==h->count) SDL_strlcpy(h->draft,draft,sizeof h->draft);
    h->at=at;
    return at==h->count ? h->draft : h->entries[at];
}

void history_clear(CommandHistory *h) {
    drop_entries(h);
    SDL_free(h->file);
    *h=(CommandHistory){0};
}

void shell_open(Shell *s) {
    s->editing=true;
    s->command[0]=0;
    s->cursor=s->anchor=0;
    s->history.at=s->history.count;
}

void shell_input(Shell *s, const char *token, Command cmd) {
    if (cmd==ESCAPE) { s->editing=false; return; }
    if (cmd==ACCEPT) {
        history_remember(&s->history,s->command);
        shell_start(s);
        return;
    }
    // Backspace in an empty prompt closes it.
    if (cmd==ERASE && !*s->command) { s->editing=false; return; }
    if (cmd==MOVE_UP || cmd==MOVE_DOWN) {
        const char *entry=history_recall(&s->history,s->command,cmd==MOVE_UP);
        if (entry) {
            SDL_strlcpy(s->command,entry,sizeof s->command);
            s->cursor=s->anchor=strlen(s->command);
        }
        return;
    }
    char *clip=NULL;
    if (cmd==PASTE) {
        if (!(clip=SDL_GetClipboardText())) return;
        clip[strcspn(clip,"\r\n")]=0;
        token=clip;
    }
    edit_line(s->command,sizeof s->command,&s->cursor,&s->anchor,token,token ? NONE : cmd);
    SDL_free(clip);
}
