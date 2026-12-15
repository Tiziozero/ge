#include "view.h"
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>
#ifndef _WIN32
#include <sys/stat.h>
#include <errno.h>
#endif

typedef struct {
    Workspace ws;
    Keymap map;
    View view;
    SDL_Window *window;
    bool pending;
} App;

static void error(App *a, const char *message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"ge",message,a->window);
}

static Page *page(App *a) { return &a->ws.pages[a->ws.active]; }

static Panel *panel(App *a) {
    Page *p=page(a);
    return &p->panels[p->layout.focus];
}

static void title(App *a) {
    SDL_SetWindowTitle(a->window,panel(a)->path ? panel(a)->path : "ge");
}

static bool discard(App *a) {
    if (!panel(a)->editor.doc.dirty) return true;
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT,0,"Cancel"},
        {0,1,"Discard"}
    };
    char message[1024];
    SDL_snprintf(message,sizeof message,"Discard changes to %s (tab %d, pane %d)?",
        panel(a)->path ? panel(a)->path : "Untitled",a->ws.active+1,page(a)->layout.focus+1);
    SDL_MessageBoxData box = {SDL_MESSAGEBOX_WARNING,a->window,"ge",message,2,buttons,NULL};
    int result=0;
    return SDL_ShowMessageBox(&box,&result) && result==1;
}

static void destroy_panel(Panel *p) {
    if (p->kind==PANEL_EXPLORER) clear_explorer(&p->explorer);
    if (p->kind==PANEL_TERMINAL) terminal_close(p->terminal);
    destroy_editor(&p->editor);
    SDL_free(p->path);
    *p=(Panel){0};
}

static void destroy_page(Page *p) {
    for (int i=0; i<p->layout.count; i++) destroy_panel(&p->panels[i]);
    *p=(Page){0};
}

static void changed_focus(App *a, Panel *old) {
    Panel *next=panel(a);
    if (old==next) return;
    old->editor.joining=false;
    next->editor.reg=old->editor.reg;
    next->editor.linewise=old->editor.linewise;
    old->editor.reg=NULL;
    a->view.modal=(Modal){0};
    a->view.sequence[0]=0;
    a->view.dragging=0;
    title(a);
}

static void switch_tab(App *a, int target) {
    if (target<0 || target>=a->ws.count) return;
    Panel *old=panel(a);
    a->ws.active=target;
    changed_focus(a,old);
}

static bool init_page(Page *p) {
    p->layout.count=1;
    return init_editor(&p->panels[0].editor,"",0);
}

static void new_tab(App *a) {
    Workspace *ws=&a->ws;
    if (ws->count==MAX_TABS) { error(a,"All nine tabs are open."); return; }
    if (!init_page(&ws->pages[ws->count])) { error(a,"Out of memory."); return; }
    ws->count++;
    switch_tab(a,ws->count-1);
}

static bool confirm_page(App *a) {
    Tab *t=&page(a)->layout;
    int original=t->focus;
    for (int i=0; i<t->count; i++) {
        if (!page(a)->panels[i].editor.doc.dirty) continue;
        Panel *old=panel(a);
        t->focus=i;
        changed_focus(a,old);
        draw(&a->view);
        if (!discard(a)) return false;
    }
    Panel *old=panel(a);
    t->focus=original;
    changed_focus(a,old);
    return true;
}

static void close_tab(App *a) {
    Workspace *ws=&a->ws;
    if (!confirm_page(a)) return;
    int index=ws->active;
    if (ws->count==1) {
        Page blank={0};
        if (!init_page(&blank)) return;
        blank.panels[0].editor.reg=panel(a)->editor.reg;
        blank.panels[0].editor.linewise=panel(a)->editor.linewise;
        panel(a)->editor.reg=NULL;
        destroy_page(page(a));
        *page(a)=blank;
        a->view.modal=(Modal){0};
        a->view.dragging=0;
        title(a);
        return;
    }
    switch_tab(a,index+1<ws->count ? index+1 : index-1);
    destroy_page(&ws->pages[index]);
    ws->count--;
    memmove(ws->pages+index,ws->pages+index+1,(ws->count-index)*sizeof(Page));
    ws->pages[ws->count]=(Page){0};
    if (ws->active>index) ws->active--;
}

static bool confirm_quit(App *a) {
    for (int i=0; i<a->ws.count; i++) {
        switch_tab(a,i);
        if (!confirm_page(a)) return false;
    }
    return true;
}

