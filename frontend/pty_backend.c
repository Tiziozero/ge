#ifdef _WIN32
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000006
#endif
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#include <windows.h>
#include "pty_backend.h"
#include "../engine/types.h"

struct Pty {
    HPCON console;
    HANDLE input, output, process;
    SDL_Thread *reader, *writer;
    SDL_Semaphore *ready;
    char pending[4096];
    size_t pending_bytes;
    SDL_Mutex *lock;
    char *buffer;
    size_t used, capacity;
    bool stopping, finished;
};

// Keep draining while ConPTY resizes or closes, both of which can wait for output.
static int SDLCALL drain(void *arg) {
    Pty *p=arg;
    char bytes[8192];
    DWORD n;
    while (ReadFile(p->output,bytes,sizeof bytes,&n,NULL) && n) {
        SDL_LockMutex(p->lock);
        if (!p->stopping) {
            if (p->used+n>p->capacity) {
                size_t cap=2*(p->used+n);
                char *next=SDL_realloc(p->buffer,cap);
                if (next) { p->buffer=next; p->capacity=cap; }
            }
            if (p->used+n<=p->capacity) {
                SDL_memcpy(p->buffer+p->used,bytes,n);
                p->used+=n;
            }
        }
        SDL_UnlockMutex(p->lock);
    }
    SDL_LockMutex(p->lock);
    p->finished=true;
    SDL_UnlockMutex(p->lock);
    return 0;
}

// A shell can stop consuming input. Keep blocking pipe writes off the UI thread.
static int SDLCALL write_input(void *arg) {
    Pty *p=arg;
    for (;;) {
        SDL_WaitSemaphore(p->ready);
        SDL_LockMutex(p->lock);
        bool stop=p->stopping;
        DWORD length=(DWORD)p->pending_bytes;
        SDL_UnlockMutex(p->lock);
        if (stop) return 0;
        DWORD offset=0;
        while (offset<length) {
            DWORD n=0;
            if (!WriteFile(p->input,p->pending+offset,length-offset,&n,NULL) || !n) return 1;
            offset+=n;
        }
        SDL_LockMutex(p->lock);
        p->pending_bytes=0;
        SDL_UnlockMutex(p->lock);
    }
}

void pty_close(Pty *p) {
    if (!p) return;
    if (p->reader) {
        SDL_LockMutex(p->lock);
        p->stopping=true;
        SDL_UnlockMutex(p->lock);
    }
    if (p->writer) SDL_SignalSemaphore(p->ready);
    if (p->console) ClosePseudoConsole(p->console);
    if (p->writer) SDL_WaitThread(p->writer,NULL);
    if (p->ready) SDL_DestroySemaphore(p->ready);
    if (p->input) CloseHandle(p->input);
    if (p->reader) SDL_WaitThread(p->reader,NULL);
    if (p->output) CloseHandle(p->output);
    if (p->process) CloseHandle(p->process);
    if (p->lock) SDL_DestroyMutex(p->lock);
    SDL_free(p->buffer);
    SDL_free(p);
}

