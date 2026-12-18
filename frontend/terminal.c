#include "terminal.h"
#include <string.h>

static void enqueue(const char *data,size_t length,void *user) {
    Terminal *t=user;
    if (length>SIZE_MAX-t->queued) return;
    size_t need=t->queued+length;
    if (need>t->capacity) {
        size_t cap=need<4096 ? 4096 : need;
        if (cap<SIZE_MAX/2) cap*=2;
        char *next=SDL_realloc(t->queue,cap);
        if (!next) return;
        t->queue=next;
        t->capacity=cap;
    }
    memcpy(t->queue+t->queued,data,length);
    t->queued+=length;
}

Terminal *terminal_open(int cols,int rows) {
    Terminal *t=SDL_calloc(1,sizeof *t);
    if (!t) return NULL;
    t->pty=pty_open(cols,rows);
    if (!t->pty) { SDL_free(t); return NULL; }
    t->cols=cols;
    t->rows=rows;
    t->anchor=-1;
    t->vt=vterm_new(rows,cols);
    vterm_set_utf8(t->vt,1);
    vterm_output_set_callback(t->vt,enqueue,t);
    t->screen=vterm_obtain_screen(t->vt);
    vterm_screen_enable_altscreen(t->screen,1);
    vterm_screen_reset(t->screen,1);
    return t;
}

void terminal_close(Terminal *t) {
    if (!t) return;
    pty_close(t->pty);
    vterm_free(t->vt);
    SDL_free(t->queue);
    SDL_free(t);
}

void terminal_size(Terminal *t,int cols,int rows) {
    if (cols==t->cols && rows==t->rows) return;
    t->cols=cols;
    t->rows=rows;
    t->anchor=-1;
    t->dragging=false;
    vterm_set_size(t->vt,rows,cols);
    if (t->pty) pty_resize(t->pty,cols,rows);
}

bool terminal_poll(Terminal *t) {
    if (!t->pty) return false;
    if (t->offset<t->queued) {
        t->offset+=pty_send(t->pty,t->queue+t->offset,t->queued-t->offset);
        if (t->offset==t->queued) t->offset=t->queued=0;
    }
    bool changed=false;
    for (int i=0;i<16;i++) {
        char bytes[8192];
        int n=pty_receive(t->pty,bytes,sizeof bytes);
        if (!n) break;
        if (n<0) {
            pty_close(t->pty);
            t->pty=NULL;
            return true;
        }
        vterm_input_write(t->vt,bytes,(size_t)n);
        changed=true;
    }
    if (changed) vterm_screen_flush_damage(t->screen);
    return changed;
}

// Keys come as ge names them, such as "Ctrl+Shift+Left", and go to the shell as the bytes a
// terminal sends for them, so word jumps and deletes work the way the shell expects.
void terminal_input(Terminal *t,const char *key,bool text) {
    if (!t->pty) return;
    t->anchor=-1;
    if (text) {
        while (*key) vterm_keyboard_unichar(t->vt,SDL_StepUTF8(&key,NULL),VTERM_MOD_NONE);
        return;
    }
    static const struct { const char *prefix; VTermModifier mod; } mods[]={
        {"Ctrl+",VTERM_MOD_CTRL},{"Alt+",VTERM_MOD_ALT},{"Shift+",VTERM_MOD_SHIFT}
    };
    VTermModifier mod=VTERM_MOD_NONE;
    for (size_t i=0;i<SDL_arraysize(mods);i++) {
        size_t n=strlen(mods[i].prefix);
        if (!strncmp(key,mods[i].prefix,n)) { mod|=mods[i].mod; key+=n; }
    }
    // Shells have no standard key for deleting a word. PowerShell reads Ctrl+H, through
    // ConPTY, as Ctrl+Backspace and Ctrl+Delete as itself; bash, zsh and fish use Alt+Backspace and Alt+D.
    if (mod==VTERM_MOD_CTRL && (!strcmp(key,"Backspace") || !strcmp(key,"Delete"))) {
        bool back=key[0]=='B';
        if (t->readline) { enqueue(back ? "\x1b\x7f" : "\x1b" "d",2,t); return; }
        if (back) { enqueue("\x08",1,t); return; }
    }
    static const struct { const char *name; uint32_t c; } chars[]={
        {"Comma",','},{"Backslash",'\\'},{"Plus",'+'},{"Minus",'-'},{"Space",' '}
    };
    uint32_t c=0;
    for (size_t i=0;i<SDL_arraysize(chars);i++) if (!strcmp(key,chars[i].name)) c=chars[i].c;
    if (!c && key[0] && !key[1]) c=(unsigned char)key[0];
    if (c) {
        // Ctrl works with letters and a few signs; anything else has no standard bytes.
        bool letter=c>='a' && c<='z';
        if ((mod & VTERM_MOD_CTRL) && !letter && !strchr("\\]^_ ",(int)c)) return;
        // Without Ctrl, a held Shift makes a letter capital: Alt+Shift+b sends Escape and B.
        if ((mod & VTERM_MOD_SHIFT) && !(mod & VTERM_MOD_CTRL) && letter) c-='a'-'A';
        vterm_keyboard_unichar(t->vt,c,mod);
        return;
    }
    static const struct { const char *name; VTermKey code; } keys[]={
        {"Return",VTERM_KEY_ENTER},{"Escape",VTERM_KEY_ESCAPE},{"Tab",VTERM_KEY_TAB},
        {"Backspace",VTERM_KEY_BACKSPACE},{"Delete",VTERM_KEY_DEL},
        {"Left",VTERM_KEY_LEFT},{"Right",VTERM_KEY_RIGHT},{"Up",VTERM_KEY_UP},
        {"Down",VTERM_KEY_DOWN},{"Home",VTERM_KEY_HOME},{"End",VTERM_KEY_END},
        {"PageUp",VTERM_KEY_PAGEUP},{"PageDown",VTERM_KEY_PAGEDOWN}
    };
    for (size_t i=0;i<SDL_arraysize(keys);i++)
        if (!strcmp(key,keys[i].name)) vterm_keyboard_key(t->vt,keys[i].code,mod);
}

// Cleans text in place before sending it.
void terminal_paste(Terminal *t,char *raw) {
    if (!t->pty) return;
    t->anchor=-1;
    vterm_keyboard_start_paste(t->vt);
    char *out=raw;
    for (char *p=raw;*p;p++) {
        if (*p=='\r' && p[1]=='\n') continue;
        if (*p==27) continue;
        *out++=*p=='\n' ? '\r' : *p;
    }
    enqueue(raw,(size_t)(out-raw),t);
    vterm_keyboard_end_paste(t->vt);
}

bool terminal_copy(Terminal *t) {
    if (t->anchor<0) return false;
    int lo=SDL_min(t->anchor,t->end),hi=SDL_max(t->anchor,t->end);
    size_t capacity=(size_t)(hi-lo+1)*(4*VTERM_MAX_CHARS_PER_CELL+1)+1;
    char *buf=SDL_malloc(capacity);
    if (!buf) return false;
    size_t used=0;
    for (int row=lo/t->cols;row<=hi/t->cols;row++) {
        if (row!=lo/t->cols) buf[used++]='\n';
        VTermRect rect={row,row+1,row==lo/t->cols ? lo%t->cols : 0,
                       row==hi/t->cols ? hi%t->cols+1 : t->cols};
        used+=vterm_screen_get_text(t->screen,buf+used,capacity-used-1,rect);
    }
    buf[used]=0;
    bool ok=SDL_SetClipboardText(buf);
    SDL_free(buf);
    return ok;
}
