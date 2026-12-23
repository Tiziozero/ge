// The bridge uses HTTP/1.0 with a single JSON response per connection.
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET Socket;
#else
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <unistd.h>
#include <errno.h>
typedef int Socket;
#define INVALID_SOCKET (-1)
#define closesocket close
#endif
#include "chat.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

static bool timed_out(void) {
#ifdef _WIN32
    return WSAGetLastError()==WSAETIMEDOUT;
#else
    return errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR;
#endif
}

static char *request(Chat *c, Socket fd) {
    struct sockaddr_in addr={0};
    addr.sin_family=AF_INET;
    addr.sin_port=htons(8765);
    addr.sin_addr.s_addr=htonl(INADDR_LOOPBACK);
#ifdef _WIN32
    DWORD timeout=500;
#else
    struct timeval timeout={0,500000};
#endif
    if (setsockopt(fd,SOL_SOCKET,SO_RCVTIMEO,(const char *)&timeout,sizeof timeout) ||
        setsockopt(fd,SOL_SOCKET,SO_SNDTIMEO,(const char *)&timeout,sizeof timeout) ||
        connect(fd,(struct sockaddr *)&addr,sizeof addr)) return NULL;
    const char *route=c->op==CHAT_LOAD ? "GET /history" :
                      c->op==CHAT_CLEAR ? "POST /clear" : "POST /chat";
    const char *body=c->body ? c->body : "";
    char header[256];
    snprintf(header,sizeof header,"%s HTTP/1.0\r\nHost: 127.0.0.1:8765\r\n"
             "Content-Type: application/json\r\nContent-Length: %zu\r\n\r\n",route,strlen(body));
    const char *parts[]={header,body};
    for (int i=0;i<2;i++) {
        size_t left=strlen(parts[i]);
        while (left) {
            int n=send(fd,parts[i],(int)left,
#ifdef MSG_NOSIGNAL
                       MSG_NOSIGNAL
#else
                       0
#endif
            );
            if (n<=0 || SDL_GetAtomicInt(&c->stop)) return NULL;
            left-=n;
            parts[i]+=n;
        }
    }
    size_t cap=8192, used=0;
    char *buf=malloc(cap);
    Uint64 start=SDL_GetTicks();
    while (buf && !SDL_GetAtomicInt(&c->stop) && SDL_GetTicks()-start<210000) {
        if (used+1==cap) {
            if (cap>=64u*1024*1024) break;
            char *more=realloc(buf,cap*=2);
            if (!more) break;
            buf=more;
        }
        int n=recv(fd,buf+used,(int)(cap-used-1),0);
        if (n<0 && timed_out()) continue;
        if (n<0) break;
        if (!n) {
            buf[used]=0;
            char *data=strstr(buf,"\r\n\r\n");
            if (!data) break;
            memmove(buf,data+4,strlen(data+4)+1);
            return buf;
        }
        used+=n;
    }
    free(buf);
    return NULL;
}

static int SDLCALL worker(void *data) {
    Chat *c=data;
#ifdef _WIN32
    WSADATA wsa;
    if (WSAStartup(MAKEWORD(2,2),&wsa)) {
        SDL_SetAtomicInt(&c->done,1);
        return 1;
    }
#endif
    Socket fd=socket(AF_INET,SOCK_STREAM,0);
    if (fd!=INVALID_SOCKET) {
        c->response=request(c,fd);
        closesocket(fd);
    }
#ifdef _WIN32
    WSACleanup();
#endif
    SDL_SetAtomicInt(&c->done,1);
    return 0;
}

static void start(Chat *c,ChatOperation op) {
    if (c->thread) return;
    c->error[0]=0;
    c->op=op;
    if (op==CHAT_SEND) {
        cJSON *obj=cJSON_CreateObject();
        if (cJSON_AddStringToObject(obj,"message",c->draft.doc.bytes))
            c->body=cJSON_PrintUnformatted(obj);
        cJSON_Delete(obj);
        if (!c->body) { strcpy(c->error,"Cannot encode message"); return; }
    }
    SDL_SetAtomicInt(&c->done,0);
    c->thread=SDL_CreateThread(worker,"chat",c);
    if (!c->thread) {
        cJSON_free(c->body);
        c->body=NULL;
        strcpy(c->error,"Cannot start chat worker");
    }
}

static void submit(Chat *c) {
    if (c->thread) {
        if (c->op==CHAT_LOAD) c->submit_after_load=true;
        else strcpy(c->error,"Wait for the current request");
        return;
    }
    if (!strcmp(c->draft.doc.bytes,"/clear")) {
        start(c,CHAT_CLEAR);
        if (c->thread) replace(&c->draft,0,c->draft.doc.length,"");
    } else start(c,CHAT_SEND);
}

// Keep the returned text visible even if the follow-up history read fails.
static void display_message(Chat *c,const char *role,const char *text) {
    if (!c->messages) c->messages=cJSON_CreateArray();
    cJSON *row=cJSON_CreateObject();
    if (!cJSON_AddStringToObject(row,"role",role) ||
        !cJSON_AddStringToObject(row,"content",text) ||
        !cJSON_AddItemToArray(c->messages,row)) cJSON_Delete(row);
}

static void finish(Chat *c) {
    SDL_WaitThread(c->thread,NULL);
    c->thread=NULL;
    cJSON_free(c->body);
    c->body=NULL;
}

