#include "view.h"
#include "../engine/config.h"
#include <lauxlib.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#include <errno.h>
#include <unistd.h>
#endif

enum { MAX_JUMPS=64, MACROS=26 };
typedef struct { char *path; size_t pos; } Jump;
typedef struct { char *text; bool printable; } Step;
typedef struct { Step *steps; int count; } Macro;

typedef struct {
    Workspace ws;
    Keymap map;
    View view;
    SDL_Window *window;
    float scroll;
    Uint8 pointer_button;
    Jump jumps[MAX_JUMPS];
    int jump_count, jump_at; /* jump_at equals jump_count unless we have gone back */
    Macro macros[MACROS];
    Command macro_wait;      /* recording or playing needs a letter next */
    unsigned macro_times;
    char last_macro;
    int playing;
    Macro change, typing;    /* the last change, and the keys of the current command */
    Panel *change_panel;
    Edit *change_from;
    bool repeating, interface_key;
    Lsp *servers[MAX_SERVERS]; /* started when a file one of them handles is open */
    bool reported[MAX_SERVERS];  /* a failure has been shown once */
    Panel *definition_from;    /* the pane that asked for a definition, until it is answered */
    int definition_server;
    Panel *hover_from;         /* the same for a hover card */
    int hover_server;
    bool in_binding;           /* a key's Lua function is running */
    bool reload_later;         /* reload init.lua once that function returns */
} App;
static void finish_path(App *a);
static void complete_path(View *v);
static void refresh_explorers(App *a);


static Page *page(App *a) { return &a->ws.pages[a->ws.active]; }

static Panel *panel(App *a) {
    Page *p=page(a);
    return &p->panels[p->layout.focus];
}

static void title(App *a) {
    SDL_SetWindowTitle(a->window,panel(a)->path ? panel(a)->path : "ge");
}
// Only for failures before the app can draw its own notices.
static void fatal(App *a,const char *message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"ge",message,a->window);
}

static void error(App *a,const char *message) {
    SDL_strlcpy(a->view.notice,message && *message ? message : "Something went wrong.",
                sizeof a->view.notice);
}

static bool poll_terminals(App *a) {
    bool running=false, changed=false;
    for (int i=0;i<a->ws.count;i++) {
        Page *p=&a->ws.pages[i];
        for (int j=0;j<p->layout.count;j++) {
            Panel *item=&p->panels[j];
            if (item->kind!=PANEL_TERMINAL) continue;
            Terminal *term=item->terminal;
            terminal_limit(term,a->map.scrollback);
            if (terminal_poll(term) && i==a->ws.active) changed=true;
            if (term->pty) running=true;
        }
    }
    if (changed) draw(&a->view);
    return running;
}

// Returns true while something needs regular polling.
static bool language_servers(App *a);
static void lua_api(lua_State *L, void *user);
static void act(App *a, Command cmd, const char *name, bool printable);
static void run_binding(App *a, int ref);
static void ask_definition(App *a);
static void ask_hover(App *a);
static void saved_file(App *a, Panel *p);
static void goto_problem(App *a, bool next);

static bool background(App *a) {
    bool running=poll_terminals(a);
    Shell *shell=&a->view.shell;
    Search *search=&a->view.search;
    if (search->thread && SDL_GetAtomicInt(&search->done)) {
        SDL_WaitThread(search->thread,NULL);
        search->thread=NULL;
        draw(&a->view);
    }
    if (shell->process) {
        size_t before=shell->received;
        shell_poll(shell);
        // The command may have changed files on screen.
        if (!shell->process && !a->view.file_action && !a->view.dialog.count) refresh_explorers(a);
        if (shell->visible && (before!=shell->received || !shell->process)) draw(&a->view);
    }
    running|=language_servers(a);
    return running || search->thread || shell->process;
}

// Wait for input, waking up for background work and for the slideshow.
static bool next_event(App *a,SDL_Event *event) {
    for (;;) {
        int wait=background(a) ? 16 : -1, slide=backdrop_wait(&a->view.backdrop);
        if (slide>=0 && (wait<0 || slide<wait)) wait=slide;
        if (wait<0) return SDL_WaitEvent(event);
        if (SDL_WaitEventTimeout(event,wait)) return true;
        if (backdrop_tick(&a->view.backdrop,a->view.renderer)) draw(&a->view);
    }
}

// Run an in-app dialog and return the chosen button. Button zero is always Cancel.
static int ask(App *a,const char *heading,const char *detail,const char *const *buttons,int count) {
    View *v=&a->view;
    Dialog *box=&v->dialog;
    *box=(Dialog){.heading=heading,.detail=detail,.count=count};
    for (int i=0;i<count;i++) box->buttons[i]=buttons[i];
    a->pointer_button=0;
    v->moving=v->drop=v->dragging=0;
    // Letters need a fresh key press, so a held key cannot answer the dialog.
    bool armed=false;
    int answer=-1;
    draw(v);
    while (answer<0) {
        SDL_Event event;
        if (!next_event(a,&event)) { answer=0; break; }
        switch (event.type) {
        case SDL_EVENT_KEY_DOWN: {
            SDL_Keymod mods=event.key.mod;
            armed=!event.key.repeat && !(mods & (SDL_KMOD_CTRL|SDL_KMOD_ALT|SDL_KMOD_GUI));
            if (event.key.repeat) break;
            SDL_Keycode code=event.key.key;
            if (code==SDLK_ESCAPE) answer=0;
            else if (code==SDLK_RETURN || code==SDLK_KP_ENTER) answer=box->selected;
            else if (code==SDLK_LEFT || (code==SDLK_TAB && (mods & SDL_KMOD_SHIFT)))
                box->selected=(box->selected+count-1)%count;
            else if (code==SDLK_RIGHT || code==SDLK_TAB)
                box->selected=(box->selected+1)%count;
            break;
        }
        case SDL_EVENT_TEXT_INPUT:
            for (int i=0;armed && i<count;i++)
                if (SDL_tolower((unsigned char)event.text.text[0])==
                    SDL_tolower((unsigned char)buttons[i][0])) answer=i;
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            for (int i=0;event.button.button==SDL_BUTTON_LEFT && i<count;i++) {
                Rect r=box->boxes[i];
                if (event.button.x>=r.x && event.button.x<r.x+r.w &&
                    event.button.y>=r.y && event.button.y<r.y+r.h) answer=i;
            }
            break;
        case SDL_EVENT_MOUSE_MOTION: continue;
        // Quit events are swallowed: closing a window can send two in a row.
        default: break;
        }
        draw(v);
    }
    *box=(Dialog){0};
    return answer;
}

static bool save(App *a,const char *path) {
    if (panel(a)->kind!=PANEL_EDITOR) return false;
    Document *doc=&panel(a)->editor.doc;
    char *temp=NULL;
    if (SDL_asprintf(&temp,"%s.ge-%llu.tmp",path,(unsigned long long)SDL_GetTicksNS())<0) {
        error(a,"Out of memory. File was not saved.");
        return false;
    }
    bool written=SDL_SaveFile(temp,doc->bytes,doc->length);
#ifndef _WIN32
    struct stat info;
    if (written && stat(path,&info)==0 && chmod(temp,info.st_mode & 0777)!=0) {
        SDL_SetError("%s",strerror(errno));
        written=false;
    }
#endif
    bool ok=written && SDL_RenamePath(temp,path);
    if (!ok) {
        error(a,SDL_GetError());
        SDL_RemovePath(temp);
    } else {
        if (path!=panel(a)->path) {
            SDL_free(panel(a)->path);
            panel(a)->path=SDL_strdup(path);
        }
        title(a);
        doc->dirty=false;
        panel(a)->editor.saved=panel(a)->editor.current;
        panel(a)->editor.joining=false;
        saved_file(a,panel(a));
    }
    SDL_free(temp);
    return ok;
}

// True when the focused panel can be closed or replaced.
static bool discard(App *a) {
    Panel *p=panel(a);
    if (!p->editor.doc.dirty) return true;
    static const char *const buttons[]={"Cancel","Discard","Save"};
    char detail[1024];
    SDL_snprintf(detail,sizeof detail,"%s (tab %d, pane %d)",
        p->path ? p->path : "Untitled",a->ws.active+1,page(a)->layout.focus+1);
    int answer=ask(a,"Unsaved changes",detail,buttons,p->path ? 3 : 2);
    return answer==2 ? save(a,p->path) : answer==1;
}

static void destroy_panel(Panel *p) {
    if (p->kind==PANEL_EXPLORER) clear_explorer(&p->explorer);
    if (p->kind==PANEL_TERMINAL) terminal_close(p->terminal);
    if (p->kind==PANEL_IMAGE) SDL_DestroyTexture(p->image.texture);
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
    // A pane left behind goes back to its resting mode, as files return to Normal:
    // a terminal to typing, an explorer without its Visual range.
    if (old->kind==PANEL_TERMINAL) terminal_browse(old->terminal,false);
    if (old->kind==PANEL_EXPLORER) old->explorer.range=0;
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

static bool read_panel(App *a, Panel *next, const char *path) {
    SDL_PathInfo info;
    if (SDL_GetPathInfo(path,&info) && info.type==SDL_PATHTYPE_DIRECTORY) {
        next->kind=PANEL_EXPLORER;
        return browse(&next->explorer,path);
    }
    if (picture(path)) {
        next->kind=PANEL_IMAGE;
        next->image.texture=load_picture(a->view.renderer,path);
        return next->image.texture!=NULL;
    }

    size_t n=0;
    char *data=SDL_LoadFile(path,&n);
    if (!data) return false;
    bool ok=init_editor(&next->editor,data,n);
    SDL_free(data);
    if (!ok) return SDL_SetError("Could not open this file as text.");
    return true;
}

typedef enum { OPEN_HERE, OPEN_RIGHT, OPEN_TAB } OpenTarget;

static bool open_target(App *a, const char *path, OpenTarget target) {
    Page *pg=page(a);
    Tab *tab=&pg->layout;
    if (target==OPEN_RIGHT && (tab->count==MAX_PANES || tab->boxes[tab->focus].w<148)) {
        error(a,"No space for another pane.");
        return false;
    }
    if (target==OPEN_TAB && a->ws.count==MAX_TABS) {
        error(a,"All nine tabs are open.");
        return false;
    }
    Panel next={0};
    next.path=SDL_strdup(path);
    if (!next.path || !read_panel(a,&next,path)) {
        error(a,SDL_GetError());
        destroy_panel(&next);
        return false;
    }
    if (next.kind==PANEL_EXPLORER) {
        SDL_free(next.path);
        next.path=NULL;
    }
    Panel *source=panel(a);
    if (target==OPEN_RIGHT) split(tab,false);
    if (target==OPEN_TAB) {
        a->ws.active=a->ws.count++;
        page(a)->layout.count=1;
    }
    Panel *current=panel(a);
    source->editor.joining=false;
    next.editor.reg=source->editor.reg;
    next.editor.linewise=source->editor.linewise;
    source->editor.reg=NULL;
    destroy_panel(current);
    *current=next;
    a->view.dragging=0;
    a->view.sequence[0]=0;
    a->view.modal=(Modal){0};
    title(a);
    return true;
}

static bool load(App *a,const char *path) {
    return open_target(a,path,OPEN_HERE);
}


static void type_text(App *a, const char *text) {
    if (!insert(&panel(a)->editor,text)) error(a,"Out of memory. Change was not applied.");
}

static bool reload_map(App *a) {
    const char *base=SDL_GetBasePath();
    char *path=NULL;
    if (!base || SDL_asprintf(&path,"%sinit.lua",base)<0) {
        error(a,SDL_GetError());
        return false;
    }
    size_t length;
    char *source=SDL_LoadFile(path,&length);
    SDL_free(path);
    if (!source) {
        error(a,"Could not read init.lua beside the executable.");
        return false;
    }
    Keymap next;
    char detail[1024];
    bool ok=load_config(&next,source,length,base,detail,sizeof detail,lua_api,a);
    SDL_free(source);
    if (!ok) {
        error(a,detail);
        return false;
    }
    if (!set_font(&a->view,next.font,next.font_size)) {
        char message[1200];
        SDL_snprintf(message,sizeof message,"Font could not be loaded: %s\n%s",next.font,SDL_GetError());
        error(a,message);
        if (a->view.font || !set_font(&a->view,"auto",16)) {
            free_config(&next);
            return false;
        }
        next.font[0]=0;
        next.font_size=16;
    }
    if (!backdrop_set(&a->view.backdrop,a->view.renderer,&next.wallpaper)) error(a,SDL_GetError());
    // The old init.lua's functions go with it.
    free_config(&a->map);
    a->map=next;
    a->view.theme=next.theme;
    SDL_SetWindowBordered(a->window,!next.borderless);
    a->view.sequence[0]=0;
    return true;
}

// Remember a position in the focused file before leaving it.
static bool push_jump(App *a,size_t pos) {
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR) return false;
    while (a->jump_count>a->jump_at) SDL_free(a->jumps[--a->jump_count].path);
    Jump *last=a->jump_count ? &a->jumps[a->jump_count-1] : NULL;
    if (last && last->pos==pos && (last->path && p->path ? !strcmp(last->path,p->path) : last->path==p->path))
        return true;
    if (a->jump_count==MAX_JUMPS) {
        SDL_free(a->jumps[0].path);
        memmove(a->jumps,a->jumps+1,(MAX_JUMPS-1)*sizeof *a->jumps);
        a->jump_count--;
    }
    a->jumps[a->jump_count++]=(Jump){p->path ? SDL_strdup(p->path) : NULL,pos};
    a->jump_at=a->jump_count;
    return true;
}

