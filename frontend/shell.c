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

void shell_start(Shell *s) {
    s->editing=false;
    if ((!s->persistent && !*s->command) || s->process) return;
#ifdef _WIN32
    const char *shell=SDL_getenv("COMSPEC");
    const char *args[]={shell ? shell : "cmd.exe","/d","/s","/c",s->command,NULL};
    const char *interactive[]={args[0],"/d","/q","/k",NULL};
#else
    const char *args[]={"/bin/sh","-c",s->command,NULL};
    const char *interactive[]={"/bin/sh","-s",NULL};
#endif
    SDL_PropertiesID props=SDL_CreateProperties();
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,s->persistent ? interactive : args);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,s->persistent ? SDL_PROCESS_STDIO_APP : SDL_PROCESS_STDIO_NULL);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,SDL_PROCESS_STDIO_APP);
    SDL_SetBooleanProperty(props,SDL_PROP_PROCESS_CREATE_STDERR_TO_STDOUT_BOOLEAN,true);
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

void terminal_open(Shell *s) {
    s->persistent=true;
    s->queued=s->sent=0;
    shell_start(s);
}

void shell_poll(Shell *s) {
    if (s->sent<s->queued) {
        SDL_IOStream *input=SDL_GetProcessInput(s->process);
        s->sent+=SDL_WriteIO(input,s->input+s->sent,s->queued-s->sent);
    }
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

void shell_input(Shell *s, const char *token, bool printable) {
    size_t len=strlen(s->command);
    if (printable) {
        if (strlen(token)<sizeof s->command-len) strcpy(s->command+len,token);
    } else if (!strcmp(token,"Escape")) s->editing=false;
    else if (!strcmp(token,"Return") && s->persistent) {
        if (!s->process) { terminal_open(s); return; }
        if (s->sent<s->queued) return;
        append(s,"> ",2);
        append(s,s->command,len);
        append(s,"\n",1);
#ifdef _WIN32
        const char *ending="\r\n";
#else
        const char *ending="\n";
#endif
        s->queued=(size_t)SDL_snprintf(s->input,sizeof s->input,"%s%s",s->command,ending);
        s->sent=0;
        s->command[0]=0;
    } else if (!strcmp(token,"Return")) shell_start(s);
    else if (!strcmp(token,"Backspace") && len) {
        do { len--; } while (len && (s->command[len]&0xc0)==0x80);
        s->command[len]=0;
    } else if (!strcmp(token,"Ctrl+v")) {
        char *clip=SDL_GetClipboardText();
        if (clip) {
            clip[strcspn(clip,"\r\n")]=0;
            shell_input(s,clip,true);
            SDL_free(clip);
        }
    }
}