static void close_focused(App *a) {
    Page *p=page(a);
    Tab *t=&p->layout;
    if (t->count==1) { close_tab(a); return; }
    if (!discard(a)) return;
    int removed=t->focus;
    Panel old=p->panels[removed];
    close_pane(t);
    if (removed!=t->count) p->panels[removed]=p->panels[t->count];
    p->panels[t->count]=(Panel){0};
    changed_focus(a,&old);
    destroy_panel(&old);
}

static bool load(App *a, const char *path) {
    size_t n = 0;
    char *data = SDL_LoadFile(path,&n);
    if (!data) { error(a,SDL_GetError()); return false; }
    Editor next;
    bool ok=init_editor(&next,data,n);
    if (!ok) {
        error(a,"Cannot load document. Choose a UTF-8 text file without NUL bytes.");
    } else {
        a->view.dragging=0;
        next.reg=panel(a)->editor.reg;
        next.linewise=panel(a)->editor.linewise;
        panel(a)->editor.reg=NULL;
        destroy_panel(panel(a));
        panel(a)->editor = next;
        a->view.modal = (Modal){0};
        SDL_free(panel(a)->path);
        panel(a)->path = SDL_strdup(path);
        SDL_SetWindowTitle(a->window,path);
    }
    SDL_free(data);
    return ok;
}

static void save(App *a, const char *path) {
    Document *doc = &panel(a)->editor.doc;
    char *temp = NULL;
    if (SDL_asprintf(&temp,"%s.ge-%llu.tmp",path,(unsigned long long)SDL_GetTicksNS()) < 0)
        return;
    bool written = SDL_SaveFile(temp,doc->bytes,doc->length);
#ifndef _WIN32
    struct stat info;
    if (written && stat(path,&info)==0 && chmod(temp,info.st_mode & 0777)!=0) {
        SDL_SetError("%s",strerror(errno));
        written = false;
    }
#endif
    if (!written || !SDL_RenamePath(temp,path)) {
        error(a,SDL_GetError());
        SDL_RemovePath(temp);
    } else {
        if (path != panel(a)->path) {
            SDL_free(panel(a)->path);
            panel(a)->path = SDL_strdup(path);
        }
        SDL_SetWindowTitle(a->window,path);
        doc->dirty = false;
        panel(a)->editor.saved=panel(a)->editor.current;
        panel(a)->editor.joining=false;
    }
    SDL_free(temp);
}

// SDL can call this on another thread. Transfer the filename to the UI thread.
static void SDLCALL picked(void *userdata, const char *const *files, int filter) {
    (void)filter;
    SDL_Event event = {0};
    event.type = SDL_EVENT_USER;
    event.user.code = userdata ? 1 : 0;
    if (files && files[0]) event.user.data1 = SDL_strdup(files[0]);
    if (!SDL_PushEvent(&event)) SDL_free(event.user.data1);
}

static void type_text(App *a, const char *text) {
    if (!insert(&panel(a)->editor,text)) error(a,"Out of memory. Change was not applied.");
}

static bool reload_map(App *a) {
    char *path = NULL;
    if (SDL_asprintf(&path,"%skeys.map",SDL_GetBasePath())<0) return false;
    char *source=SDL_LoadFile(path,NULL);
    SDL_free(path);
    if (!source) {
        error(a,"Place keys.map beside the executable.");
        return false;
    }
    Keymap next;
    int line=parse_map(&next,source);
    SDL_free(source);
    if (line) {
        char message[128];
        SDL_snprintf(message,sizeof message,"Invalid keys.map at line %d. Reload cancelled.",line);
        error(a,message);
        return false;
    }
    if (!set_font(&a->view,next.font,next.font_size)) {
        char message[1200];
        SDL_snprintf(message,sizeof message,"Font could not be loaded: %s\n%s",next.font,SDL_GetError());
        error(a,message);
        if (a->view.font || !set_font(&a->view,"auto",16)) return false;
        next.font[0]=0;
        next.font_size=16;
    }
    a->map=next;
    a->view.theme=next.theme;
    a->view.sequence[0]=0;
    return true;
}

static void accept_search(App *a) {
    Search *s=&a->view.search;
    Editor *e=&panel(a)->editor;
    if (s->mode==FIND_TEXT) {
        if (!s->found) return;
        SDL_strlcpy(e->query,s->query,sizeof e->query);
    } else {
        if (s->selected>=SDL_GetAtomicInt(&s->count)) return;
        Match *hit=&s->hits[s->selected];
        if (!discard(a) || !load(a,hit->path)) return;
        if (hit->line) {
            SDL_strlcpy(e->query,s->query,sizeof e->query);
            if (hit->offset<e->doc.length && !strncmp(e->doc.bytes+hit->offset,s->query,strlen(s->query)))
                e->caret.cursor=hit->offset;
            else find_match(e,s->query,false,true);
        }
    }
    search_reset(s);
}