Pty *pty_open(int cols,int rows,const char *dir) {
    Pty *p=SDL_calloc(1,sizeof *p);
    if (!p) return NULL;
    HANDLE in=NULL,out=NULL;
    STARTUPINFOEXW start={0};
    PROCESS_INFORMATION proc={0};
    SIZE_T size=0;
    bool initialized=false, ok=false;
    DWORD code=0;
    wchar_t *cwd=dir ? (wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",dir,SDL_strlen(dir)+1) : NULL;
    if (dir && !cwd) { SDL_free(p); return NULL; }
    wchar_t command[32768];
    DWORD len=GetEnvironmentVariableW(L"GE_SHELL",command,32768);
    if (len>=32768) { code=ERROR_BUFFER_OVERFLOW; goto cleanup; }
    if (!len) {
        wchar_t system[MAX_PATH];
        UINT n=GetSystemDirectoryW(system,MAX_PATH);
        if (!n || n>=MAX_PATH) goto cleanup;
        swprintf(command,32768,L"\"%ls\\WindowsPowerShell\\v1.0\\powershell.exe\" -NoLogo",system);
    }
    if (!CreatePipe(&in,&p->input,NULL,0) || !CreatePipe(&p->output,&out,NULL,0)) goto cleanup;
    HRESULT hr=CreatePseudoConsole((COORD){(SHORT)cols,(SHORT)rows},in,out,0,&p->console);
    if (FAILED(hr)) { code=(DWORD)hr; goto cleanup; }
    p->lock=SDL_CreateMutex();
    if (!p->lock) goto cleanup;
    p->reader=SDL_CreateThread(drain,"ge-conpty",p);
    if (!p->reader) goto cleanup;
    p->ready=SDL_CreateSemaphore(0);
    if (!p->ready) goto cleanup;
    p->writer=SDL_CreateThread(write_input,"ge-input",p);
    if (!p->writer) goto cleanup;
    start.StartupInfo.cb=sizeof start;
    // Empty standard handles make the shell use the pseudo console. Otherwise it copies ge's own,
    // which may point at nothing when ge was started by another program, and the shell quits at once.
    start.StartupInfo.dwFlags=STARTF_USESTDHANDLES;
    InitializeProcThreadAttributeList(NULL,1,0,&size);
    start.lpAttributeList=SDL_malloc(size);
    if (!start.lpAttributeList || !InitializeProcThreadAttributeList(start.lpAttributeList,1,0,&size)) goto cleanup;
    initialized=true;
    if (!UpdateProcThreadAttribute(start.lpAttributeList,0,PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                                   p->console,sizeof(HPCON),NULL,NULL)) goto cleanup;
    ok=CreateProcessW(NULL,command,NULL,NULL,FALSE,EXTENDED_STARTUPINFO_PRESENT,
                      NULL,cwd,&start.StartupInfo,&proc);
cleanup:
    if (!ok && !code) code=GetLastError();
    SDL_free(cwd);
    if (initialized) DeleteProcThreadAttributeList(start.lpAttributeList);
    SDL_free(start.lpAttributeList);
    if (in) CloseHandle(in);
    if (out) CloseHandle(out);
    if (!ok) {
        pty_close(p);
        SDL_SetError("ConPTY start failed (0x%" PRIx32 "). Check GE_SHELL.",(u32)code);
        return NULL;
    }
    CloseHandle(proc.hThread);
    p->process=proc.hProcess;
    return p;
}

void pty_resize(Pty *p,int cols,int rows) {
    ResizePseudoConsole(p->console,(COORD){(SHORT)cols,(SHORT)rows});
}

size_t pty_send(Pty *p,const char *bytes,size_t len) {
    size_t sent=0;
    SDL_LockMutex(p->lock);
    if (!p->pending_bytes) {
        sent=SDL_min(len,sizeof p->pending);
        SDL_memcpy(p->pending,bytes,sent);
        p->pending_bytes=sent;
    }
    SDL_UnlockMutex(p->lock);
    if (sent) SDL_SignalSemaphore(p->ready);
    return sent;
}

int pty_receive(Pty *p,char *bytes,int capacity) {
    SDL_LockMutex(p->lock);
    int count=(int)SDL_min(p->used,(size_t)capacity);
    if (count) {
        SDL_memcpy(bytes,p->buffer,count);
        p->used-=count;
        SDL_memmove(p->buffer,p->buffer+count,p->used);
    } else if (p->finished || WaitForSingleObject(p->process,0)==WAIT_OBJECT_0) count=-1;
    SDL_UnlockMutex(p->lock);
    return count;
}
#else
#define _DEFAULT_SOURCE
#include "pty_backend.h"
#include <fcntl.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __APPLE__
#include <util.h>
#else
#include <pty.h>
#endif

struct Pty { int fd; pid_t child; };

Pty *pty_open(int cols,int rows,const char *dir) {
    Pty *p=SDL_calloc(1,sizeof *p);
    if (!p) return NULL;
    struct winsize size={.ws_col=cols,.ws_row=rows};
    const char *shell=getenv("GE_SHELL");
    if (!shell || !*shell) shell=getenv("SHELL");
    if (!shell || !*shell) shell=access("/bin/bash",X_OK)==0 ? "/bin/bash" : "/bin/sh";
    int folder=dir ? open(dir,O_RDONLY|O_DIRECTORY|O_CLOEXEC) : -1;
    if (dir && folder<0) {
        SDL_SetError("Cannot open terminal folder: %s",strerror(errno));
        SDL_free(p);
        return NULL;
    }
    p->child=forkpty(&p->fd,NULL,NULL,&size);
    if (!p->child) {
        if (folder>=0) {
            if (fchdir(folder)<0) { perror("terminal folder"); _exit(126); }
            close(folder);
        }
        setenv("TERM","xterm-256color",1);
        execlp(shell,shell,"-i",(char *)NULL);
        perror(shell);
        _exit(127);
    }
    if (p->child<0) {
        SDL_SetError("forkpty failed: %s",strerror(errno));
        if (folder>=0) close(folder);
        SDL_free(p);
        return NULL;
    }
    if (folder>=0) close(folder);
    int flags=fcntl(p->fd,F_GETFL);
    if (flags<0 || fcntl(p->fd,F_SETFL,flags|O_NONBLOCK)<0 ||
        fcntl(p->fd,F_SETFD,FD_CLOEXEC)<0) {
        int why=errno;
        pty_close(p);
        SDL_SetError("Cannot configure terminal: %s",strerror(why));
        return NULL;
    }
    return p;
}

void pty_close(Pty *p) {
    if (!p) return;
    close(p->fd);
    if (waitpid(p->child,NULL,WNOHANG)==0) {
        kill(p->child,SIGKILL);
        while (waitpid(p->child,NULL,0)<0 && errno==EINTR) {}
    }
    SDL_free(p);
}

void pty_resize(Pty *p,int cols,int rows) {
    struct winsize size={.ws_col=cols,.ws_row=rows};
    ioctl(p->fd,TIOCSWINSZ,&size);
}

size_t pty_send(Pty *p,const char *data,size_t len) {
    ssize_t n=write(p->fd,data,len);
    return n>0 ? (size_t)n : 0;
}

int pty_receive(Pty *p,char *data,int capacity) {
    ssize_t n=read(p->fd,data,capacity);
    if (n<0 && (errno==EAGAIN || errno==EINTR)) return 0;
    return n>0 ? (int)n : -1;
}
#endif