// Show a file: where it is already open, or in this pane.
static bool show_file(App *a,const char *path) {
    Panel *old=panel(a);
    if (old->kind==PANEL_EDITOR && (path ? same_path(path,old->path) : !old->path)) return true;
    for (int i=0;path && i<a->ws.count;i++) {
        Page *pg=&a->ws.pages[(a->ws.active+i)%a->ws.count];
        for (int j=0;j<pg->layout.count;j++) {
            if (pg->panels[j].kind!=PANEL_EDITOR || !same_path(path,pg->panels[j].path)) continue;
            a->ws.active=(int)(pg-a->ws.pages);
            pg->layout.focus=j;
            changed_focus(a,old);
            return true;
        }
    }
    return path && discard(a) && load(a,path);
}

static void go_jump(App *a,bool back) {
    int from=a->jump_at;
    if (back && from==a->jump_count) {
        // Save where we are, so going forward can return here.
        if (push_jump(a,panel(a)->editor.caret.cursor)) from=a->jump_count-1;
    }
    int to=back ? from-1 : from+1;
    if (to<0 || to>=a->jump_count) {
        a->jump_at=SDL_min(from,a->jump_count);
        SDL_strlcpy(a->view.hint,back ? "No earlier position" : "No later position",sizeof a->view.hint);
        return;
    }
    a->jump_at=to;
    if (!show_file(a,a->jumps[to].path)) return;
    Editor *e=&panel(a)->editor;
    size_t pos=SDL_min(a->jumps[to].pos,e->doc.length);
    while (pos && (e->doc.bytes[pos]&0xc0)==0x80) pos--;
    e->caret.cursor=pos;
    a->view.modal=(Modal){0};
    normalize(&a->view.modal,e);
}

static void accept_search(App *a,OpenTarget target) {
    Search *s=&a->view.search;
    Editor *e=&panel(a)->editor;
    if (s->mode==FIND_TEXT && s->terminal) {
        if (!s->found) return;
        // Keep the search for n and N.
        SDL_strlcpy(s->terminal->query,s->query,sizeof s->terminal->query);
        s->terminal->backward=s->reverse;
    } else if (s->mode==FIND_TEXT) {
        if (!s->found) return;
        push_jump(a,s->origin.cursor);
        e->backward=s->reverse;
        SDL_strlcpy(e->query,s->query,sizeof e->query);
    } else {
        if (s->selected>=SDL_GetAtomicInt(&s->count)) return;
        Match *hit=&s->hits[s->selected];
        if (target==OPEN_HERE && !discard(a)) return;
        push_jump(a,e->caret.cursor);
        if (!open_target(a,hit->path,target)) return;
        e=&panel(a)->editor;
        if (hit->line && panel(a)->kind==PANEL_EDITOR) {
            SDL_strlcpy(e->query,s->query,sizeof e->query);
            e->backward=false;
            // Grep ignores case for lower-case queries, so trust where it found the match.
            if (hit->offset<e->doc.length) e->caret.cursor=hit->offset;
            else find_match(e,s->query,false,true);
        }
    }
    search_reset(s);
}

// Comma-separated key tokens form a sequence. Exact bindings win.
static Command sequence_key(App *a, Scope scope, Mode mode, const char *name, Command cmd, bool *consumed) {
    View *v=&a->view;
    bool continued=*v->sequence!=0;
    if (!continued && cmd!=NONE) return cmd;
    char keys[48];
    int n=SDL_snprintf(keys,sizeof keys,"%s%s%s",v->sequence,continued ? "," : "",name);
    v->sequence[0]=0;
    *consumed=continued;
    if (n<0 || n>=(int)sizeof keys-1) return NONE;
    cmd=lookup(&a->map,scope,mode,keys);
    if (cmd!=NONE) { *consumed=false; return cmd; }
    for (int i=0;i<a->map.count;i++) {
        Binding *b=&a->map.entries[i];
        if (b->scope!=S_GLOBAL && b->scope!=scope) continue;
        if (b->mode!=ANY && b->mode!=mode) continue;
        if (!strncmp(b->key,keys,n) && b->key[n]==',') {
            SDL_strlcpy(v->sequence,keys,sizeof v->sequence);
            *consumed=true;
            break;
        }
    }
    return NONE;
}

// A second explorer starts in the same folder, ready for moving files between panes.
static bool start_panel(Panel *p,Command cmd,const Panel *from) {
    if (cmd==EXPLORER) {
        if (!browse(&p->explorer,from->kind==PANEL_EXPLORER ? from->explorer.dir : NULL)) return false;
        p->kind=PANEL_EXPLORER;
    } else if (cmd==TERMINAL) {
        p->terminal=terminal_open(80,24);
        if (!p->terminal) return false;
        p->kind=PANEL_TERMINAL;
    } else if (!init_editor(&p->editor,"",0)) return false;
    return true;
}


// Copy or cut the selection, or the whole line when nothing is selected.
static void copy_editor(App *a,bool cut) {
    Modal *m=&a->view.modal;
    Editor *e=&panel(a)->editor;
    bool visual=m->mode==VISUAL || m->mode==LINES;
    size_t lo,hi;
    selection(m,e,&lo,&hi);
    if (!visual) {
        lo=line_start(&e->doc,lo);
        hi=line_end(&e->doc,hi);
    }
    char *text=SDL_strndup(e->doc.bytes+lo,hi-lo);
    bool ok=text && SDL_SetClipboardText(text);
    SDL_free(text);
    if (!ok) { error(a,SDL_GetError()); return; }
    if (cut) {
        Mode before=m->mode;
        m->pending=NONE;
        m->count=m->prefix=0;
        // Without a selection this is the two-key "delete line".
        ok=execute(m,e,DELETE_OP) && (visual || execute(m,e,DELETE_OP));
        if (before==INSERT) m->mode=INSERT;
        if (!ok) { error(a,"Out of memory."); return; }
    }
    SDL_snprintf(a->view.hint,sizeof a->view.hint,"%s %s",visual ? "Selection" : "Line",cut ? "cut" : "copied");
}

// Text from the clipboard. Copied files become their paths, quoted for a terminal when needed.
static char *clipboard_text(bool quote) {
    char *text=SDL_GetClipboardText();
    if (text && *text) return text;
    SDL_free(text);
    FileList files;
    if (!files_from_os(&files)) return NULL;
    size_t length=1;
    for (int i=0;i<files.count;i++) length+=strlen(files.paths[i])+3;
    text=SDL_calloc(1,length);
    for (int i=0;text && i<files.count;i++) {
        const char *mark=quote && strchr(files.paths[i],' ') ? "\"" : "";
        size_t n=strlen(text);
        SDL_snprintf(text+n,length-n,"%s%s%s%s",i ? (quote ? " " : "\n") : "",mark,files.paths[i],mark);
    }
    free_files(&files);
    return text;
}

static void zoom(App *a,Command cmd) {
    Panel *current=panel(a);
    if (current->kind==PANEL_IMAGE && !a->view.search.mode && !a->view.shell.editing) {
        Tab *tab=&page(a)->layout;
        zoom_image(&a->view,&current->image,tab->boxes[tab->focus],cmd);
        return;
    }
    int size=cmd==ZOOM_RESET ? a->map.font_size : a->view.size+(cmd==ZOOM_IN ? 1 : -1);
    size=SDL_clamp(size,8,48);
    if (size!=a->view.size && !set_font(&a->view,a->map.font,size)) error(a,SDL_GetError());
}

static bool entry_name_valid(const char *name) {
    if (!*name || !strcmp(name,".") || !strcmp(name,"..") || strpbrk(name,"/\\")) return false;
    for (const unsigned char *p=(const unsigned char *)name;*p;p++)
        if (*p<32) return false;
#ifdef _WIN32
    size_t length=strlen(name);
    if (strpbrk(name,"<>:\"|?*") || name[length-1]=='.' || name[length-1]==' ') return false;
    size_t stem=strcspn(name,".");
    static const char *devices[]={"CON","PRN","AUX","NUL","CONIN$","CONOUT$"};
    for (size_t i=0;i<SDL_arraysize(devices);i++)
        if (stem==strlen(devices[i]) && !SDL_strncasecmp(name,devices[i],stem)) return false;
    if (stem==4 && name[3]>='0' && name[3]<='9' &&
        (!SDL_strncasecmp(name,"COM",3) || !SDL_strncasecmp(name,"LPT",3))) return false;
#endif
    return true;
}

// A panel showing a file that is about to move or be deleted, or something inside it.
typedef struct { Panel *panel; int item; char *below; } OpenPanel;

static int find_open(App *a,const FileList *files,OpenPanel *open) {
    int count=0;
    for (int i=0;i<a->ws.count;i++) {
        Page *pg=&a->ws.pages[i];
        for (int j=0;j<pg->layout.count;j++) {
            Panel *p=&pg->panels[j];
            bool listing=p->kind==PANEL_EXPLORER;
            const char *path=listing ? p->explorer.dir : p->path;
            for (int k=0;path && k<files->count;k++) {
                char *below=path_below(files->paths[k],path);
                if (!below && !listing && same_path(files->paths[k],path)) below=SDL_strdup("");
                if (!below) continue;
                open[count++]=(OpenPanel){p,k,below};
                break;
            }
        }
    }
    return count;
}

// Point open panels at the new paths. An empty path means the item was deleted.
static void follow_files(App *a,OpenPanel *open,int count,char *const *results,const char *fallback) {
    for (int i=0;i<count;i++) {
        Panel *p=open[i].panel;
        const char *now=results[open[i].item];
        char *path=NULL;
        if (now && *now && SDL_asprintf(&path,"%s%s",now,open[i].below)<0) error(a,"Out of memory.");
        SDL_free(open[i].below);
        if (!now || (*now && !path)) continue;
        if (p->kind==PANEL_EXPLORER) {
            if (!browse(&p->explorer,path ? path : fallback)) error(a,SDL_GetError());
            SDL_free(path);
        } else {
            SDL_free(p->path);
            p->path=path;
            if (!path && p->kind==PANEL_EDITOR) p->editor.doc.dirty=true;
        }
    }
}

static void refresh_explorers(App *a) {
    for (int i=0;i<a->ws.count;i++) {
        Page *pg=&a->ws.pages[i];
        for (int j=0;j<pg->layout.count;j++) {
            Panel *p=&pg->panels[j];
            if (p->kind==PANEL_EXPLORER && !browse(&p->explorer,p->explorer.dir)) error(a,SDL_GetError());
        }
    }
}