// Comma-separated key tokens form a sequence. Exact bindings win.
static Command sequence_key(App *a, const char *name, Command cmd, bool *consumed) {
    View *v=&a->view;
    bool continued=*v->sequence!=0;
    if (!continued && cmd!=NONE) return cmd;
    char keys[48];
    int n=SDL_snprintf(keys,sizeof keys,"%s%s%s",v->sequence,continued ? "," : "",name);
    v->sequence[0]=0;
    *consumed=continued;
    if (n<0 || n>=(int)sizeof keys-1) return NONE;
    Mode mode=v->modal.mode==LINES ? VISUAL : v->modal.mode;
    cmd=lookup(&a->map,mode,keys);
    if (cmd!=NONE) { *consumed=false; return cmd; }
    for (int i=0;i<a->map.count;i++) {
        Binding *b=&a->map.entries[i];
        if (b->mode!=ANY && b->mode!=mode) continue;
        if (!strncmp(b->key,keys,n) && b->key[n]==',') {
            SDL_strlcpy(v->sequence,keys,sizeof v->sequence);
            *consumed=true;
            break;
        }
    }
    return NONE;
}

static bool start_panel(Panel *p,Command cmd) {
    if (cmd==EXPLORER) {
        if (!browse(&p->explorer,NULL)) return false;
        p->kind=PANEL_EXPLORER;
    } else if (cmd==TERMINAL) {
        p->terminal=terminal_open(80,24);
        if (!p->terminal) return false;
        p->kind=PANEL_TERMINAL;
    } else if (!init_editor(&p->editor,"",0)) return false;
    return true;
}

static bool poll_terminals(App *a) {
    bool running=false, changed=false;
    for (int i=0;i<a->ws.count;i++) {
        Page *p=&a->ws.pages[i];
        for (int j=0;j<p->layout.count;j++) {
            Panel *item=&p->panels[j];
            if (item->kind!=PANEL_TERMINAL) continue;
            Terminal *term=item->terminal;
            if (terminal_poll(term) && i==a->ws.active) changed=true;
            if (term->pty) running=true;
        }
    }
    if (changed) draw(&a->view);
    return running;
}

static void copy_editor(Modal *m,Editor *e) {
    size_t lo,hi;
    selection(m,e,&lo,&hi);
    if (m->mode!=VISUAL && m->mode!=LINES) {
        lo=line_start(&e->doc,lo);
        hi=line_end(&e->doc,hi);
    }
    char *text=SDL_strndup(e->doc.bytes+lo,hi-lo);
    if (text) SDL_SetClipboardText(text);
    SDL_free(text);
}

static void zoom(App *a,Command cmd) {
    int size=cmd==ZOOM_RESET ? a->map.font_size : a->view.size+(cmd==ZOOM_IN ? 1 : -1);
    size=SDL_clamp(size,8,48);
    if (size!=a->view.size && !set_font(&a->view,a->map.font,size)) error(a,SDL_GetError());
}