bool chat_poll(Chat *c) {
    if (!c->thread || !SDL_GetAtomicInt(&c->done)) return false;
    finish(c);
    cJSON *obj=c->response ? cJSON_Parse(c->response) : NULL;
    cJSON *error=cJSON_GetObjectItem(obj,"error");
    cJSON *reply=cJSON_GetObjectItem(obj,"reply");
    cJSON *rows=cJSON_GetObjectItem(obj,"history");
    if (!c->response) strcpy(c->error,"Offline - run chat/server.py");
    else if (cJSON_IsString(error)) SDL_strlcpy(c->error,error->valuestring,sizeof c->error);
    else if (c->op==CHAT_LOAD && cJSON_IsArray(rows)) {
        cJSON_Delete(c->messages);
        c->messages=cJSON_DetachItemViaPointer(obj,rows);
    } else if (c->op==CHAT_CLEAR && cJSON_IsTrue(cJSON_GetObjectItem(obj,"ok"))) {
        cJSON_Delete(c->messages);
        c->messages=NULL;
        c->scroll=0;
    } else if (c->op==CHAT_SEND && cJSON_IsString(reply)) {
        display_message(c,"user",c->draft.doc.bytes);
        display_message(c,"assistant",reply->valuestring);
        destroy_editor(&c->draft);
        init_editor(&c->draft,"",0);
        c->scroll=0;
    } else strcpy(c->error,"Unexpected server response");
    bool refresh=c->op==CHAT_SEND && !*c->error;
    free(c->response);
    c->response=NULL;
    cJSON_Delete(obj);
    // Refresh the display from the authoritative transcript after each turn.
    if (c->submit_after_load) {
        c->submit_after_load=false;
        submit(c);
    } else if (refresh) start(c,CHAT_LOAD);
    return true;
}

void chat_destroy(Chat *c) {
    SDL_SetAtomicInt(&c->stop,1);
    if (c->thread) finish(c);
    free(c->response);
    destroy_editor(&c->draft);
    cJSON_Delete(c->messages);
}

static bool sending(Chat *c) { return c->submit_after_load || (c->thread && c->op==CHAT_SEND); }

void chat_input(Chat *c,const char *text) {
    if (sending(c)) return;
    if (!c->draft.doc.bytes || !insert(&c->draft,text)) strcpy(c->error,"Cannot edit prompt");
}

void chat_focus(Chat *c,const char *selection,size_t length) {
    c->open=c->focused=true;
    if (!c->draft.doc.bytes && !init_editor(&c->draft,"",0)) return;
    bool same=length && c->draft.doc.length>=length &&
              !memcmp(c->draft.doc.bytes,selection,length);
    if (length && !same && !sending(c)) {
        char *s=SDL_strndup(selection,length);
        if (s) {
            c->draft.caret.cursor=c->draft.doc.length;
            if (c->draft.doc.length) chat_input(c,"\n");
            chat_input(c,s);
            if (*s && s[strlen(s)-1]!='\n') chat_input(c,"\n");
            SDL_free(s);
        }
    }
    start(c,CHAT_LOAD);
}

void chat_key(Chat *c,SDL_KeyboardEvent k) {
    bool ctrl=(k.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI))!=0;
    Editor *e=&c->draft;
    if (k.key==SDLK_ESCAPE || ((k.mod & SDL_KMOD_ALT) && k.key==SDLK_H)) c->focused=false;
    else if (ctrl && k.key==SDLK_W) c->open=c->focused=false;
    else if (k.key==SDLK_PAGEUP) c->scroll+=8;
    else if (k.key==SDLK_PAGEDOWN) c->scroll=SDL_max(0,c->scroll-8);
    else if (ctrl && k.key==SDLK_C) {
        cJSON *last=c->messages ? c->messages->child : NULL;
        if (last) last=last->prev;
        const char *text=cJSON_GetStringValue(cJSON_GetObjectItem(last,"content"));
        if (text) SDL_SetClipboardText(text);
    } else if (!sending(c) && e->doc.bytes) {
        if (ctrl && k.key==SDLK_V) {
            char *s=SDL_GetClipboardText();
            if (s) chat_input(c,s);
            SDL_free(s);
        } else if (ctrl && k.key==SDLK_Z) history_step(e,false,false);
        else if (ctrl && k.key==SDLK_U) replace(e,0,e->doc.length,"");
        else if (ctrl && k.key==SDLK_R) start(c,CHAT_LOAD);
        else switch (k.key) {
        case SDLK_RETURN: case SDLK_KP_ENTER:
            if (k.mod & SDL_KMOD_SHIFT) chat_input(c,"\n");
            else if (!k.repeat && e->doc.length) submit(c);
            break;
        case SDLK_BACKSPACE: action(e,BACKSPACE); break;
        case SDLK_DELETE: action(e,DELETE_NEXT); break;
        case SDLK_LEFT: action(e,LEFT); break;
        case SDLK_RIGHT: action(e,RIGHT); break;
        case SDLK_UP: action(e,UP); break;
        case SDLK_DOWN: action(e,DOWN); break;
        case SDLK_HOME: action(e,HOME); break;
        case SDLK_END: action(e,END); break;
        case SDLK_TAB: chat_input(c,"    "); break;
        default: break;
        }
    }
}