// Wait for a file job, offering Cancel once it takes long enough to notice.
static void wait_for_job(App *a,FileJob *job,const char *heading) {
    SDL_Thread *thread=SDL_CreateThread(run_file_job,"ge-files",job);
    if (!thread) { run_file_job(job); return; }
    Uint64 start=SDL_GetTicks();
    while (!SDL_GetAtomicInt(&job->done) && SDL_GetTicks()-start<200) SDL_Delay(2);
    if (!SDL_GetAtomicInt(&job->done)) {
        View *v=&a->view;
        char detail[64];
        v->dialog=(Dialog){.heading=heading,.detail=detail,.buttons={"Cancel"},.count=1};
        a->pointer_button=0;
        v->moving=v->drop=v->dragging=0;
        while (!SDL_GetAtomicInt(&job->done)) {
            SDL_Event event;
            bool stop=false;
            int files=SDL_GetAtomicInt(&job->progress);
            SDL_snprintf(detail,sizeof detail,"%d file%s done",files,files==1 ? "" : "s");
            background(a);
            draw(v);
            SDL_Delay(16);
            while (SDL_PollEvent(&event)) {
                if (event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat)
                    stop=event.key.key==SDLK_ESCAPE || event.key.key==SDLK_RETURN;
                if (event.type==SDL_EVENT_MOUSE_BUTTON_DOWN) {
                    Rect r=v->dialog.boxes[0];
                    stop=event.button.x>=r.x && event.button.x<r.x+r.w &&
                         event.button.y>=r.y && event.button.y<r.y+r.h;
                }
                if (stop) SDL_SetAtomicInt(&job->cancel,1);
            }
        }
        v->dialog=(Dialog){0};
    }
    SDL_WaitThread(thread,NULL);
}

// Returns true when every file was handled.
static bool run_files(App *a,const FileList *files,const char *dir,JobKind kind,bool replace) {
    static const char *const headings[]={"Copying files","Moving files","Deleting files"};
    static const char *const verbs[]={"copied here","moved","deleted"};
    Explorer *x=&panel(a)->explorer;
    char *target=SDL_strdup(dir);
    char **results=SDL_calloc(files->count,sizeof *results);
    if (!target || !results) {
        SDL_free(target);
        SDL_free(results);
        error(a,"Out of memory.");
        return false;
    }
    OpenPanel open[MAX_TABS*MAX_PANES];
    int affected=kind==JOB_COPY ? 0 : find_open(a,files,open);
    FileJob job={.kind=kind,.replace=replace,.files=files,.dir=target,.results=results};
    wait_for_job(a,&job,headings[kind]);

    // An editor whose file was replaced still holds the old text, so mark it unsaved.
    for (int i=0;replace && i<a->ws.count;i++)
        for (int j=0;j<a->ws.pages[i].layout.count;j++) {
            Panel *p=&a->ws.pages[i].panels[j];
            for (int k=0;p->kind==PANEL_EDITOR && p->path && k<files->count;k++)
                if (same_path(results[k],p->path)) p->editor.doc.dirty=true;
        }
    follow_files(a,open,affected,results,target);
    clear_marks(x);
    refresh_explorers(a);

    int finished=0;
    const char *first=NULL;
    for (int i=0;i<files->count;i++) {
        if (!results[i]) continue;
        finished++;
        if (!first) first=results[i];
    }
    if (first && *first && !strcmp(target,x->dir)) select_name(x,base_name(first));
    if (finished) SDL_snprintf(a->view.hint,sizeof a->view.hint,"%d item%s %s",
                               finished,finished==1 ? "" : "s",verbs[kind]);
    if (*job.error) error(a,job.error);
    for (int i=0;i<files->count;i++) SDL_free(results[i]);
    SDL_free(results);
    SDL_free(target);
    return !*job.error;
}

// Ask about names already taken in dir, then copy or move.
static bool transfer_files(App *a,const FileList *files,const char *dir) {
    int clashes=0;
    bool folders=false;
    const char *example=NULL;
    for (int i=0;i<files->count;i++) {
        char *to=NULL;
        if (SDL_asprintf(&to,"%s%s",dir,base_name(files->paths[i]))<0) return false;
        if (path_exists(to) && !same_path(files->paths[i],to)) {
            SDL_PathInfo from={0}, old={0};
            SDL_GetPathInfo(files->paths[i],&from);
            SDL_GetPathInfo(to,&old);
            folders=folders || from.type!=SDL_PATHTYPE_FILE || old.type!=SDL_PATHTYPE_FILE;
            if (!clashes++) example=base_name(files->paths[i]);
        }
        SDL_free(to);
    }
    int answer=1;
    if (clashes) {
        static const char *const buttons[]={"Cancel","Keep both","Replace"};
        char detail[1024];
        if (clashes==1) SDL_snprintf(detail,sizeof detail,"%s is already in this folder.",example);
        else SDL_snprintf(detail,sizeof detail,"%s and %d more are already in this folder.",example,clashes-1);
        // Replacing a whole folder would lose files that exist only in the old one.
        answer=ask(a,"Name already in use",detail,buttons,folders ? 2 : 3);
        if (!answer) return false;
    }
    return run_files(a,files,dir,files->cut ? JOB_MOVE : JOB_COPY,answer==2);
}

static void paste_files(App *a,bool os) {
    FileList *clip=&a->view.clip, outside={0};
    Explorer *x=&panel(a)->explorer;
    if (os) {
        if (!files_from_os(&outside)) { error(a,SDL_GetError()); return; }
        bool done=transfer_files(a,&outside,x->dir);
        if (done && outside.cut) clear_os_files();
        free_files(&outside);
        return;
    }
    if (!clip->count) { error(a,"Nothing to paste. Copy or cut some files first."); return; }
    transfer_files(a,clip,x->dir);
    if (!clip->cut) return;
    // Files that have moved away cannot be pasted again.
    int left=0;
    for (int i=0;i<clip->count;i++) {
        if (path_exists(clip->paths[i])) clip->paths[left++]=clip->paths[i];
        else SDL_free(clip->paths[i]);
    }
    clip->count=left;
    if (!left) free_files(clip);
}

// The files a pane stands for: an explorer's selection, or the image on show.
static bool pane_files(Panel *p,FileList *out) {
    if (p->kind==PANEL_EXPLORER) return chosen_files(&p->explorer,out);
    *out=(FileList){0};
    if (!p->path || !(out->paths=SDL_calloc(1,sizeof *out->paths))) return false;
    bool relative=p->path[0]!='/' && p->path[0]!='\\' && p->path[1]!=':';
    char *here=relative ? SDL_GetCurrentDirectory() : NULL;
    SDL_asprintf(&out->paths[0],"%s%s",here ? here : "",p->path);
    SDL_free(here);
    if (out->paths[0]) out->count=1;
    else free_files(out);
    return out->count>0;
}

static void take_files(App *a,Command cmd) {
    View *v=&a->view;
    FileList files;
    if (!pane_files(panel(a),&files)) return;
    files.cut=cmd==CUT || cmd==CUT_OS;
    char what[80];
    if (files.count==1) SDL_snprintf(what,sizeof what,"%s",base_name(files.paths[0]));
    else SDL_snprintf(what,sizeof what,"%d items",files.count);
    bool ok=true;
    if (cmd==COPY_PATH) {
        size_t length=1;
        for (int i=0;i<files.count;i++) length+=strlen(files.paths[i])+1;
        char *text=SDL_calloc(1,length);
        for (int i=0;text && i<files.count;i++) {
            if (i) SDL_strlcat(text,"\n",length);
            SDL_strlcat(text,files.paths[i],length);
        }
#ifdef _WIN32
        for (char *p=text;p && *p;p++) if (*p=='/') *p='\\';
#endif
        ok=text && SDL_SetClipboardText(text);
        SDL_free(text);
    } else if (cmd==COPY_OS || cmd==CUT_OS) ok=files_to_os(&files);
    else {
        free_files(&v->clip);
        v->clip=files;
        files=(FileList){0};
    }
    free_files(&files);
    if (!ok) { error(a,SDL_GetError()); return; }
    if (panel(a)->kind==PANEL_EXPLORER) clear_marks(&panel(a)->explorer);
    const char *done=cmd==COPY_PATH ? "path copied" : cmd==COPY_OS ? "copied for other apps" :
                     cmd==CUT_OS ? "cut for other apps" : cmd==CUT ? "cut" : "copied";
    SDL_snprintf(v->hint,sizeof v->hint,"%s %s",what,done);
}

static void delete_files(App *a) {
    Explorer *x=&panel(a)->explorer;
    FileList files;
    if (!chosen_files(x,&files)) { error(a,"Nothing to delete."); return; }
    char detail[1024]="";
    for (int i=0;i<files.count && i<5;i++) {
        SDL_PathInfo info;
        bool folder=SDL_GetPathInfo(files.paths[i],&info) && info.type==SDL_PATHTYPE_DIRECTORY;
        size_t n=strlen(detail);
        SDL_snprintf(detail+n,sizeof detail-n,"%s%.150s%s",i ? "\n" : "",base_name(files.paths[i]),
                     folder ? " (folder and everything in it)" : "");
    }
    size_t n=strlen(detail);
    if (files.count>5) SDL_snprintf(detail+n,sizeof detail-n,"\nand %d more",files.count-5);
    static const char *const buttons[]={"Cancel","Delete"};
#ifdef _WIN32
    const char *heading="Move to the Recycle Bin?";
#else
    const char *heading="Permanently delete?";
#endif
    if (ask(a,heading,detail,buttons,2)==1) run_files(a,&files,x->dir,JOB_DELETE,false);
    free_files(&files);
}

// Create a file or folder, or rename the current entry.
static void finish_file_action(App *a,FileAction action) {
    Explorer *x=&panel(a)->explorer;
    const char *name=a->view.entry_name;
    bool renaming=action==ENTRY_FILE_RENAME;
    if (renaming && !x->count) { error(a,"Nothing to rename."); return; }
    if (!entry_name_valid(name)) { error(a,"Enter a valid name in this directory."); return; }
    const char *oldname=renaming ? visible_entry(x,x->selected).name : NULL;
    if (renaming && !strcmp(name,oldname)) { a->view.file_action=ENTRY_FILE_IDLE; return; }
    char *dest=NULL, *source=NULL;
    if (SDL_asprintf(&dest,"%s%s",x->dir,name)<0 ||
        (renaming && SDL_asprintf(&source,"%s%s",x->dir,oldname)<0)) {
        SDL_free(dest);
        error(a,"Out of memory.");
        return;
    }
    OpenPanel open[MAX_TABS*MAX_PANES];
    FileList files={.paths=&source,.count=1};
    int affected=renaming ? find_open(a,&files,open) : 0;
    char *unchanged=NULL;
    bool ok=change_entry(action,source,dest);
    if (!ok) error(a,SDL_GetError());
    follow_files(a,open,affected,ok ? &dest : &unchanged,x->dir);
    if (ok) {
        a->view.file_action=ENTRY_FILE_IDLE;
        refresh_explorers(a);
        select_name(x,name);
    }
    SDL_free(dest);
    SDL_free(source);
}

static char *file_part(char *path) {
    char *name=path;
    for (char *p=path;*p;p++) if (*p=='/' || *p=='\\') name=p+1;
    return name;
}

static void open_prompt(View *v,FileAction action,const char *text) {
    SDL_strlcpy(v->entry_name,text,sizeof v->entry_name);
    v->entry_cursor=v->entry_anchor=strlen(v->entry_name);
    v->file_action=action;
}

// Select the final name without its extension, so typing replaces only that part.
static void select_stem(View *v,bool folder) {
    char *name=file_part(v->entry_name), *dot=strrchr(name,'.');
    v->entry_anchor=(size_t)(name-v->entry_name);
    v->entry_cursor=!folder && dot && dot!=name ? (size_t)(dot-v->entry_name) : strlen(v->entry_name);
}

static void explorer_command(App *a,Command cmd,unsigned count);