static void dispatch(App *a, const char *name, bool printable) {
    Editor *e=&panel(a)->editor;
    Tab *t=&page(a)->layout;
    Panel *old=panel(a);
    Modal *m=&a->view.modal;
    Shell *shell=&a->view.shell;
    Command cmd=lookup(&a->map,m->mode,name);
    Search *s=&a->view.search;
    if (cmd>=ZOOM_IN && cmd<=ZOOM_RESET && !printable) {
        zoom(a,cmd);
        return;
    }
    if (cmd==PASTE && !printable) name="Ctrl+v";
    if (s->mode) {
        if (!printable && cmd==ESCAPE) {
            e->caret=s->origin;
            search_reset(s);
        } else if (!printable && !strcmp(name,"Return")) accept_search(a);
        else search_key(s,e,name,printable);
        return;
    }
    if (!shell->editing && cmd==COPY_OS) {
        if (old->kind==PANEL_EDITOR) copy_editor(m,e);
        else if (old->kind==PANEL_TERMINAL) terminal_copy(old->terminal);
        return;
    }
    if (old->kind==PANEL_TERMINAL && !shell->editing &&
        (printable || cmd==NONE || cmd==PASTE || cmd<COMMAND_LINE ||
         cmd==SAVE_FILE || cmd==SAVE_AS || cmd==OPEN_FILE ||
         (cmd>=HALF_DOWN && cmd<=GREP_FILES))) {
        Terminal *term=old->terminal;
        if (!term->pty && !printable && !strcmp(name,"Return")) {
            Terminal *next=terminal_open(term->cols,term->rows);
            if (next) { terminal_close(term); old->terminal=next; }
            else error(a,SDL_GetError());
        } else if (cmd==PASTE && !printable) terminal_paste(term);
        else terminal_input(term,name,printable);
        return;
    }
    if (m->seeking && printable) {
        const char *end=name;
        SDL_StepUTF8(&end,NULL);
        size_t width=(size_t)(end-name);
        if (width && width<sizeof m->target) {
            memcpy(m->target,name,width);
            m->target[width]=0;
        } else m->target[0]=0;
        if (!execute(m,e,m->seeking)) error(a,"Out of memory.");
        return;
    }
    if (cmd==ESCAPE) {
        shell->editing=shell->visible=false;
        a->view.sequence[0]=0;
        if (old->kind==PANEL_EDITOR) execute(m,e,ESCAPE);
        return;
    }
    if (shell->editing) {
        shell_input(shell,name,printable);
        return;
    }
    if (m->seeking) { *m=(Modal){.mode=m->mode,.anchor=m->anchor}; return; }
    if (old->kind!=PANEL_EDITOR && (printable || cmd==NONE || cmd==PASTE ||
        cmd<COMMAND_LINE || cmd==SAVE_FILE || cmd==SAVE_AS || cmd==OPEN_FILE ||
        (cmd>=HALF_DOWN && cmd<=GREP_FILES))) {
        if (old->kind==PANEL_EXPLORER) {
            char *file=explorer_key(&old->explorer,name);
            if (file) {
                load(a,file);
                SDL_free(file);
            }
        }
        return;
    }
    bool consumed=false;
    cmd=sequence_key(a,name,cmd,&consumed);
    if (consumed) return;
    if (printable && m->mode!=INSERT && name[0]>='0' && name[0]<='9' && !name[1]
        && (m->count || (name[0]!='0' && cmd==NONE))) {
        m->count=SDL_min(9999u,m->count*10+(unsigned)(name[0]-'0'));
        return;
    }
    if (cmd==NONE && printable && m->mode==INSERT) {
        type_text(a,name);
        return;
    }
    if (cmd<COMMAND_LINE) {
        if (!execute(m,e,cmd)) error(a,"Out of memory.");
        return;
    }
    m->count=m->prefix=0;
    m->pending=NONE;
    switch (cmd) {
    case FIND_TEXT: case FIND_FILE: case GREP_FILES:
        shell->visible=false;
        execute(m,e,ESCAPE);
        s->mode=cmd;
        s->origin=e->caret;
        search_update(s,e);
        return;
    case FIND_NEXT: case FIND_PREV:
        find_match(e,e->query,cmd==FIND_PREV,false);
        return;
    case COMMAND_LINE:
        if (shell->process) shell->visible=true;
        else {
            shell->visible=false;
            shell->editing=true;
            shell->command[0]=0;
        }
        break;
    case OPEN_FILE:
        if (discard(a)) {
            a->pending=true;
            SDL_ShowOpenFileDialog(picked,NULL,a->window,NULL,0,NULL,false);
        }
        break;
    case SAVE_FILE: case SAVE_AS:
        if (panel(a)->path && cmd==SAVE_FILE) save(a,panel(a)->path);
        else {
            a->pending=true;
            SDL_ShowSaveFileDialog(picked,a,a->window,NULL,0,panel(a)->path);
        }
        break;
    case PASTE: {
        char *text=SDL_GetClipboardText();
        if (text && *text) {
            size_t lo,hi;
            selection(m,e,&lo,&hi);
            if (m->mode!=INSERT) e->joining=false;
            if (replace(e,lo,hi,text) && m->mode!=INSERT) {
                m->mode=NORMAL;
                normalize(m,e);
            }
        }
        SDL_free(text);
        break;
    }
    case RELOAD: reload_map(a); break;
    case ZOOM_IN: case ZOOM_OUT: case ZOOM_RESET: zoom(a,cmd); return;
    case SWAP_LEFT: move_pane(t,LEFT); return;
    case SWAP_RIGHT: move_pane(t,RIGHT); return;
    case SWAP_UP: move_pane(t,UP); return;
    case SWAP_DOWN: move_pane(t,DOWN); return;
    case HALF_DOWN: case HALF_UP:
        half_page(e,visible_rows(&a->view,t->boxes[t->focus]),cmd==HALF_DOWN);
        normalize(m,e);
        return;
    case SIZE_LEFT: case SIZE_RIGHT: case SIZE_UP: case SIZE_DOWN:
        resize_pane(t,cmd==SIZE_UP || cmd==SIZE_DOWN,
                    (cmd==SIZE_LEFT || cmd==SIZE_UP) ? -a->map.resize_step : a->map.resize_step);
        return;
    case NEW_TAB: new_tab(a); return;
    case CLOSE_TAB: close_tab(a); return;
    case EXPLORER: case TERMINAL: case SPLIT_RIGHT: case SPLIT_DOWN: {
        bool stacked=cmd==SPLIT_DOWN || cmd==TERMINAL;
        Rect box=t->boxes[t->focus];
        if ((stacked ? box.h<116 : box.w<148) || t->count==MAX_PANES) {
            error(a,"No space for another pane.");
            return;
        }
        if (!start_panel(&page(a)->panels[t->count],cmd)) {
            error(a,SDL_GetError());
            return;
        }
        split(t,stacked);
        break;
    }
    case FOCUS_LEFT: focus_direction(t,LEFT); break;
    case FOCUS_RIGHT: focus_direction(t,RIGHT); break;
    case FOCUS_UP: focus_direction(t,UP); break;
    case FOCUS_DOWN: focus_direction(t,DOWN); break;
    case CYCLE: t->focus=(t->focus+1)%t->count; break;
    case CLOSE_VIEW:
        close_focused(a);
        return;
    default:
        if (cmd>=TAB_1 && cmd<=TAB_9) switch_tab(a,cmd-TAB_1);
        return;
    }
    changed_focus(a,old);
}

