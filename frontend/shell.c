#include "shell.h"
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
        SDL_snprintf(s->output,sizeof s->output,"Cannot start cmd.exe (%lu)",GetLastError());
    s->used=strlen(s->output);
    if (input!=INVALID_HANDLE_VALUE) CloseHandle(input);
    if (write_end) CloseHandle(write_end);
    if (read_end) CloseHandle(read_end);
}

void shell_destroy(Shell *s) {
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
    if (s->process) SDL_DestroyProcess(s->process);
    s->process=NULL;
}
#endif

void shell_input(Shell *s, const char *token, Command cmd) {
    size_t len=strlen(s->command);
    if (token) {
        if (strlen(token)<sizeof s->command-len) strcpy(s->command+len,token);
    } else if (cmd==ESCAPE) s->editing=false;
    else if (cmd==ACCEPT) shell_start(s);
    else if (cmd==ERASE) {
        if (!len) {
            s->editing=false;
            return;
        }
        do { len--; } while (len && (s->command[len]&0xc0)==0x80);
        s->command[len]=0;
    } else if (cmd==ERASE_WORD || cmd==ERASE_LINE) {
        s->command[cmd==ERASE_LINE ? 0 : word_edge(s->command,len,len,true)]=0;
    } else if (cmd==PASTE) {
        char *clip=SDL_GetClipboardText();
        if (clip) {
            clip[strcspn(clip,"\r\n")]=0;
            shell_input(s,clip,NONE);
            SDL_free(clip);
        }
    }
}