static void filename_key(App *a,const char *text,Command cmd) {
    View *v=&a->view;
    Explorer *x=&panel(a)->explorer;
    bool filtering=v->file_action==ENTRY_FILTER;
    bool choosing=v->file_action==ENTRY_OPEN || v->file_action==ENTRY_SAVE || v->file_action==ENTRY_MOVE;
    switch (text ? NONE : cmd) {
    case ESCAPE:
        if (filtering) filter_entries(x,x->filter);
        v->file_action=ENTRY_FILE_IDLE;
        return;
    case ACCEPT:
        if (filtering) {
            SDL_strlcpy(x->filter,v->entry_name,sizeof x->filter);
            v->file_action=ENTRY_FILE_IDLE;
        } else if (choosing) finish_path(a);
        else finish_file_action(a,v->file_action);
        return;
    case TAB_CHAR:
        if (choosing) complete_path(v);
        return;
    // While filtering, the same keys as the search box pick and open entries.
    case MOVE_UP: case MOVE_DOWN:
        if (filtering) explorer_command(a,cmd,1);
        return;
    case ACCEPT_RIGHT: case ACCEPT_TAB:
        if (!filtering) return;
        SDL_strlcpy(x->filter,v->entry_name,sizeof x->filter);
        v->file_action=ENTRY_FILE_IDLE;
        explorer_command(a,cmd,0);
        return;
    case PASTE: {
        char *clip=SDL_GetClipboardText();
        if (clip) {
            clip[strcspn(clip,"\r\n")]=0;
            if (*clip) filename_key(a,clip,NONE);
            SDL_free(clip);
        }
        return;
    }
    default: break;
    }
    size_t capacity=filtering ? sizeof x->filter : sizeof v->entry_name;
    if (edit_line(v->entry_name,capacity,&v->entry_cursor,&v->entry_anchor,text,cmd)>0 && filtering)
        filter_entries(x,v->entry_name);
}

static char *resolve_path(const char *path) {
    if (path[0]=='~' && (!path[1] || path[1]=='/' || path[1]=='\\')) {
        const char *home=SDL_GetUserFolder(SDL_FOLDER_HOME);
        char *full=NULL;
        if (home && SDL_asprintf(&full,"%s%s",home,path+(path[1] ? 2 : 1))>=0) return full;
    }
    return SDL_strdup(path);
}

static void prompt_path(App *a,FileAction action) {
    View *v=&a->view;
    Panel *p=panel(a);
    const char *seed=p->kind==PANEL_EXPLORER ? p->explorer.dir : p->path ? p->path : "";
    open_prompt(v,action,seed);
    if (action==ENTRY_OPEN) {
        *file_part(v->entry_name)=0;
        v->entry_cursor=v->entry_anchor=strlen(v->entry_name);
    } else select_stem(v,false);
}

// Extend the typed name to the longest prefix shared by all matches.
static void complete_path(View *v) {
    char *name=file_part(v->entry_name);
    size_t before=(size_t)(name-v->entry_name), typed=strlen(name), common=0;
    char *part=SDL_strndup(v->entry_name,before);
    char *dir=part ? resolve_path(part) : NULL;
    Explorer list={0};
    bool ok=dir && browse(&list,dir);
    SDL_free(part);
    SDL_free(dir);
    if (!ok) return;
    const char *match=NULL;
    bool folder=false;
    int found=0;
    for (int i=0;i<list.total;i++) {
        Entry item=list.entries[i];
        if (SDL_strncasecmp(item.name,name,typed)) continue;
        if (!found++) {
            match=item.name;
            common=strlen(match);
            folder=item.directory;
        } else {
            size_t n=0;
            while (n<common && match[n]==item.name[n]) n++;
            common=n;
        }
    }
    if (found) {
        while (common && (match[common]&0xc0)==0x80) common--;
        if (common>=typed && before+common+2<=sizeof v->entry_name) {
            memcpy(name,match,common);
            if (found==1 && folder) name[common++]='/';
            name[common]=0;
            v->entry_cursor=v->entry_anchor=before+common;
        }
    }
    clear_explorer(&list);
}

// Offer another explorer's folder in this tab as the destination, if there is one.
static void prompt_move(App *a) {
    Explorer *x=&panel(a)->explorer;
    Page *pg=page(a);
    const char *seed=x->dir;
    if (!x->count) { error(a,"Nothing to move."); return; }
    for (int i=0;i<pg->layout.count;i++) {
        Panel *p=&pg->panels[i];
        if (p->kind==PANEL_EXPLORER && strcmp(p->explorer.dir,x->dir)) { seed=p->explorer.dir; break; }
    }
    open_prompt(&a->view,ENTRY_MOVE,seed);
}

static void finish_move(App *a) {
    View *v=&a->view;
    Explorer *x=&panel(a)->explorer;
    char *path=resolve_path(v->entry_name), *dir=NULL;
    SDL_PathInfo info;
    if (path && *path) {
        bool relative=path[0]!='/' && path[0]!='\\' && path[1]!=':';
        char last=path[strlen(path)-1];
        SDL_asprintf(&dir,"%s%s%s",relative ? x->dir : "",path,last=='/' || last=='\\' ? "" : "/");
    }
    FileList files={0};
    if (!dir || !SDL_GetPathInfo(dir,&info) || info.type!=SDL_PATHTYPE_DIRECTORY)
        error(a,"That folder does not exist.");
    else if (chosen_files(x,&files)) {
        files.cut=true;
        v->file_action=ENTRY_FILE_IDLE;
        transfer_files(a,&files,dir);
    }
    free_files(&files);
    SDL_free(path);
    SDL_free(dir);
}

static void finish_path(App *a) {
    View *v=&a->view;
    if (!*v->entry_name) return;
    if (v->file_action==ENTRY_MOVE) { finish_move(a); return; }
    char *path=resolve_path(v->entry_name);
    if (!path) { error(a,"Out of memory."); return; }
    bool done=false;
    if (v->file_action==ENTRY_OPEN && discard(a)) {
        push_jump(a,panel(a)->editor.caret.cursor);
        done=load(a,path);
    } else if (v->file_action==ENTRY_OPEN) done=false;
    else {
        static const char *const buttons[]={"Cancel","Overwrite"};
        SDL_PathInfo info;
        bool exists=SDL_GetPathInfo(path,&info);
        if (exists && info.type==SDL_PATHTYPE_DIRECTORY) error(a,"That is a folder. Add a file name.");
        else if (!exists || same_path(path,panel(a)->path) ||
                 ask(a,"Overwrite this file?",path,buttons,2)==1) done=save(a,path);
    }
    if (done) v->file_action=ENTRY_FILE_IDLE;
    SDL_free(path);
}

static Scope input_scope(const View *v,PanelKind kind) {
    if (v->file_action==ENTRY_FILTER) return S_FILTER;
    if (v->file_action) return S_FILENAME;
    if (v->search.mode) return S_SEARCH;
    if (v->shell.editing) return S_COMMAND;
    switch (kind) {
    case PANEL_EXPLORER: return S_EXPLORER;
    case PANEL_IMAGE: return S_IMAGE;
    case PANEL_TERMINAL: return S_TERMINAL;
    default: return S_FILE;
    }
}

// Text boxes are always typed into; panes are in whatever mode they are in.
static Mode input_mode(const View *v,Scope scope,const Panel *p) {
    if (scope==S_SEARCH || scope==S_COMMAND || scope==S_FILENAME || scope==S_FILTER) return INSERT;
    Mode mode=pane_mode(v,p);
    return mode==LINES ? VISUAL : mode;
}
static void explorer_command(App *a,Command cmd,unsigned count) {
    Tab *t=&page(a)->layout;
    OpenTarget target=cmd==ACCEPT_RIGHT ? OPEN_RIGHT : cmd==ACCEPT_TAB ? OPEN_TAB : OPEN_HERE;
    int rows=explorer_rows(&a->view,t->boxes[t->focus]);
    Explorer *x=&panel(a)->explorer;
    // Moves that depend on the view work as they do in files.
    int last=SDL_max(0,x->count-rows), margin=SDL_clamp(a->map.scroll_margin,0,(rows-1)/2);
    switch (cmd) {
    case SCREEN_TOP: case SCREEN_BOTTOM: {
        int at=cmd==SCREEN_TOP ? x->top+(x->top>0 ? margin : 0) : x->top+rows-1-(x->top<last ? margin : 0);
        if (x->count) x->selected=SDL_clamp(at,0,x->count-1);
        return;
    }
    case CENTER_VIEW: x->top=SDL_clamp(x->selected-rows/2,0,last); return;
    case TOP_OF_FILE: cmd=FIRST_LINE; count=0; break;
    case END_OF_FILE: cmd=LAST_LINE; count=0; break;
    default: break;
    }
    char *path=explorer_action(x,cmd,count,rows);
    // Half pages centre the selection, as they do in files.
    if ((cmd==HALF_DOWN || cmd==HALF_UP) && a->map.center_half_page) x->top=x->selected-rows/2;
    if (path) { open_target(a,path,target); SDL_free(path); }
}
static void play_macro(App *a,char letter,unsigned times);
static void stop_recording(App *a);
static void repeat_change(App *a,unsigned times);

static void dispatch(App *a, const char *name, bool printable) {
    Panel *old=panel(a);
    Editor *e=&old->editor;
    Modal *m=&a->view.modal;
    Scope scope=input_scope(&a->view,old->kind);
    Mode mode=input_mode(&a->view,scope,old);
    const char *token=printable && !strcmp(name," ") ? "Space" :
                      printable && !strcmp(name,",") ? "Comma" : name;
    Command cmd=lookup(&a->map,scope,mode,token);
    // A pending character motion consumes the next literal character.
    if ((scope==S_FILE || scope==S_EXPLORER) && m->seeking && printable) {
        const char *end=name;
        SDL_StepUTF8(&end,NULL);
        size_t width=(size_t)(end-name);
        if (width && width<sizeof m->target) {
            memcpy(m->target,name,width);
            m->target[width]=0;
        } else m->target[0]=0;
        if (scope==S_EXPLORER) {
            explorer_seek(&old->explorer,m->target,m->seeking==CHAR_BACK,m->count);
            m->seeking=NONE;
            m->count=0;
        } else if (!execute(m,e,m->seeking)) error(a,"Out of memory.");
        return;
    }
    if (cmd==ESCAPE || cmd==CLEAR_FILTER) a->view.sequence[0]=0;
    bool consumed=false;
    cmd=sequence_key(a,scope,mode,token,cmd,&consumed);
    if (consumed) return;
    if (cmd==RUN_LUA) { run_binding(a,lookup_ref); return; }
    act(a,cmd,name,printable);
}