static void key(App *a, SDL_KeyboardEvent k) {
    bool ctrl=(k.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI))!=0;
    bool alt=(k.mod & SDL_KMOD_ALT)!=0 && !ctrl;
    if (ctrl && (k.key==SDLK_PLUS || k.key==SDLK_EQUALS || k.key==SDLK_KP_PLUS)) {
        dispatch(a,"Ctrl+Plus",false);
        return;
    }
    if (ctrl && (k.key==SDLK_MINUS || k.key==SDLK_KP_MINUS)) {
        dispatch(a,"Ctrl+Minus",false);
        return;
    }
    if (ctrl && (k.key==SDLK_0 || k.key==SDLK_KP_0)) {
        dispatch(a,"Ctrl+0",false);
        return;
    }
    if (ctrl && k.repeat && k.key!=SDLK_D && k.key!=SDLK_U) return;
    const char *name=NULL;
    char letter[2]={0};
    switch (k.key) {
    case SDLK_ESCAPE: name="Escape"; break;
    case SDLK_LEFT: name="Left"; break;
    case SDLK_RIGHT: name="Right"; break;
    case SDLK_UP: name="Up"; break;
    case SDLK_DOWN: name="Down"; break;
    case SDLK_HOME: name="Home"; break;
    case SDLK_END: name="End"; break;
    case SDLK_DELETE: name="Delete"; break;
    case SDLK_BACKSPACE: name="Backspace"; break;
    case SDLK_RETURN: case SDLK_KP_ENTER: name="Return"; break;
    case SDLK_TAB: name="Tab"; break;
    case SDLK_PAGEUP: name="PageUp"; break;
    case SDLK_PAGEDOWN: name="PageDown"; break;
    case SDLK_F5: name="F5"; break;
    default:
        if (!ctrl && !alt) return; // Printable characters arrive through SDL text input.
        if (k.key==SDLK_BACKSLASH) name="Backslash";
        else if ((k.key>=SDLK_A && k.key<=SDLK_Z) || (k.key>=SDLK_1 && k.key<=SDLK_9)) {
            letter[0]=(char)k.key;
            name=letter;
        } else return;
    }
    char token[48];
    SDL_snprintf(token,sizeof token,"%s%s%s",ctrl ? "Ctrl+" : alt ? "Alt+" : "",
                 (k.mod & SDL_KMOD_SHIFT) ? "Shift+" : "",name);
    dispatch(a,token,false);
}