// Carry out a command, as a key bound to it would. Lua's ge.run comes here too.
static void act(App *a, Command cmd, const char *name, bool printable) {
    Panel *old=panel(a);
    Editor *e=&old->editor;
    Tab *t=&page(a)->layout;
    Modal *m=&a->view.modal;
    Shell *shell=&a->view.shell;
    Search *s=&a->view.search;
    Scope scope=input_scope(&a->view,old->kind);
    const char *token=printable && !strcmp(name," ") ? "Space" :
                      printable && !strcmp(name,",") ? "Comma" : name;
    const char *text=printable && cmd==NONE ? name : NULL;
    if (cmd>=ZOOM_IN && cmd<=ZOOM_RESET) { zoom(a,cmd); return; }
    if (cmd==RELOAD) {
        // A Lua function cannot reload the state it is running in, so that waits for it to return.
        if (a->in_binding) a->reload_later=true;
        else reload_map(a);
        return;
    }
    if (cmd==FULLSCREEN) {
        bool full=(SDL_GetWindowFlags(a->window) & SDL_WINDOW_FULLSCREEN)!=0;
        if (!SDL_SetWindowFullscreen(a->window,!full)) error(a,SDL_GetError());
        return;
    }
    OpenTarget destination=cmd==ACCEPT_RIGHT ? OPEN_RIGHT : cmd==ACCEPT_TAB ? OPEN_TAB : OPEN_HERE;
    if (scope==S_FILENAME || scope==S_FILTER) { filename_key(a,text,cmd); return; }
    if (scope==S_SEARCH) {
        if (cmd==ESCAPE) {
            e->caret=s->origin;
            // A cancelled terminal search goes back to where it started.
            if (s->terminal) {
                s->terminal->cursor=s->term_origin;
                s->terminal->scroll=s->term_scroll;
                s->terminal->found_len=0;
            }
            search_reset(s);
        } else if (cmd==ACCEPT || destination!=OPEN_HERE) accept_search(a,destination);
        else search_key(s,e,text,cmd);
        return;
    }
    if (scope==S_COMMAND) {
        if (cmd==ESCAPE) shell->visible=false;
        shell_input(shell,text,cmd);
        return;
    }
    if (scope==S_FILE && (cmd==COPY_OS || cmd==CUT_OS)) { copy_editor(a,cmd==CUT_OS); return; }
    if (scope==S_TERMINAL && old->terminal->browsing && cmd!=PASTE) {
        // Scrollback: digits give a count, as in Normal mode, and letters never reach the shell.
        if (printable && name[0]>='0' && name[0]<='9' && !name[1] &&
            (cmd==NONE || (m->count && name[0]=='0' && cmd==START))) {
            m->count=SDL_min(9999u,m->count*10+(unsigned)(name[0]-'0'));
            return;
        }
        unsigned count=m->count;
        m->count=0;
        TermResult result=terminal_command(old->terminal,cmd,count,a->map.scroll_margin,a->map.center_half_page);
        if (result==TERM_COPIED) {
            // Copies also go where y and p work, so p in a file pastes them.
            char *clip=SDL_GetClipboardText();
            if (clip && !set_register(e,clip,old->terminal->whole)) error(a,"Out of memory.");
            SDL_free(clip);
            SDL_strlcpy(a->view.hint,"Copied",sizeof a->view.hint);
        }
        if (result==TERM_COPY_FAILED) error(a,SDL_GetError());
        if (result==TERM_NOT_FOUND)
            SDL_strlcpy(a->view.hint,*old->terminal->query ? "No match" : "No search yet: press / first",sizeof a->view.hint);
        // Anything else that is not a workspace command does nothing here.
        if (result!=TERM_IGNORED || cmd<COMMAND_LINE || cmd==TERM_ENTER || cmd==NONE) return;
    }
    // From Insert, go to Normal, or straight to Visual with the selection starting at the prompt.
    if (scope==S_TERMINAL && !old->terminal->browsing &&
        (cmd==ESCAPE || cmd==SELECT_CHAR || cmd==SELECT_LINE)) {
        terminal_browse(old->terminal,true);
        if (cmd!=ESCAPE) terminal_command(old->terminal,cmd,0,a->map.scroll_margin,a->map.center_half_page);
        return;
    }
    if (scope==S_TERMINAL && (cmd==COPY_OS || cmd==CUT_OS)) {
        // Terminal output cannot be removed, so cut copies it.
        SDL_strlcpy(a->view.hint,terminal_copy(old->terminal) ? "Selection copied" :
                    "Drag over some text to select it first",sizeof a->view.hint);
        return;
    }
    if (scope==S_TERMINAL && shell->visible && !strcmp(token,"Escape")) {
        shell->visible=false;
        return;
    }
    if (scope==S_TERMINAL && (cmd==NONE || cmd==TERM_ENTER || cmd==PASTE)) {
        Terminal *term=old->terminal;
        term->readline=a->map.readline_words;
        if (term->browsing) terminal_browse(term,false);
        if (cmd==TERM_ENTER && !term->pty) {
            Terminal *next=terminal_open(term->cols,term->rows);
            if (next) { terminal_close(term); old->terminal=next; }
            else error(a,SDL_GetError());
        } else if (cmd==PASTE) {
            char *clip=clipboard_text(true);
            if (clip) terminal_paste(term,clip);
            SDL_free(clip);
        }
        else if (cmd==TERM_ENTER) terminal_input(term,"Return",false);
        // AltGr and the right Alt key type characters, which already arrive as text.
        else if (!printable && SDL_strstr(name,"Alt+") &&
                 (SDL_strstr(name,"Ctrl+") || !(SDL_GetModState() & SDL_KMOD_LALT))) return;
        else terminal_input(term,name,printable);
        return;
    }
    if (cmd==ESCAPE) {
        shell->editing=shell->visible=false;
        if (scope==S_FILE) execute(m,e,ESCAPE);
        return;
    }
    if (m->seeking) { *m=(Modal){.mode=m->mode,.anchor=m->anchor}; return; }
    if ((scope==S_FILE || scope==S_EXPLORER) && printable && m->mode!=INSERT &&
        name[0]>='0' && name[0]<='9' && !name[1] &&
        (cmd==NONE || (m->count && name[0]=='0' && cmd==START))) {
        m->count=SDL_min(9999u,m->count*10+(unsigned)(name[0]-'0'));
        return;
    }
    if (scope==S_EXPLORER) {
        Explorer *x=&old->explorer;
        FileAction action=ENTRY_FILE_IDLE;
        unsigned count=m->count;
        m->count=0;
        switch (cmd) {
        case CREATE_ENTRY: action=ENTRY_FILE_CREATE; break;
        case CREATE_FOLDER: action=ENTRY_FOLDER_CREATE; break;
        case RENAME_ENTRY: action=ENTRY_FILE_RENAME; break;
        case FILTER_DIR: action=ENTRY_FILTER; break;
        case DELETE_ENTRY: delete_files(a); return;
        case COPY_FILES: case CUT: case COPY_OS: case CUT_OS: case COPY_PATH: take_files(a,cmd); return;
        case PUT_FILES: case PASTE: paste_files(a,cmd==PASTE); return;
        case MOVE_TO: prompt_move(a); return;
        case CLEAR_FILTER:
            // Undo one thing at a time: the selection, then the filter, then a cut.
            if (shell->visible) shell->visible=false;
            else if (x->range || chosen_count(x)) clear_marks(x);
            else if (*x->filter) {
                x->filter[0]=0;
                filter_entries(x,"");
            } else if (a->view.clip.cut) free_files(&a->view.clip);
            return;
        case CHAR_F: case CHAR_BACK:
            m->count=count;
            m->seeking=cmd;
            return;
        case FIND_NEXT: case FIND_PREV:
            explorer_seek(x,m->target,cmd==FIND_PREV,count);
            return;
        case ACCEPT: case ACCEPT_RIGHT: case ACCEPT_TAB: case MOVE_UP: case MOVE_DOWN:
        case FIRST_LINE: case LAST_LINE: case HALF_DOWN: case HALF_UP:
        case SCREEN_TOP: case SCREEN_BOTTOM: case CENTER_VIEW: case TOP_OF_FILE: case END_OF_FILE:
        case PARENT_DIR: case REFRESH_DIR: case SORT_DIR: case TOGGLE_HIDDEN: case SELECT_CHAR:
        case MARK_ENTRY: case MARK_ALL: case EXTEND_UP: case EXTEND_DOWN:
            explorer_command(a,cmd,count);
            return;
        default: break;
        }
        if (action) {
            if (action==ENTRY_FILE_RENAME) {
                if (!x->count) { error(a,"Nothing to rename."); return; }
                Entry item=visible_entry(x,x->selected);
                open_prompt(&a->view,action,item.name);
                select_stem(&a->view,item.directory);
            } else open_prompt(&a->view,action,action==ENTRY_FILTER ? x->filter : "");
            return;
        }
    }
    if (old->kind==PANEL_IMAGE) {
        switch (cmd) {
        case MOVE_LEFT: old->image.pan_x-=48; return;
        case MOVE_RIGHT: old->image.pan_x+=48; return;
        case MOVE_UP: old->image.pan_y-=48; return;
        case MOVE_DOWN: old->image.pan_y+=48; return;
        case COPY_FILES: case CUT: case COPY_OS: case CUT_OS: case COPY_PATH: take_files(a,cmd); return;
        case SAVE_FILE: case SAVE_AS: case PASTE: case HALF_DOWN: case HALF_UP:
        case FIND_TEXT: case FIND_NEXT: case FIND_PREV: return;
        default: if (cmd<COMMAND_LINE) return;
        }
    }
    // A terminal's Normal mode can search its text; other file-only commands stop here.
    bool terminal_find=scope==S_TERMINAL && old->terminal->browsing && cmd==FIND_TEXT;
    if (scope!=S_FILE && !terminal_find && (cmd<COMMAND_LINE || cmd==SAVE_FILE || cmd==SAVE_AS || cmd==PASTE ||
        (cmd>=HALF_DOWN && cmd<=FIND_PREV))) return;
    if (cmd==NONE && printable && m->mode==INSERT) {
        size_t pos=e->caret.cursor;
        if (m->overwrite && pos<line_end(&e->doc,pos)) {
            if (!replace(e,pos,next_char(&e->doc,pos),name)) error(a,"Out of memory.");
        } else type_text(a,name);
        return;
    }
    if (cmd<COMMAND_LINE) {
        size_t pos=e->caret.cursor;
        bool far=!m->pending && (cmd==FIRST_LINE || cmd==LAST_LINE || cmd==TOP_OF_FILE || cmd==END_OF_FILE ||
                                 (cmd>=MATCH_PAIR && cmd<=PARAGRAPH_DOWN));
        m->rows=visible_rows(&a->view,t->boxes[t->focus]);
        m->auto_indent=a->map.auto_indent;
        if (!execute(m,e,cmd)) error(a,"Out of memory.");
        if (cmd==UNDO_EDIT || cmd==REDO_EDIT || cmd==OTHER_BRANCH) a->change_from=e->current;
        if (far && e->caret.cursor!=pos) push_jump(a,pos);
        return;
    }
    a->macro_times=SDL_max(1u,m->count);
    a->interface_key=cmd!=PASTE;
    m->count=m->prefix=0;
    m->pending=NONE;
    switch (cmd) {
    case JUMP_BACK: case JUMP_FORWARD: go_jump(a,cmd==JUMP_BACK); return;
    case RECORD_MACRO:
        if (a->view.recording) stop_recording(a);
        else if (!a->playing) a->macro_wait=cmd;
        return;
    case PLAY_MACRO: a->macro_wait=cmd; return;
    case REPEAT_CHANGE: repeat_change(a,a->macro_times); return;
    case REPLAY_MACRO: play_macro(a,a->last_macro,a->macro_times); return;
    case DEFINITION: ask_definition(a); return;
    case HOVER: ask_hover(a); return;
    case NEXT_ERROR: case PREVIOUS_ERROR: goto_problem(a,cmd==NEXT_ERROR); return;
    case GREP_WORD: {
        size_t end, start=word_at(&e->doc,e->caret.cursor,&end);
        if (end==start || end-start>=sizeof s->query) return;
        shell->visible=false;
        s->mode=GREP_FILES;
        s->origin=e->caret;
        memcpy(s->query,e->doc.bytes+start,end-start);
        s->cursor=s->anchor=end-start;
        search_update(s,e);
        return;
    }
    case FIND_TEXT: case FIND_FILE: case GREP_FILES: case SEARCH_BACK:
        shell->visible=false;
        if (old->kind==PANEL_EDITOR) execute(m,e,ESCAPE);
        s->mode=cmd==SEARCH_BACK ? FIND_TEXT : cmd;
        s->reverse=cmd==SEARCH_BACK;
        s->origin=e->caret;
        // In a terminal, Find searches what the shell printed.
        if (s->mode==FIND_TEXT && old->kind==PANEL_TERMINAL) {
            s->terminal=old->terminal;
            s->term_origin=old->terminal->cursor;
            s->term_scroll=old->terminal->scroll;
            s->margin=a->map.scroll_margin;
        }
        search_update(s,e);
        return;
    case FIND_NEXT: case FIND_PREV:
    {
        size_t pos=e->caret.cursor;
        m->failed=!find_match(e,e->query,(cmd==FIND_PREV)!=e->backward,false);
        if (!m->failed) push_jump(a,pos);
        return;
    }
    case COMMAND_LINE:
        if (shell->process) shell->visible=true;
        else {
            shell->visible=false;
            shell_open(shell);
            // Commands typed in an explorer run in the folder on show.
            SDL_strlcpy(shell->dir,old->kind==PANEL_EXPLORER ? old->explorer.dir : "",sizeof shell->dir);
        }
        break;
    case OPEN_FILE: prompt_path(a,ENTRY_OPEN); return;
    case SAVE_FILE: case SAVE_AS:
        if (old->path && cmd==SAVE_FILE) save(a,old->path);
        else prompt_path(a,ENTRY_SAVE);
        return;
    case PASTE: {
        char *clip=clipboard_text(false);
        if (clip && *clip) {
            size_t lo,hi;
            selection(m,e,&lo,&hi);
            if (m->mode!=INSERT) e->joining=false;
            if (replace(e,lo,hi,clip) && m->mode!=INSERT) {
                m->mode=NORMAL;
                normalize(m,e);
            }
        }
        SDL_free(clip);
        break;
    }
    case SWAP_LEFT: move_pane(t,LEFT); return;
    case SWAP_RIGHT: move_pane(t,RIGHT); return;
    case SWAP_UP: move_pane(t,UP); return;
    case SWAP_DOWN: move_pane(t,DOWN); return;
    case HALF_DOWN: case HALF_UP: {
        int rows=visible_rows(&a->view,t->boxes[t->focus]);
        half_page(e,rows,cmd==HALF_DOWN);
        normalize(m,e);
        if (a->map.center_half_page) center_cursor(&e->doc,&e->caret,rows);
        return;
    }
    case SIZE_LEFT: case SIZE_RIGHT: case SIZE_UP: case SIZE_DOWN:
        resize_pane(t,cmd==SIZE_UP || cmd==SIZE_DOWN,
                    (cmd==SIZE_LEFT || cmd==SIZE_UP) ? -a->map.resize_step : a->map.resize_step);
        return;
    case NEW_TAB: new_tab(a); return;
    case CLOSE_TAB: close_tab(a); return;
    case NEW_WINDOW: if (!start_new_window()) error(a,SDL_GetError()); return;
    case NEXT_TAB: switch_tab(a,(a->ws.active+1)%a->ws.count); return;
    case PREVIOUS_TAB: switch_tab(a,(a->ws.active+a->ws.count-1)%a->ws.count); return;
    case EXPLORER: case TERMINAL: case SPLIT_RIGHT: case SPLIT_DOWN: {
        bool stacked=cmd==SPLIT_DOWN || cmd==TERMINAL;
        Rect box=t->boxes[t->focus];
        if ((stacked ? box.h<116 : box.w<148) || t->count==MAX_PANES) {
            error(a,"No space for another pane.");
            return;
        }
        if (!start_panel(&page(a)->panels[t->count],cmd,old)) {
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

static void clear_macro(Macro *macro) {
    for (int i=0;i<macro->count;i++) SDL_free(macro->steps[i].text);
    SDL_free(macro->steps);
    *macro=(Macro){0};
}

static void stop_recording(App *a) {
    // The key that stops recording is not part of the macro.
    Macro *macro=&a->macros[a->view.recording-'a'];
    if (macro->count) SDL_free(macro->steps[--macro->count].text);
    SDL_snprintf(a->view.hint,sizeof a->view.hint,"Recorded %c",a->view.recording);
    a->last_macro=a->view.recording;
    a->view.recording=0;
}

static bool add_step(Macro *macro,const char *text,bool printable) {
    Step *grown=SDL_realloc(macro->steps,(macro->count+1)*sizeof *grown);
    char *copy=SDL_strdup(text);
    if (grown) macro->steps=grown;
    if (!grown || !copy) { SDL_free(copy); return false; }
    macro->steps[macro->count++]=(Step){copy,printable};
    return true;
}

// True between commands, when the next key starts a new one.
static bool resting(App *a) {
    const Modal *m=&a->view.modal;
    return m->mode==NORMAL && !m->pending && !m->seeking && !m->count && !*a->view.sequence;
}

static void perform(App *a,const char *text,bool printable);

static void repeat_change(App *a,unsigned times) {
    if (a->repeating || !a->change.count) return;
    a->repeating=true;
    while (times--)
        for (int i=0;i<a->change.count;i++)
            perform(a,a->change.steps[i].text,a->change.steps[i].printable);
    a->repeating=false;
}

// Keep the keys of each command. If they changed the text, "." plays them again.
static void track(App *a,const char *text,bool printable) {
    if (resting(a)) {
        clear_macro(&a->typing);
        a->change_panel=panel(a);
        a->change_from=panel(a)->editor.current;
    }
    a->interface_key=false;
    dispatch(a,text,printable);
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR || p!=a->change_panel) { clear_macro(&a->typing); return; }
    // Keys such as save, or "." itself, are never part of a change.
    if (a->interface_key) return;
    add_step(&a->typing,text,printable);
    if (!resting(a) || p->editor.current==a->change_from) return;
    clear_macro(&a->change);
    a->change=a->typing;
    a->typing=(Macro){0};
    a->change_from=p->editor.current;
}

// Handle one key press or piece of typed text, whether live or from a macro.
static void perform(App *a,const char *text,bool printable) {
    Command wait=a->macro_wait;
    if (!wait) {
        if (a->repeating) dispatch(a,text,printable);
        else track(a,text,printable);
        return;
    }
    a->macro_wait=NONE;
    char letter=printable ? (char)SDL_tolower((unsigned char)*text) : 0;
    if (wait==PLAY_MACRO && letter=='@') letter=a->last_macro;
    if (letter<'a' || letter>'z') return;
    if (wait==PLAY_MACRO) { play_macro(a,letter,a->macro_times); return; }
    clear_macro(&a->macros[letter-'a']);
    a->view.recording=letter;
}

static void play_macro(App *a,char letter,unsigned times) {
    if (!letter || letter==a->view.recording || a->playing>=20) return;
    Macro *macro=&a->macros[letter-'a'];
    if (!macro->count) {
        SDL_snprintf(a->view.hint,sizeof a->view.hint,"Macro %c is empty",letter);
        return;
    }
    a->last_macro=letter;
    a->playing++;
    // Stop at the first motion that cannot move, so a large count ends by itself.
    bool going=true;
    a->view.modal.failed=false;
    while (going && times--)
        for (int i=0;going && i<macro->count;i++) {
            perform(a,macro->steps[i].text,macro->steps[i].printable);
            going=!a->view.modal.failed;
        }
    a->playing--;
}

static void feed(App *a,const char *text,bool printable) {
    if (a->view.recording) {
        if (!add_step(&a->macros[a->view.recording-'a'],text,printable)) error(a,"Out of memory.");
    }
    perform(a,text,printable);
}

static void key(App *a, SDL_KeyboardEvent k) {
    bool ctrl=(k.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI))!=0;
    bool alt=(k.mod & SDL_KMOD_ALT)!=0;
    const char *name=NULL;
    char letter[2]={0};
    switch (k.key) {
    // Holding Shift for a capital must not cancel a pending count or operator.
    case SDLK_LSHIFT: case SDLK_RSHIFT: case SDLK_LCTRL: case SDLK_RCTRL: case SDLK_LALT: case SDLK_RALT:
    case SDLK_LGUI: case SDLK_RGUI: case SDLK_MODE: case SDLK_CAPSLOCK: case SDLK_NUMLOCKCLEAR: return;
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
    case SDLK_KP_PLUS: case SDLK_PLUS: case SDLK_EQUALS:
        if (!ctrl && !alt) return;
        name="Plus"; break;
    case SDLK_KP_MINUS: case SDLK_MINUS:
        if (!ctrl && !alt) return;
        name="Minus"; break;
    case SDLK_KP_0: case SDLK_0:
        if (!ctrl && !alt) return;
        name="0"; break;
    default:
        if (!ctrl && !alt && !(k.key & SDLK_SCANCODE_MASK)) return;
        if (k.key>=SDLK_A && k.key<=SDLK_Z) { letter[0]=(char)k.key; name=letter; }
        else if (k.key==SDLK_BACKSLASH) name="Backslash";
        else if (k.key==SDLK_COMMA) name="Comma";
        else name=SDL_GetKeyName(k.key);
        if (!name || !*name) return;
    }
    char token[48];
    SDL_snprintf(token,sizeof token,"%s%s%s%s",ctrl ? "Ctrl+" : "",alt ? "Alt+" : "",
                 (k.mod & SDL_KMOD_SHIFT) ? "Shift+" : "",name);
    if (ctrl && k.repeat) {
        Scope scope=input_scope(&a->view,panel(a)->kind);
        Command repeat=lookup(&a->map,scope,input_mode(&a->view,scope,panel(a)),token);
        // Holding Ctrl repeats only keys that are safe to repeat, and every key a terminal gets.
        bool editing=(repeat>=ERASE_WORD && repeat<=WORD_RIGHT) || repeat==UNDO_EDIT || repeat==REDO_EDIT;
        if (repeat!=HALF_DOWN && repeat!=HALF_UP && repeat!=ZOOM_IN && repeat!=ZOOM_OUT &&
            repeat!=JUMP_BACK && repeat!=JUMP_FORWARD && !editing &&
            !(scope==S_TERMINAL && repeat==NONE) &&
            (repeat<SIZE_LEFT || repeat>SIZE_DOWN)) return;
    }
    feed(a,token,false);
}

static void mouse_press(App *a,SDL_MouseButtonEvent button) {
    View *v=&a->view;
    v->notice[0]=v->hint[0]=0;
    if (v->file_action || v->search.mode || a->pointer_button) return;
    SDL_Keymod mods=SDL_GetModState();
    char token[48];
    SDL_snprintf(token,sizeof token,"%s%s%sMouse%u",
                 mods & (SDL_KMOD_CTRL|SDL_KMOD_GUI) ? "Ctrl+" : "",
                 mods & SDL_KMOD_ALT ? "Alt+" : "",
                 mods & SDL_KMOD_SHIFT ? "Shift+" : "",(unsigned)button.button);
    Scope scope=input_scope(v,panel(a)->kind);
    Command click=lookup(&a->map,scope,input_mode(v,scope,panel(a)),token);
    bool toggling=click==POINTER_TOGGLE, extending=click==POINTER_RANGE;
    if (click!=POINTER_SELECT && click!=POINTER_MOVE && !toggling && !extending) {
        if (click!=NONE) dispatch(a,token,false);
        return;
    }
    a->pointer_button=button.button;
    int target=tab_at(v,button.x,button.y);
    if (target>=0) { switch_tab(a,target); return; }
    Panel *before=panel(a);
    if (click==POINTER_MOVE) {
        Tab *tab=&page(a)->layout;
        int source=pane_at(tab,(int)button.x,(int)button.y);
        if (source<0) return;
        tab->focus=source;
        changed_focus(a,before);
        v->moving=source+1;
        v->drop=0;
        return;
    }
    pointer(v,button.x,button.y,true);
    changed_focus(a,before);
    Panel *item=panel(a);
    if (item->kind==PANEL_EDITOR) normalize(&v->modal,&item->editor);
    if (item->kind==PANEL_EXPLORER && !v->dragging) {
        int entry=entry_at(v,button.x,button.y);
        Explorer *x=&item->explorer;
        if (entry>=0 && extending) {
            if (!x->range) x->range=x->selected+1;
            x->selected=entry;
            return;
        }
        if (entry>=0 && toggling) {
            // The first Ctrl+click also keeps the entry that was already current.
            if (item==before && !chosen_count(x)) x->entries[x->visible[x->selected]].marked=x->selected!=entry;
            commit_range(x);
            Entry *clicked=&x->entries[x->visible[entry]];
            clicked->marked=!clicked->marked;
            x->selected=entry;
            return;
        }
        if (button.clicks<2) clear_marks(x);
        if (entry<0) return;
        x->selected=entry;
        if (button.clicks%2==0) explorer_command(a,ACCEPT,0);
    }
}

// Scroll the pane under the pointer without changing focus.
static void mouse_wheel(App *a,SDL_MouseWheelEvent wheel) {
    View *v=&a->view;
    if (v->file_action || v->search.mode) return;
    Tab *tab=&page(a)->layout;
    int index=pane_at(tab,(int)wheel.mouse_x,(int)wheel.mouse_y);
    if (index<0) return;
    a->scroll+=wheel.y*3;
    int lines=(int)a->scroll;
    a->scroll-=lines;
    if (!lines) return;
    Panel *item=&page(a)->panels[index];
    // The wheel scrolls the view everywhere. The cursor, or the explorer's selection, only
    // moves when it would otherwise sit inside the scroll margin.
    int margin=a->map.scroll_margin;
    if (item->kind==PANEL_EXPLORER) {
        Explorer *x=&item->explorer;
        int rows=explorer_rows(v,tab->boxes[index]), last=SDL_max(0,x->count-rows);
        x->top=SDL_clamp(x->top-lines,0,last);
        if (x->count) x->selected=SDL_clamp(line_in_view(x->selected,x->top,rows,margin,last),0,x->count-1);
    } else if (item->kind==PANEL_IMAGE) item->image.pan_y-=lines*16;
    else if (item->kind==PANEL_TERMINAL) terminal_wheel(item->terminal,lines,margin);
    else if (item->kind==PANEL_EDITOR) {
        scroll_view(&item->editor,-lines,visible_rows(v,tab->boxes[index]),margin);
        if (index==tab->focus) normalize(&v->modal,&item->editor);
    }
}

static Uint32 picked_event;

static void SDLCALL folder_picked(void *data,const char *const *list,int filter) {
    (void)data; (void)filter;
    SDL_Event event={.type=picked_event};
    event.user.data1=list && *list ? SDL_strdup(*list) : NULL;
    SDL_PushEvent(&event);
}

// Opening a folder at start also makes it where grep, the file finder and commands look.
static void open_start(App *a,const char *path) {
    SDL_PathInfo info;
    // Open first: a relative path means nothing once we are inside the folder.
    if (load(a,path) && SDL_GetPathInfo(path,&info) && info.type==SDL_PATHTYPE_DIRECTORY) {
#ifdef _WIN32
        wchar_t *dir=(wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",path,SDL_strlen(path)+1);
        if (dir) _wchdir(dir);
        SDL_free(dir);
#else
        if (chdir(path)) {}
#endif
    }
}

// Without a title bar, the empty part of the tab bar moves the window and its edges resize it.
static SDL_HitTestResult SDLCALL hit_test(SDL_Window *window,const SDL_Point *at,void *data) {
    const View *v=data;
    SDL_WindowFlags flags=SDL_GetWindowFlags(window);
    if (!(flags & SDL_WINDOW_BORDERLESS) || (flags & SDL_WINDOW_FULLSCREEN)) return SDL_HITTEST_NORMAL;
    int w,h,edge=6;
    SDL_GetWindowSize(window,&w,&h);
    if (!(flags & (SDL_WINDOW_MAXIMIZED|SDL_WINDOW_FULLSCREEN))) {
        bool left=at->x<edge, right=at->x>=w-edge, top=at->y<edge, bottom=at->y>=h-edge;
        if (top && left) return SDL_HITTEST_RESIZE_TOPLEFT;
        if (top && right) return SDL_HITTEST_RESIZE_TOPRIGHT;
        if (bottom && left) return SDL_HITTEST_RESIZE_BOTTOMLEFT;
        if (bottom && right) return SDL_HITTEST_RESIZE_BOTTOMRIGHT;
        if (top) return SDL_HITTEST_RESIZE_TOP;
        if (bottom) return SDL_HITTEST_RESIZE_BOTTOM;
        if (left) return SDL_HITTEST_RESIZE_LEFT;
        if (right) return SDL_HITTEST_RESIZE_RIGHT;
    }
    if (at->y<v->bar && tab_at(v,(float)at->x,(float)at->y)<0) return SDL_HITTEST_DRAGGABLE;
    return SDL_HITTEST_NORMAL;
}

// Lua --------------------------------------------------------------------------------------------
// Keys can call functions from init.lua. Those functions reach ge through the ge table below,
// like Neovim's vim.api. They work while a key's function runs, not while init.lua loads.

static App *app_for(lua_State *L) {
    App *a=lua_touserdata(L,lua_upvalueindex(1));
    if (!a->in_binding) luaL_error(L,"ge functions work inside a key's function, not while init.lua loads");
    return a;
}

// The file in the focused pane, or an error for other panes.
static Panel *file_pane(lua_State *L, App *a) {
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR) luaL_error(L,"this works in a file pane only");
    return p;
}

// ge.run(action [, count]): any action a key can be bound to, such as "save" or "half_down".
static int ge_run(lua_State *L) {
    App *a=app_for(L);
    const char *name=luaL_checkstring(L,1);
    Command cmd=command_named(name);
    if (cmd==NONE || cmd==RUN_LUA) return luaL_error(L,"unknown action '%s'",name);
    lua_Integer count=luaL_optinteger(L,2,0);
    a->view.modal.count=(unsigned)SDL_clamp(count,0,9999);
    act(a,cmd,"",false);
    return 0;
}

// ge.message(text): a quiet note in the status bar.
static int ge_message(lua_State *L) {
    App *a=app_for(L);
    SDL_strlcpy(a->view.hint,luaL_checkstring(L,1),sizeof a->view.hint);
    return 0;
}

// ge.mode(): "normal", "insert", "visual" or "visual line".
static int ge_mode(lua_State *L) {
    App *a=app_for(L);
    static const char *const modes[]={"normal","insert","visual","visual line"};
    lua_pushstring(L,modes[pane_mode(&a->view,panel(a))]);
    return 1;
}

// ge.path(): the focused file, or the explorer's folder; nil for other panes and new files.
static int ge_path(lua_State *L) {
    App *a=app_for(L);
    Panel *p=panel(a);
    const char *path=p->kind==PANEL_EXPLORER ? p->explorer.dir : p->path;
    if (path) lua_pushstring(L,path);
    else lua_pushnil(L);
    return 1;
}

// ge.cursor(): line and column, both counted from 1 (columns in bytes).
static int ge_cursor(lua_State *L) {
    Panel *p=file_pane(L,app_for(L));
    const Document *d=&p->editor.doc;
    size_t cursor=p->editor.caret.cursor, start=line_start(d,cursor);
    lua_Integer line=1;
    for (const char *c=d->bytes;(c=memchr(c,'\n',(size_t)(d->bytes+start-c)));c++) line++;
    lua_pushinteger(L,line);
    lua_pushinteger(L,(lua_Integer)(cursor-start)+1);
    return 2;
}

// ge.set_cursor(line, column): move there, both counted from 1.
static int ge_set_cursor(lua_State *L) {
    App *a=app_for(L);
    Panel *p=file_pane(L,a);
    lua_Integer line=luaL_checkinteger(L,1), col=luaL_optinteger(L,2,1);
    p->editor.caret.cursor=offset_at(&p->editor.doc,(int)SDL_max(line-1,0),(int)SDL_max(col-1,0));
    normalize(&a->view.modal,&p->editor);
    return 0;
}

// The start and end of line n (from 1), or false when the file is shorter.
static bool line_bounds(const Document *d, lua_Integer n, size_t *start, size_t *end) {
    if (n<1) return false;
    size_t at=0;
    for (lua_Integer i=1;i<n;i++) {
        const char *next=memchr(d->bytes+at,'\n',d->length-at);
        if (!next) return false;
        at=(size_t)(next-d->bytes)+1;
    }
    *start=at;
    *end=line_end(d,at);
    return true;
}

// ge.line([n]): the text of line n, or of the cursor's line.
static int ge_line(lua_State *L) {
    Panel *p=file_pane(L,app_for(L));
    const Document *d=&p->editor.doc;
    size_t start,end;
    if (lua_isnoneornil(L,1)) {
        start=line_start(d,p->editor.caret.cursor);
        end=line_end(d,start);
    } else if (!line_bounds(d,luaL_checkinteger(L,1),&start,&end)) {
        lua_pushnil(L);
        return 1;
    }
    lua_pushlstring(L,d->bytes+start,end-start);
    return 1;
}

// ge.line_count(): how many lines the file has.
static int ge_line_count(lua_State *L) {
    Panel *p=file_pane(L,app_for(L));
    const Document *d=&p->editor.doc;
    lua_Integer n=1;
    for (const char *c=d->bytes;(c=memchr(c,'\n',(size_t)(d->bytes+d->length-c)));c++) n++;
    lua_pushinteger(L,n);
    return 1;
}

// ge.text(): the whole file.
static int ge_text(lua_State *L) {
    Panel *p=file_pane(L,app_for(L));
    lua_pushlstring(L,p->editor.doc.bytes,p->editor.doc.length);
    return 1;
}

// ge.selection(): the text selected in Visual mode, or nil.
static int ge_selection(lua_State *L) {
    App *a=app_for(L);
    Panel *p=file_pane(L,a);
    Modal *m=&a->view.modal;
    size_t lo,hi;
    if (m->mode!=VISUAL && m->mode!=LINES) { lua_pushnil(L); return 1; }
    selection(m,&p->editor,&lo,&hi);
    lua_pushlstring(L,p->editor.doc.bytes+lo,hi-lo);
    return 1;
}

// ge.insert(text): type text at the cursor, as one step that u undoes.
static int ge_insert(lua_State *L) {
    App *a=app_for(L);
    Panel *p=file_pane(L,a);
    size_t at=p->editor.caret.cursor;
    p->editor.joining=false;
    if (!replace(&p->editor,at,at,luaL_checkstring(L,1))) return luaL_error(L,"out of memory");
    p->editor.joining=false;
    return 0;
}

// ge.set_line(n, text): replace the text of line n (from 1).
static int ge_set_line(lua_State *L) {
    App *a=app_for(L);
    Panel *p=file_pane(L,a);
    size_t start,end;
    if (!line_bounds(&p->editor.doc,luaL_checkinteger(L,1),&start,&end))
        return luaL_error(L,"the file has no line %d",(int)lua_tointeger(L,1));
    p->editor.joining=false;
    if (!replace(&p->editor,start,end,luaL_checkstring(L,2))) return luaL_error(L,"out of memory");
    p->editor.joining=false;
    normalize(&a->view.modal,&p->editor);
    return 0;
}

// ge.open(path): open a file or folder in the focused pane.
static int ge_open(lua_State *L) {
    App *a=app_for(L);
    const char *path=luaL_checkstring(L,1);
    if (panel(a)->kind==PANEL_EDITOR && !discard(a)) return 0;
    push_jump(a,panel(a)->editor.caret.cursor);
    open_target(a,path,OPEN_HERE);
    return 0;
}

// ge.shell(command): run a command, showing its output as Alt+; does.
static int ge_shell(lua_State *L) {
    App *a=app_for(L);
    Shell *shell=&a->view.shell;
    if (shell->process) return luaL_error(L,"a command is still running");
    SDL_strlcpy(shell->command,luaL_checkstring(L,1),sizeof shell->command);
    Panel *p=panel(a);
    SDL_strlcpy(shell->dir,p->kind==PANEL_EXPLORER ? p->explorer.dir : "",sizeof shell->dir);
    shell_start(shell);
    return 0;
}

// ge.entry(): in an explorer, the full path of the selected file or folder; otherwise nil.
static int ge_entry(lua_State *L) {
    App *a=app_for(L);
    Panel *p=panel(a);
    const Explorer *x=&p->explorer;
    if (p->kind!=PANEL_EXPLORER || x->selected<0 || x->selected>=x->count) { lua_pushnil(L); return 1; }
    Entry item=visible_entry(x,x->selected);
    lua_pushfstring(L,"%s%s",x->dir,item.name);
    return 1;
}

static void lua_api(lua_State *L, void *user) {
    static const luaL_Reg functions[]={
        {"run",ge_run},{"message",ge_message},{"mode",ge_mode},{"path",ge_path},
        {"cursor",ge_cursor},{"set_cursor",ge_set_cursor},{"line",ge_line},
        {"line_count",ge_line_count},{"text",ge_text},{"selection",ge_selection},
        {"insert",ge_insert},{"set_line",ge_set_line},{"open",ge_open},{"shell",ge_shell},
        {"entry",ge_entry},{NULL,NULL}
    };
    lua_getglobal(L,"ge");
    lua_pushlightuserdata(L,user);
    luaL_setfuncs(L,functions,1);
    lua_pop(L,1);
}

// A key bound to a function: call it with the count typed before the key (1 if none).
// An error stops the function and shows in the status bar.
static void run_binding(App *a, int ref) {
    lua_State *L=a->map.lua;
    if (!L) return;
    unsigned count=a->view.modal.count;
    a->view.modal.count=0;
    lua_rawgeti(L,LUA_REGISTRYINDEX,ref);
    lua_pushinteger(L,count ? count : 1);
    a->in_binding=true;
    if (lua_pcall(L,1,0,0)!=LUA_OK) {
        const char *why=lua_tostring(L,-1);
        error(a,why ? why : "The key's function failed.");
        lua_pop(L,1);
    }
    a->in_binding=false;
    if (a->reload_later) {
        a->reload_later=false;
        reload_map(a);
    }
}

// Language servers -------------------------------------------------------------------------------

// The server that handles a file, and the file's language, or -1. A file's language is the name
// of its highlighting rules, or else its extension, so a server works without rules for it.
static int server_for(App *a, const char *path, const char **language) {
    if (!path) return -1;
    const char *name=syntax_name(&a->map,path), *dot=strrchr(path,'.');
    if (!name && dot && !strpbrk(dot,"/\\") && dot[1]) name=dot+1;
    if (!name) return -1;
    for (int i=0;i<a->map.server_count;i++)
        for (int j=0;j<a->map.servers[i].language_count;j++)
            if (!SDL_strcasecmp(a->map.servers[i].languages[j],name)) {
                if (language) *language=a->map.servers[i].languages[j];
                return i;
            }
    return -1;
}

// Start servers for open files, send them changes, and take in what they found.
// True while changes wait to be sent, so the main loop keeps ticking.
static bool language_servers(App *a) {
    bool busy=false, changed=false;
    for (int t=0;t<a->ws.count;t++)
        for (int i=0;i<a->ws.pages[t].layout.count;i++) {
            Panel *p=&a->ws.pages[t].panels[i];
            const char *language;
            int s=p->kind==PANEL_EDITOR ? server_for(a,p->path,&language) : -1;
            if (s<0) continue;
            if (!a->servers[s]) a->servers[s]=lsp_start(&a->map.servers[s]);
            if (a->servers[s]) lsp_sync(a->servers[s],p->path,language,&p->editor.doc,false);
        }
    for (int s=0;s<MAX_SERVERS;s++) {
        Lsp *l=a->servers[s];
        if (!l) continue;
        lsp_forget_unseen(l);
        changed|=lsp_poll(l);
        busy|=lsp_busy(l);
        const char *failure=lsp_failure(l);
        if (failure && !a->reported[s]) {
            a->reported[s]=true;
            error(a,failure);
            changed=true;
        }
    }
    // Panes point at their file's errors; the server may have moved them.
    for (int t=0;t<a->ws.count;t++)
        for (int i=0;i<a->ws.pages[t].layout.count;i++) {
            Panel *p=&a->ws.pages[t].panels[i];
            int s=p->kind==PANEL_EDITOR ? server_for(a,p->path,NULL) : -1;
            p->diagnostics=s>=0 && a->servers[s] ? lsp_diagnostics(a->servers[s],p->path) : NULL;
        }
    if (changed) draw(&a->view);
    return busy;
}

// The focused file's server, brought up to date, and the cursor's 0-based line and byte column.
static Lsp *server_at_cursor(App *a, int *server, int *line, int *col) {
    Panel *p=panel(a);
    const char *language;
    int s=p->kind==PANEL_EDITOR ? server_for(a,p->path,&language) : -1;
    if (s<0) { SDL_strlcpy(a->view.hint,"No language server for this file",sizeof a->view.hint); return NULL; }
    Lsp *l=a->servers[s];
    if (!l || lsp_failure(l)) { error(a,l ? lsp_failure(l) : "The language server is not running."); return NULL; }
    // The server must see the latest text before it can answer about it.
    const Document *d=&p->editor.doc;
    lsp_sync(l,p->path,language,d,true);
    size_t cursor=p->editor.caret.cursor, start=line_start(d,cursor);
    *line=0;
    for (const char *c=d->bytes;(c=memchr(c,'\n',(size_t)(d->bytes+start-c)));c++) (*line)++;
    *col=(int)(cursor-start);
    *server=s;
    return l;
}

// Alt+j / Alt+k: the next or previous error or warning in this file, going round at the ends.
static void goto_problem(App *a, bool next) {
    Panel *p=panel(a);
    const FileDiagnostics *f=p->kind==PANEL_EDITOR ? p->diagnostics : NULL;
    const Document *d=&p->editor.doc;
    size_t cursor=p->editor.caret.cursor, start=line_start(d,cursor);
    int line=0, col=(int)(cursor-start);
    for (const char *c=d->bytes;(c=memchr(c,'\n',(size_t)(d->bytes+start-c)));c++) line++;
    // Positions as one number, so "after the cursor" is a single comparison.
    long here=(long)line*100000+col, best=-1, wrap=-1;
    for (int i=0; f && i<f->count; i++) {
        if (f->items[i].severity>2) continue;
        long at=(long)f->items[i].line*100000+SDL_min(f->items[i].col,99999);
        bool ahead=next ? at>here : at<here;
        bool closer=best<0 || (next ? at<best : at>best);
        bool further=wrap<0 || (next ? at<wrap : at>wrap);
        if (ahead && closer) best=at;
        if (further) wrap=at;
    }
    if (best<0) best=wrap;
    if (best<0) {
        SDL_strlcpy(a->view.hint,"No errors or warnings",sizeof a->view.hint);
        return;
    }
    p->editor.caret.cursor=offset_at(d,(int)(best/100000),(int)(best%100000));
    normalize(&a->view.modal,&p->editor);
}

// After a save: bring the file's server up to date, then say it was saved.
static void saved_file(App *a, Panel *p) {
    const char *language;
    int s=server_for(a,p->path,&language);
    Lsp *l=s>=0 ? a->servers[s] : NULL;
    if (!l || lsp_failure(l)) return;
    lsp_sync(l,p->path,language,&p->editor.doc,true);
    lsp_saved(l,p->path);
}

// gd: ask where the name under the cursor is defined.
static void ask_definition(App *a) {
    int s,line,col;
    Lsp *l=server_at_cursor(a,&s,&line,&col);
    if (!l) return;
    if (!lsp_definition(l,panel(a)->path,line,col)) {
        SDL_strlcpy(a->view.hint,"The language server is still starting",sizeof a->view.hint);
        return;
    }
    a->definition_from=panel(a);
    a->definition_server=s;
}

// K: ask what the name under the cursor is, for a card beside it.
static void ask_hover(App *a) {
    int s,line,col;
    Lsp *l=server_at_cursor(a,&s,&line,&col);
    if (!l) return;
    if (!lsp_hover(l,panel(a)->path,line,col)) {
        SDL_strlcpy(a->view.hint,"The language server is still starting",sizeof a->view.hint);
        return;
    }
    a->hover_from=panel(a);
    a->hover_server=s;
}

// Show the hover card, if the pane that asked is still in front.
static void take_hover(App *a) {
    if (!a->hover_from) return;
    Lsp *l=a->servers[a->hover_server];
    bool answered;
    char *text=l ? lsp_take_hover(l,&answered) : NULL;
    if (!l || !answered) return;
    bool here=a->hover_from==panel(a);
    a->hover_from=NULL;
    SDL_free(a->view.hover);
    a->view.hover=NULL;
    if (!here) SDL_free(text);
    else if (!text) SDL_strlcpy(a->view.hint,"Nothing to show here",sizeof a->view.hint);
    else a->view.hover=text;
}

// The server answered: go there, if the same pane is still in front.
static void take_definition(App *a) {
    if (!a->definition_from) return;
    Lsp *l=a->servers[a->definition_server];
    bool found;
    char path[1024];
    int line,col;
    if (!l || !lsp_take_definition(l,&found,path,sizeof path,&line,&col)) return;
    Panel *p=a->definition_from;
    a->definition_from=NULL;
    if (p!=panel(a)) return;
    if (!found) { SDL_strlcpy(a->view.hint,"No definition found",sizeof a->view.hint); return; }
    push_jump(a,p->editor.caret.cursor);
    if (!lsp_same_file(l,path,p->path)) {
        if (!discard(a) || !open_target(a,path,OPEN_HERE)) return;
        p=panel(a);
    }
    p->editor.caret.cursor=offset_at(&p->editor.doc,line,col);
    normalize(&a->view.modal,&p->editor);
}

int main(int argc, char **argv) {
    App a = {0};
    a.ws.count=1;
    a.view.workspace=&a.ws;
    a.view.keys=&a.map;
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init() ||
        !SDL_CreateWindowAndRenderer("ge",1000,680,SDL_WINDOW_RESIZABLE,&a.window,&a.view.renderer)) {
        fatal(&a,SDL_GetError());
        return 1;
    }
    if (!init_page(page(&a))) { fatal(&a,"Out of memory."); return 1; }
    if (!reload_map(&a)) {
        fatal(&a,*a.view.notice ? a.view.notice : "Could not load config.");
        return 1;
    }
    SDL_SetWindowMinimumSize(a.window,400,260);
    SDL_SetWindowHitTest(a.window,hit_test,&a.view);
    round_corners(a.window);
    SDL_StartTextInput(a.window);
    bool pick=argc>1 && !strcmp(argv[1],"--pick");
    if (pick) {
        // The folder arrives as an event, since the dialog may answer from another thread.
        picked_event=SDL_RegisterEvents(1);
        SDL_ShowOpenFolderDialog(folder_picked,NULL,a.window,NULL,false);
    } else if (argc>1) open_start(&a,argv[1]);
    draw(&a.view);
    SDL_Event event;
    bool running=true;
    while (running && next_event(&a,&event)) {
        if (lsp_event && event.type==lsp_event) {
            // A server answered. Background work has taken it in; a definition may be waiting.
            language_servers(&a);
            take_definition(&a);
            take_hover(&a);
            draw(&a.view);
            continue;
        }
        if (picked_event && event.type==picked_event) {
            // Cancelling the picker closes ge, as nothing was chosen.
            char *path=event.user.data1;
            if (path) open_start(&a,path);
            else running=false;
            SDL_free(path);
            picked_event=0;
            if (running) draw(&a.view);
            continue;
        }
        switch (event.type) {
        case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            search_reset(&a.view.search);
            if (a.view.file_action) filename_key(&a,NULL,ESCAPE);
            if (confirm_quit(&a)) running=false;
            break;
        case SDL_EVENT_KEY_DOWN:
            a.view.notice[0]=a.view.hint[0]=0;
            SDL_free(a.view.hover);
            a.view.hover=NULL;
            a.view.moving=a.view.drop=0;
            key(&a,event.key);
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (!(SDL_GetModState() & SDL_KMOD_LALT)) feed(&a,event.text.text,true);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            SDL_free(a.view.hover);
            a.view.hover=NULL;
            mouse_press(&a,event.button);
            break;
        case SDL_EVENT_MOUSE_WHEEL:
            SDL_free(a.view.hover);
            a.view.hover=NULL;
            mouse_wheel(&a,event.wheel);
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP: case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (event.type==SDL_EVENT_MOUSE_BUTTON_UP && event.button.button!=a.pointer_button) break;
            a.pointer_button=0;
            if (a.view.moving && event.type==SDL_EVENT_MOUSE_BUTTON_UP) {
                Tab *tab=&page(&a)->layout;
                swap_panes(tab,a.view.moving-1,pane_at(tab,(int)event.button.x,(int)event.button.y));
            }
            a.view.moving=a.view.drop=0;
            if (panel(&a)->kind==PANEL_TERMINAL) panel(&a)->terminal->dragging=false;
            a.view.dragging=0;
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
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            // Show changes made in other programs.
            if (a.view.file_action) continue;
            refresh_explorers(&a);
            break;
        case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: break;
        default: continue;
        }
        if (running) draw(&a.view);
    }
    search_reset(&a.view.search);
    shell_destroy(&a.view.shell);
    for (int i=0;i<MAX_SERVERS;i++) lsp_stop(a.servers[i]);
    SDL_free(a.view.hover);
    free_config(&a.map);
    for (int i=0;i<a.jump_count;i++) SDL_free(a.jumps[i].path);
    for (int i=0;i<MACROS;i++) clear_macro(&a.macros[i]);
    clear_macro(&a.change);
    clear_macro(&a.typing);
    free_files(&a.view.clip);
    for (int i=0; i<a.ws.count; i++) destroy_page(&a.ws.pages[i]);
    if (a.view.ui_font) TTF_CloseFont(a.view.ui_font);
    TTF_CloseFont(a.view.font);
    backdrop_clear(&a.view.backdrop);
    SDL_DestroyRenderer(a.view.renderer);
    SDL_DestroyWindow(a.window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