int main(int argc, char **argv) {
    App a = {0};
    a.ws.count=1;
    a.view.workspace=&a.ws;
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init() ||
        !SDL_CreateWindowAndRenderer("ge",1000,680,SDL_WINDOW_RESIZABLE,&a.window,&a.view.renderer)) {
        error(&a,SDL_GetError());
        return 1;
    }
    if (!init_page(page(&a))) return 1;
    if (!reload_map(&a)) return 1;
    SDL_SetWindowMinimumSize(a.window,400,260);
    SDL_StartTextInput(a.window);
    if (argc>1) load(&a,argv[1]);
    draw(&a.view);
    SDL_Event event;
    for (;;) {
        bool terminals=poll_terminals(&a);
        Shell *shell=&a.view.shell;
        Search *search=&a.view.search;
        if (search->thread && SDL_GetAtomicInt(&search->done)) {
            SDL_WaitThread(search->thread,NULL);
            search->thread=NULL;
            draw(&a.view);
        }
        if (shell->process) {
            size_t before=shell->received;
            shell_poll(shell);
            if (shell->visible && (before!=shell->received || !shell->process)) draw(&a.view);
            if (!SDL_WaitEventTimeout(&event,16)) continue;
        } else if (search->thread || terminals) {
            if (!SDL_WaitEventTimeout(&event,16)) continue;
        } else if (!SDL_WaitEvent(&event)) break;
        if (event.type==SDL_EVENT_QUIT || event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED) {
            search_reset(search);
            if (!a.pending && confirm_quit(&a)) break;
            continue;
        }
        if (event.type==SDL_EVENT_USER) {
            a.pending = false;
            char *path = event.user.data1;
            if (path) {
                if (event.user.code) save(&a,path);
                else load(&a,path);
                SDL_free(path);
            }
        } else if (!a.pending) {
            switch (event.type) {
            case SDL_EVENT_KEY_DOWN:
                a.view.moving=a.view.drop=0;
                key(&a,event.key);
                break;
            case SDL_EVENT_TEXT_INPUT:
                if (!(SDL_GetModState() & SDL_KMOD_LALT)) dispatch(&a,event.text.text,true);
                break;
            case SDL_EVENT_MOUSE_BUTTON_DOWN:
                if (search->mode || event.button.button!=SDL_BUTTON_LEFT) break;
                if (event.button.y<a.view.bar && a.view.tab_width>0) {
                    switch_tab(&a,(int)event.button.x/a.view.tab_width);
                    break;
                }
                if (SDL_GetModState() & SDL_KMOD_LALT) {
                    Tab *tab=&page(&a)->layout;
                    int source=pane_at(tab,(int)event.button.x,(int)event.button.y);
                    if (source>=0) {
                        Panel *old=panel(&a);
                        tab->focus=source;
                        changed_focus(&a,old);
                        a.view.moving=source+1;
                        a.view.drop=0;
                    }
                    break;
                }
                Panel *before=panel(&a);
                pointer(&a.view,event.button.x,event.button.y,true);
                changed_focus(&a,before);
                if (panel(&a)->kind==PANEL_EDITOR) normalize(&a.view.modal,&panel(&a)->editor);
                break;
            case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_WINDOW_FOCUS_LOST:
                if (event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button!=SDL_BUTTON_LEFT) break;
                if (a.view.moving && event.type==SDL_EVENT_MOUSE_BUTTON_UP) {
                    Tab *tab=&page(&a)->layout;
                    swap_panes(tab,a.view.moving-1,pane_at(tab,(int)event.button.x,(int)event.button.y));
                }
                a.view.moving=a.view.drop=0;
                if (panel(&a)->kind==PANEL_TERMINAL) panel(&a)->terminal->dragging=false;
                a.view.dragging = false;
                break;
            case SDL_EVENT_MOUSE_MOTION:
                if (a.view.moving) {
                    a.view.drop=1+pane_at(&page(&a)->layout,(int)event.motion.x,(int)event.motion.y);
                    break;
                }
                if (!a.view.dragging && !(panel(&a)->kind==PANEL_TERMINAL &&
                    panel(&a)->terminal->dragging)) continue;
                pointer(&a.view,event.motion.x,event.motion.y,false);
                break;
            case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: break;
            default: continue;
            }
        }
        draw(&a.view);
    }
    search_reset(&a.view.search);
    shell_destroy(&a.view.shell);
    for (int i=0; i<a.ws.count; i++) {
        destroy_page(&a.ws.pages[i]);
    }
    TTF_CloseFont(a.view.font);
    SDL_DestroyRenderer(a.view.renderer);
    SDL_DestroyWindow(a.window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
