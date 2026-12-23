#include "view.h"
#include "bookmarks.h"
#include "../engine/config.h"
#include <lauxlib.h>
#include <SDL3/SDL_main.h>
#include <stdlib.h>
#include <string.h>

enum { MAX_JUMPS=64, MACROS=26 };
// Lines and columns (in bytes, from 0) rather than offsets, so edits elsewhere in the file
// move a jump by no more than the lines they add or remove.
typedef struct { char *path; int line, col; } Jump;
typedef struct { char *text; bool printable; } Step;
typedef struct { Step *steps; int count, capacity; } Macro;

// A language server from init.lua and the questions waiting on it. Several servers can handle
// the same file, as tailwindcss and html both do HTML: they all get the file, their errors are
// shown together, and a definition or hover is asked of each of them.
typedef struct {
    Lsp *lsp;               /* started when a file it handles is open */
    bool reported;          /* its failure has been shown once */
    bool asked_definition;  /* waiting for its answer to the last gd */
    bool asked_hover;       /* and to the last K */
    bool asked_completion;  /* and to the last ctrl+x */
    bool used;              /* an open file needed it the last time servers were looked at */
    char *hover;            /* its hover answer, kept until every server asked has answered */
    char root[1024];        /* the project folder it was started in */
    Uint64 idle_since;      /* when the last file that needed it closed; zero while one is open */
} ServerSlot;

// Where a server's root_markers were last looked for: a folder, and the project folder found
// above it, or "" for none. Looking costs a trip to the disk for every marker and every folder
// up to the drive, so it is done once per folder rather than every frame.
typedef struct { int server; char *dir, *root; } RootCache;

// What a language server can be asked about the cursor.
typedef enum { ASK_DEFINITION, ASK_HOVER, ASK_COMPLETION } Question;

// ASTRA-6.2: an inactive workspace owns its buffers, shells and navigation history.
typedef struct Session {
    struct Session *next;
    char name[64];
    char *root, *previous_json;
    Workspace ws;
    Shell shell;
    Jump jumps[MAX_JUMPS];
    int jump_count, jump_at;
    int width, height;
    bool maximized;
} Session;

typedef struct {
    Session *parked;
    int width, height;
    bool maximized;
    char filter[64];
    Uint64 checkpoint;
    char *previous_json;
    Workspace ws;
    bool force_quit;
    char session[64]; /* ASTRA-6.2: current persistent workspace name */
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
    unsigned change_panel;   /* the id of the pane the current command started in */
    Edit *change_from;
    bool repeating, interface_key;
    ServerSlot *servers;       /* one for each server in init.lua, in its order */
    int server_slots;
    RootCache *roots;
    int root_count, root_capacity;
    unsigned completion_from;  /* the pane that asked language servers for suggestions */
    unsigned definition_from;  /* the id of the pane that asked for a definition, until it is answered */
    unsigned hover_from;       /* the same for a hover card */
    bool in_binding;           /* a key's Lua function is running */
    bool reload_later;         /* reload init.lua once that function returns */
    CommandHistory lua_history;      /* the Lua prompt's, kept in a file */
    CommandHistory command_history;  /* the ":" command line's, kept in a file */
    Bookmarks marks;           /* this project's bookmarks, as last read */
    bool redraw;               /* something changed since the last frame */
    bool busy;                 /* background work needs polling, as background() last said */
    Uint64 polled, settled;    /* when background work last ran, and when no events were last waiting */
} App;
static void session_command(App *a,const char *args);
static void session_key(App *a,const char *name,bool printable);
static void session_tick(App *a);
static void call_lua(App *a, int nargs);
static void finish_path(App *a);
static void note_bookmarks(App *a, Panel *only);
static void finish_bookmark_path(App *a);
static void complete_path(View *v);
static void refresh_explorers(App *a);


static Page *page(App *a) { return &a->ws.pages[a->ws.active]; }

static Panel *panel(App *a) {
    Page *p=page(a);
    return &p->panels[p->layout.focus];
}

// Panels move in memory as tabs and panes close, so they are told apart by id instead.
static unsigned new_panel_id(void) {
    static unsigned last;
    return ++last;
}

static void title(App *a) {
    /* ASTRA-6.2: identify the active session in the window title. */
    char text[1200];
    SDL_snprintf(text,sizeof text,"[%s] %s",a->session,panel(a)->path ? panel(a)->path : "ge");
    SDL_SetWindowTitle(a->window,text);
}
// Only for failures before the app can draw its own notices.
static void fatal(App *a,const char *message) {
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR,"ge",message,a->window);
}

static void error(App *a,const char *message) {
    SDL_strlcpy(a->view.notice,message && *message ? message : "Something went wrong.",
                sizeof a->view.notice);
}

static bool poll_terminals(App *a,Workspace *ws) {
    bool running=false, changed=false;
    for (int i=0;i<ws->count;i++) {
        Page *p=&ws->pages[i];
        for (int j=0;j<p->layout.count;j++) {
            Panel *item=&p->panels[j];
            if (item->kind!=PANEL_TERMINAL) continue;
            Terminal *term=item->terminal;
            terminal_limit(term,a->map.scrollback);
            if (terminal_poll(term) && i==ws->active) changed=true;
            if (term->pty) running=true;
        }
    }
    if (changed && ws==&a->ws) a->redraw=true;
    return running;
}

// Returns true while something needs regular polling.
static bool language_servers(App *a);
static void reset_servers(App *a);
static void lua_api(lua_State *L, void *user);
static void act(App *a, Command cmd, const char *name, bool printable);
static void run_binding(App *a, int ref);
static void ask_definition(App *a);
static void ask_hover(App *a);
static void saved_file(App *a, Panel *p);
static void goto_problem(App *a, bool next);

static bool background(App *a) {
    bool running=poll_terminals(a,&a->ws);
    for (Session *other=a->parked; other; other=other->next) {
        running|=poll_terminals(a,&other->ws);
        if (other->shell.process) {
            shell_poll(&other->shell);
            running=true;
        }
    }
    Shell *shell=&a->view.shell;
    Search *search=&a->view.search;
    if (search->thread && SDL_GetAtomicInt(&search->done)) {
        SDL_WaitThread(search->thread,NULL);
        search->thread=NULL;
        a->redraw=true;
    }
    if (shell->process) {
        size_t before=shell->received;
        shell_poll(shell);
        // The command may have changed files on screen.
        if (!shell->process && !a->view.file_action && !a->view.dialog.count) refresh_explorers(a);
        if (shell->visible && (before!=shell->received || !shell->process)) a->redraw=true;
    }
    running|=language_servers(a);
    return running || search->thread || shell->process;
}

// True while events wait to be handled. SDL's poll sentinel only marks where a round of polling
// ends, so it does not count.
static bool events_waiting(void) {
    SDL_PumpEvents();
    return SDL_HasEvents(SDL_EVENT_FIRST,SDL_EVENT_POLL_SENTINEL-1) ||
           SDL_HasEvents(SDL_EVENT_POLL_SENTINEL+1,SDL_EVENT_LAST);
}

static void show(App *a) {
    a->redraw=false;
    // Session restore can bring back a chat without an explicit shortcut.
    if (!a->view.chat.draft.doc.bytes) {
        Page *pg=page(a);
        for (int i=0;i<pg->layout.count;i++) if (pg->panels[i].kind==PANEL_CHAT) {
            chat_focus(&a->view.chat,NULL,0);
            break;
        }
    }
    draw(&a->view);
    if (!a->checkpoint) a->checkpoint=SDL_GetTicks()+900;
}

// Wait for input, waking up for background work and for the slideshow.
// A frame is drawn only once the events waiting have all been handled, so a key that sends
// both a key press and its text, or keys that queued up while a frame was drawn, cost one
// frame rather than one each. Events that never let up still show every 50 ms.
static bool next_event(App *a,SDL_Event *event) {
    for (;;) {
        Uint64 now=SDL_GetTicks();
        session_tick(a);
        if (chat_poll(&a->view.chat)) { a->view.chat_revision++; a->redraw=true; }
        bool waiting=events_waiting();
        if (!waiting) a->settled=now;
        // Terminals, searches and language servers are looked at between bursts of input,
        // and every 16 ms during a long one.
        if (!waiting || now-a->polled>=16) {
            a->busy=background(a);
            a->polled=now;
        }
        if (waiting) {
            if (a->redraw && now-a->settled>=50) {
                show(a);
                a->settled=now;
            }
            if (SDL_PollEvent(event)) return true;
        }
        if (a->redraw) show(a);
        int wait=a->busy ? 16 : -1, slide=backdrop_wait(&a->view.backdrop);
        if (slide>=0 && (wait<0 || slide<wait)) wait=slide;
        if (a->view.chat.thread && (wait<0 || wait>40)) wait=40;
        if (a->checkpoint && (wait<0 || wait>500)) wait=500;
        // Whatever wakes us starts a new burst of events.
        bool woken=wait<0 ? SDL_WaitEvent(event) : SDL_WaitEventTimeout(event,wait);
        a->settled=SDL_GetTicks();
        if (woken) return true;
        if (wait<0) return false;
        if (backdrop_tick(&a->view.backdrop,a->view.renderer)) a->redraw=true;
    }
}

// Run an in-app dialog and return the chosen button. Button zero is always Cancel.
static int ask(App *a,const char *heading,const char *detail,const char *const *buttons,int count) {
    View *v=&a->view;
    Dialog *box=&v->dialog;
    *box=(Dialog){.heading=heading,.detail=detail,.count=count};
    // Button order is Cancel, optional negative alternative, affirmative action.
    const char *shortcuts=count==3 ? "CNY" : "CY";
    char labels[3][32];
    for (int i=0;i<count;i++) {
        SDL_snprintf(labels[i],sizeof labels[i],"%c %s",shortcuts[i],buttons[i]);
        box->buttons[i]=labels[i];
    }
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
        case SDL_EVENT_TEXT_INPUT: {
            if (!armed || !event.text.text[0] || event.text.text[1]) break;
            int letter=SDL_tolower((unsigned char)event.text.text[0]);
            if (letter=='y') answer=count-1;
            else if (letter=='n') answer=count==3 ? 1 : 0;
            else if (letter=='c') answer=0;
            else for (int i=0;i<count;i++)
                if (letter==SDL_tolower((unsigned char)buttons[i][0])) answer=i;
            break;
        }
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
    bool renamed=path!=panel(a)->path;
    char *full=renamed ? document_path(path) : NULL;
    if (renamed && !full) { error(a,"Cannot resolve the save path."); return false; }
    bool ok=write_file(renamed ? full : path,doc->bytes,doc->length);
    if (!ok) { SDL_free(full); error(a,SDL_GetError()); }
    else {
        if (renamed) {
            SDL_free(panel(a)->path);
            panel(a)->path=full;
        }
        title(a);
        doc->dirty=false;
        panel(a)->editor.saved=panel(a)->editor.current;
        panel(a)->editor.joining=false;
        saved_file(a,panel(a));
    }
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
    int answer=ask(a,p->path ? "Save changes?" : "Discard unsaved changes?",detail,buttons,p->path ? 3 : 2);
    return answer==2 ? save(a,p->path) : answer==1;
}

static void drop_diagnostics(Panel *p) {
    if (p->diagnostics) {
        lsp_free_diagnostics(p->diagnostics);
        SDL_free(p->diagnostics);
    }
    p->diagnostics=NULL;
    p->diagnostics_key=0;
}

static void destroy_panel(Panel *p) {
    drop_diagnostics(p);
    forget_highlight(p);
    if (p->kind==PANEL_EXPLORER) clear_explorer(&p->explorer);
    if (p->kind==PANEL_CHAT) transcript_free(&p->transcript);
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
    if (next->kind==PANEL_CHAT && old->kind!=PANEL_CHAT) {
        Page *pg=page(a);
        for (int i=0;i<pg->layout.count;i++)
            if (&pg->panels[i]==old) next->transcript.origin=old->id;
    }
    // A pane left behind goes back to its resting mode, as files return to Normal:
    // a terminal to typing, an explorer without its Visual range.
    if (old->kind==PANEL_CHAT) old->transcript.browsing=false;
    if (old->kind==PANEL_TERMINAL) terminal_browse(old->terminal,false);
    if (old->kind==PANEL_EXPLORER) old->explorer.range=0;
    old->editor.joining=false;
    next->editor.reg=old->editor.reg;
    next->editor.linewise=old->editor.linewise;
    old->editor.reg=NULL;
    a->view.modal=(Modal){0};
    a->view.sequence[0]=0;
    a->view.dragging=0;
    // Offered words belong to the pane being typed in, and command output to where it ran.
    completion_close(&a->view.completion);
    if (!a->view.shell.editing) a->view.shell.visible=false;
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
    p->panels[0].id=new_panel_id();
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
    for (int i=0;i<page(a)->layout.count;i++) note_bookmarks(a,&page(a)->panels[i]);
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
    int active=a->ws.active;
    for (int i=0; i<a->ws.count; i++) {
        switch_tab(a,i);
        if (!confirm_page(a)) return false;
    }
    switch_tab(a,active);
    return true;
}

static void close_focused(App *a) {
    Page *p=page(a);
    Tab *t=&p->layout;
    if (t->count==1) { close_tab(a); return; }
    if (!discard(a)) return;
    note_bookmarks(a,panel(a));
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
    Panel next={.id=new_panel_id()};
    next.path=document_path(path);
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
    note_bookmarks(a,current);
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


static const char *apply_live_setting(void *user,const char *name) {
    App *a=user;
    Keymap *map=&a->map;
    if (!strcmp(name,"background")) {
        if (!backdrop_set(&a->view.backdrop,a->view.renderer,&map->wallpaper)) return SDL_GetError();
    } else if (!strcmp(name,"font") || !strcmp(name,"font_size")) {
        if (!set_font(&a->view,map->font,map->font_size)) return SDL_GetError();
    } else if (!strcmp(name,"borderless")) {
        if (!SDL_SetWindowBordered(a->window,!map->borderless)) return SDL_GetError();
    } else if (!strcmp(name,"tab_width")) set_tab_width(map->tab_width);
    else if (!strcmp(name,"theme") || !strcmp(name,"syntax")) a->view.theme=map->theme;
    return NULL;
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
    if (!backdrop_set(&a->view.backdrop,a->view.renderer,&next.wallpaper)) {
        error(a,SDL_GetError());
        next.wallpaper=a->view.backdrop.settings;
    }
    // The old init.lua's functions go with it, and so does any popup they made.
    if (a->view.popup.kind==POPUP_LUA) popup_close(&a->view.popup);
    if (a->view.search.mode==COMMAND_PALETTE) search_reset(&a->view.search);
    bool servers_changed=!a->servers || !same_servers(&a->map,&next);
    free_config(&a->map);
    a->map=next;
    if (servers_changed) reset_servers(a);
    a->view.config_serial++;
    activate_settings(&a->map,apply_live_setting,a);
    set_tab_width(next.tab_width);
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
    const Document *d=&p->editor.doc;
    int line=line_of(d,pos), col=(int)(pos-line_start(d,pos));
    Jump *last=a->jump_count ? &a->jumps[a->jump_count-1] : NULL;
    if (last && last->line==line && last->col==col &&
        (last->path && p->path ? !strcmp(last->path,p->path) : last->path==p->path))
        return true;
    if (a->jump_count==MAX_JUMPS) {
        SDL_free(a->jumps[0].path);
        memmove(a->jumps,a->jumps+1,(MAX_JUMPS-1)*sizeof *a->jumps);
        a->jump_count--;
    }
    a->jumps[a->jump_count++]=(Jump){p->path ? SDL_strdup(p->path) : NULL,line,col};
    a->jump_at=a->jump_count;
    return true;
}

// Bring forward a pane that already shows a file, if there is one.
static bool focus_file(App *a,const char *path) {
    Panel *old=panel(a);
    if (old->kind==PANEL_EDITOR && same_path(path,old->path)) return true;
    for (int i=0;i<a->ws.count;i++) {
        Page *pg=&a->ws.pages[(a->ws.active+i)%a->ws.count];
        for (int j=0;j<pg->layout.count;j++) {
            if (pg->panels[j].kind!=PANEL_EDITOR || !same_path(path,pg->panels[j].path)) continue;
            a->ws.active=(int)(pg-a->ws.pages);
            pg->layout.focus=j;
            changed_focus(a,old);
            return true;
        }
    }
    return false;
}

// Show a file: where it is already open, or in this pane.
static bool show_file(App *a,const char *path) {
    Panel *old=panel(a);
    if (!path) return old->kind==PANEL_EDITOR && !old->path;
    return focus_file(a,path) || (discard(a) && load(a,path));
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
    size_t pos=offset_at(&e->doc,a->jumps[to].line,a->jumps[to].col);
    while (pos && (e->doc.bytes[pos]&0xc0)==0x80) pos--;
    e->caret.cursor=pos;
    a->view.modal=(Modal){0};
    normalize(&a->view.modal,e);
}

static void accept_search(App *a,OpenTarget target) {
    Search *s=&a->view.search;
    Editor *e=&panel(a)->editor;
    if (s->mode==COMMAND_PALETTE) {
        if (s->selected>=SDL_GetAtomicInt(&s->count)) return;
        Binding binding=a->map.entries[s->hits[s->selected].binding];
        search_reset(s);
        if (binding.command==RUN_LUA) run_binding(a,binding.ref);
        else act(a,binding.command,binding.key,false);
        a->interface_key=true;
        return;
    }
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
    if (continued) cmd=lookup(&a->map,scope,mode,keys);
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
static bool start_panel(Panel *p,Command cmd,const char *dir) {
    p->id=new_panel_id();
    if (cmd==EXPLORER) {
        if (!browse(&p->explorer,dir)) return false;
        p->kind=PANEL_EXPLORER;
    } else if (cmd==TERMINAL) {
        char *cwd=dir ? NULL : SDL_GetCurrentDirectory();
        p->terminal=terminal_open(80,24,dir ? dir : cwd);
        SDL_free(cwd);
        if (!p->terminal) return false;
        p->kind=PANEL_TERMINAL;
    } else if (!init_editor(&p->editor,"",0)) return false;
    return true;
}


// A fresh tab is published only after its explorer or shell opened successfully.
static void new_tool_tab(App *a,Command kind,const char *dir) {
    Workspace *ws=&a->ws;
    if (ws->count==MAX_TABS) { error(a,"All nine tabs are open."); return; }
    Page *next=&ws->pages[ws->count];
    if (!start_panel(&next->panels[0],kind,dir)) { error(a,SDL_GetError()); return; }
    next->layout.count=1;
    ws->count++;
    switch_tab(a,ws->count-1);
}

// Open a pane in the focused one's place, sharing its space, and focus it: an explorer, a
// terminal (both below), or an empty file (to the right or below).
static bool split_pane(App *a,Command cmd) {
    Panel *old=panel(a);
    Tab *t=&page(a)->layout;
    bool stacked=cmd==SPLIT_DOWN || cmd==TERMINAL;
    Rect box=t->boxes[t->focus];
    if ((stacked ? box.h<116 : box.w<148) || t->count==MAX_PANES) {
        error(a,"No space for another pane.");
        return false;
    }
    if (!start_panel(&page(a)->panels[t->count],cmd,old->kind==PANEL_EXPLORER ? old->explorer.dir : NULL)) {
        error(a,SDL_GetError());
        return false;
    }
    split(t,stacked);
    changed_focus(a,old);
    return true;
}

// Open a terminal below the focused pane, or in a new tab when there is no room, and type a
// command into it as if from the keyboard. Its shell runs it once it has started.
static void run_in_terminal(App *a,const char *command) {
    Panel *old=panel(a);
    if (!split_pane(a,TERMINAL)) {
        a->view.notice[0]=0;
        new_tool_tab(a,TERMINAL,old->kind==PANEL_EXPLORER ? old->explorer.dir : NULL);
    }
    Panel *p=panel(a);
    if (p==old || p->kind!=PANEL_TERMINAL || !*command) return;
    terminal_input(p->terminal,command,true);
    terminal_input(p->terminal,"Return",false);
}

// Run a command with its output in a box over the panes, as alt+; does. In an explorer it runs
// in the folder on show.
static bool run_shell(App *a,const char *command) {
    Shell *shell=&a->view.shell;
    if (shell->process) { error(a,"A command is still running."); return false; }
    Panel *p=panel(a);
    SDL_strlcpy(shell->command,command,sizeof shell->command);
    SDL_strlcpy(shell->dir,p->kind==PANEL_EXPLORER ? p->explorer.dir : "",sizeof shell->dir);
    shell_start(shell);
    return true;
}

static void reveal_in_explorer(App *a) {
    Panel *file=panel(a);
    const char *name=file->path ? base_name(file->path) : NULL;
    char *dir=name && name!=file->path ? SDL_strndup(file->path,(size_t)(name-file->path))
                                      : SDL_GetCurrentDirectory();
    if (!dir) { error(a,SDL_GetError()); return; }
    for (int i=0;i<a->ws.count;i++) {
        int tab=(a->ws.active+i)%a->ws.count;
        Page *pg=&a->ws.pages[tab];
        for (int j=0;j<pg->layout.count;j++) {
            Panel *p=&pg->panels[j];
            if (p->kind!=PANEL_EXPLORER || !same_path(dir,p->explorer.dir)) continue;
            a->ws.active=tab;
            pg->layout.focus=j;
            changed_focus(a,file);
            goto found;
        }
    }
    new_tool_tab(a,EXPLORER,dir);
found:
    SDL_free(dir);
    if (name && panel(a)->kind==PANEL_EXPLORER) {
        Explorer *x=&panel(a)->explorer;
        if (!browse(x,x->dir)) { error(a,SDL_GetError()); return; }
        if (*name=='.') x->hide_dots=false;
        if (*x->filter && !SDL_strcasestr(name,x->filter)) x->filter[0]=0;
        filter_entries(x,x->filter);
        select_name(x,name);
    }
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
        answer=ask(a,folders ? "Keep both?" : "Replace existing files?",detail,buttons,folders ? 2 : 3);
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

// Run inside call_lua so runtime errors (including tostring) and deferred reloads
// follow the same path as Lua keybindings. The compiled chunk is argument one.
static int run_snippet(lua_State *L) {
    App *a=lua_touserdata(L,lua_upvalueindex(1));
    lua_call(L,0,LUA_MULTRET);
    int results=lua_gettop(L);
    if (results) {
        luaL_Buffer line;
        luaL_buffinit(L,&line);
        for (int i=1;i<=results;i++) {
            if (i>1) luaL_addstring(&line,"  ");
            luaL_tolstring(L,i,NULL);
            luaL_addvalue(&line);
        }
        luaL_pushresult(&line);
        SDL_strlcpy(a->view.hint,lua_tostring(L,-1),sizeof a->view.hint);
    }
    return 0;
}

static void execute_snippet(App *a) {
    View *v=&a->view;
    lua_State *L=a->map.lua;
    lua_pushlightuserdata(L,a);
    lua_pushcclosure(L,run_snippet,1);
    history_remember(&a->lua_history,v->entry_name);
    a->lua_history.at=a->lua_history.count;
    if (luaL_loadbufferx(L,v->entry_name,strlen(v->entry_name),"=Lua prompt","t")!=LUA_OK) {
        error(a,lua_tostring(L,-1));
        lua_pop(L,2);
        return;
    }
    v->file_action=ENTRY_FILE_IDLE;
    call_lua(a,1);
}

static void run_command_line(App *a);

static void filename_key(App *a,const char *text,Command cmd) {
    View *v=&a->view;
    CommandHistory *history=v->file_action==ENTRY_LUA ? &a->lua_history :
                            v->file_action==ENTRY_COMMAND ? &a->command_history : NULL;
    Explorer *x=&panel(a)->explorer;
    bool filtering=v->file_action==ENTRY_FILTER;
    bool choosing=v->file_action==ENTRY_OPEN || v->file_action==ENTRY_SAVE || v->file_action==ENTRY_MOVE || v->file_action==ENTRY_CWD ||
                  v->file_action==ENTRY_BOOKMARK_ADD || v->file_action==ENTRY_BOOKMARK_EDIT;
    switch (text ? NONE : cmd) {
    case ESCAPE:
        if (filtering) filter_entries(x,x->filter);
        v->file_action=ENTRY_FILE_IDLE;
        return;
    case ACCEPT:
        if (v->file_action==ENTRY_LUA) { execute_snippet(a); return; }
        if (v->file_action==ENTRY_COMMAND) { run_command_line(a); return; }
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
        if (history) {
            const char *entry=history_recall(history,v->entry_name,cmd==MOVE_UP);
            if (entry) open_prompt(v,v->file_action,entry);
        } else if (filtering) explorer_command(a,cmd,1);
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
        if (v->file_action==ENTRY_CWD && !item.directory) continue;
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

static bool change_directory(App *a,const char *path) {
    // The file finder and grep workers resolve names relative to the process directory.
    if (a->view.search.mode) search_reset(&a->view.search);
    note_bookmarks(a,NULL);
    if (!set_working_directory(path)) { error(a,SDL_GetError()); return false; }
    reset_servers(a);
    bookmarks_free(&a->marks);
    return true;
}

static void finish_path(App *a) {
    View *v=&a->view;
    if (!*v->entry_name) return;
    if (v->file_action==ENTRY_MOVE) { finish_move(a); return; }
    if (v->file_action==ENTRY_BOOKMARK_ADD || v->file_action==ENTRY_BOOKMARK_EDIT) {
        finish_bookmark_path(a);
        return;
    }
    char *path=resolve_path(v->entry_name);
    if (!path) { error(a,"Out of memory."); return; }
    bool done=false;
    if (v->file_action==ENTRY_CWD) {
        done=change_directory(a,path);
        if (done) SDL_snprintf(v->hint,sizeof v->hint,"Working directory: %s",path);
    } else if (v->file_action==ENTRY_OPEN && discard(a)) {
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
    if (v->file_action==ENTRY_LUA || v->file_action==ENTRY_COMMAND) return S_COMMAND;
    if (v->file_action==ENTRY_FILTER) return S_FILTER;
    if (v->file_action) return S_FILENAME;
    if (v->popup.kind) return S_POPUP;
    if (v->search.mode) return S_SEARCH;
    if (v->shell.editing) return S_COMMAND;
    switch (kind) {
    case PANEL_EXPLORER: return S_EXPLORER;
    case PANEL_IMAGE: return S_IMAGE;
    case PANEL_CHAT: return S_GLOBAL;
    case PANEL_TERMINAL: return S_TERMINAL;
    default: return S_FILE;
    }
}

// Text boxes are always typed into; panes are in whatever mode they are in.
static Mode input_mode(const View *v,Scope scope,const Panel *p) {
    if (scope==S_SEARCH || scope==S_COMMAND || scope==S_FILENAME || scope==S_FILTER) return INSERT;
    // Lists are moved through as in Normal mode.
    if (scope==S_POPUP) return NORMAL;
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
    if (path) {
        if (target!=OPEN_HERE || !focus_file(a,path)) open_target(a,path,target);
        SDL_free(path);
    }
}
// Popups ----------------------------------------------------------------------------------------
// One list at a time floats over the panes: bookmarks, or any list init.lua makes with ge.popup.
// While one is open it takes the keys of the "popup" scope in init.lua.

static void close_popup(App *a, bool cancelled);
static bool lua_popup_key(App *a, const char *token);
static void lua_choose(App *a, int index, OpenTarget target);

// Bookmarks ---------------------------------------------------------------------------------------

// Fill the bookmarks popup from the list: each file's name, then its folder.
static void bookmark_rows(App *a) {
    Popup *p=&a->view.popup;
    if (p->kind!=POPUP_BOOKMARKS) return;
    int keep=p->selected;
    popup_clear_rows(p);
    for (int i=0;i<a->marks.count;i++) {
        const char *path=a->marks.items[i].path, *name=base_name(path);
        char *folder=SDL_strndup(path,(size_t)(name-path));
        bool added=folder && popup_add(p,name,folder);
        SDL_free(folder);
        if (!added) { error(a,"Out of memory."); break; }
    }
    popup_select(p,keep);
}

// Write the list, and show the change if the popup is open.
static void store_bookmarks(App *a) {
    if (!bookmarks_save(&a->marks)) error(a,SDL_GetError());
    bookmark_rows(a);
}

// Remember the line a bookmarked file was left on, so opening it again returns there.
// only: one pane about to close or be replaced; NULL for every open pane.
static void note_bookmarks(App *a, Panel *only) {
    if (only && (only->kind!=PANEL_EDITOR || !only->path)) return;
    // The popup's rows stand for the list as it is in memory, so leave it alone while open.
    if (a->view.popup.kind==POPUP_BOOKMARKS) return;
    if (!bookmarks_load(&a->marks) || !a->marks.count) return;
    bool changed=false;
    for (int t=0;t<a->ws.count;t++)
        for (int i=0;i<a->ws.pages[t].layout.count;i++) {
            Panel *p=&a->ws.pages[t].panels[i];
            if ((only && p!=only) || p->kind!=PANEL_EDITOR || !p->path) continue;
            int found=bookmark_find(&a->marks,p->path);
            int line=line_of(&p->editor.doc,p->editor.caret.cursor)+1;
            if (found<0 || a->marks.items[found].line==line) continue;
            a->marks.items[found].line=line;
            changed=true;
        }
    if (changed && !bookmarks_save(&a->marks)) error(a,SDL_GetError());
}

// What the focused pane stands for: its file, or the explorer's selected entry.
// NULL when there is nothing; free with SDL_free.
static char *pane_target(App *a, int *line) {
    Panel *p=panel(a);
    *line=0;
    if (p->kind==PANEL_EXPLORER) {
        const Explorer *x=&p->explorer;
        char *path=NULL;
        if (x->count && SDL_asprintf(&path,"%s%s",x->dir,visible_entry(x,x->selected).name)<0) path=NULL;
        return path;
    }
    if ((p->kind!=PANEL_EDITOR && p->kind!=PANEL_IMAGE) || !p->path) return NULL;
    if (p->kind==PANEL_EDITOR) *line=line_of(&p->editor.doc,p->editor.caret.cursor)+1;
    return SDL_strdup(p->path);
}

// Space a: add the file in front to the end of the list.
static void add_bookmark(App *a) {
    int line;
    char *path=pane_target(a,&line);
    if (!path) {
        bool untitled=panel(a)->kind==PANEL_EDITOR;
        SDL_strlcpy(a->view.hint,untitled ? "Save the file first, then bookmark it" : "Nothing to bookmark here",
                    sizeof a->view.hint);
        return;
    }
    // While the popup is open, its rows are the list; otherwise read it fresh.
    bool listing=a->view.popup.kind==POPUP_BOOKMARKS;
    if (!listing && !bookmarks_load(&a->marks)) { error(a,SDL_GetError()); SDL_free(path); return; }
    int found=bookmark_find(&a->marks,path);
    if (found>=0) SDL_snprintf(a->view.hint,sizeof a->view.hint,"Already bookmark %d",found+1);
    else if (!bookmark_add(&a->marks,path,line)) error(a,"Out of memory.");
    else {
        found=a->marks.count-1;
        SDL_snprintf(a->view.hint,sizeof a->view.hint,"Bookmarked as %d",found+1);
        store_bookmarks(a);
    }
    if (listing && found>=0) popup_select(&a->view.popup,found);
    SDL_free(path);
}

// Open bookmark index from the list in memory. A file already open is brought forward as it is;
// otherwise it opens on the line it was left on.
static void open_bookmark(App *a, int index, OpenTarget target) {
    Bookmarks *b=&a->marks;
    if (index<0 || index>=b->count) {
        SDL_snprintf(a->view.hint,sizeof a->view.hint,"No bookmark %d",index+1);
        return;
    }
    int line=b->items[index].line;
    char *path=bookmark_path(b,index);
    if (!path) { error(a,"Out of memory."); return; }
    Panel *from=panel(a);
    if (from->kind==PANEL_EDITOR) push_jump(a,from->editor.caret.cursor);
    bool shown=target==OPEN_HERE && focus_file(a,path);
    if (!shown && (target!=OPEN_HERE || discard(a)) && open_target(a,path,target) && line>0 &&
        panel(a)->kind==PANEL_EDITOR) {
        Editor *e=&panel(a)->editor;
        Tab *t=&page(a)->layout;
        e->caret.cursor=offset_at(&e->doc,line-1,0);
        center_cursor(&e->doc,&e->caret,visible_rows(&a->view,t->boxes[t->focus]));
        normalize(&a->view.modal,e);
    }
    SDL_free(path);
}

// alt+shift+1 to 9: read the list fresh, then open one.
static void jump_bookmark(App *a, int index) {
    if (!bookmarks_load(&a->marks)) { error(a,SDL_GetError()); return; }
    open_bookmark(a,index,OPEN_HERE);
}

// Space e: list the bookmarks, starting on the file in front if it is one.
static void show_bookmarks(App *a) {
    close_popup(a,false);
    if (!bookmarks_load(&a->marks)) { error(a,SDL_GetError()); return; }
    Popup *p=&a->view.popup;
    popup_open(p,POPUP_BOOKMARKS,"Bookmarks","No bookmarks yet",true);
    bookmark_rows(a);
    int line;
    char *here=pane_target(a,&line);
    int found=bookmark_find(&a->marks,here);
    if (found>=0) popup_select(p,found);
    SDL_free(here);
}

// Keys only the bookmarks popup has: add, change, remove and reorder.
static void bookmarks_command(App *a, Command cmd) {
    View *v=&a->view;
    Bookmarks *b=&a->marks;
    int at=v->popup.selected;
    switch (cmd) {
    case CREATE_ENTRY: {
        // Start from the file in front, with its name selected, so typing replaces just that.
        int line;
        char *path=pane_target(a,&line);
        char *name=path ? bookmark_name(b,path) : NULL;
        open_prompt(v,ENTRY_BOOKMARK_ADD,name ? name : "");
        select_stem(v,false);
        SDL_free(name);
        SDL_free(path);
        return;
    }
    case RENAME_ENTRY:
        if (!b->count) return;
        open_prompt(v,ENTRY_BOOKMARK_EDIT,b->items[at].path);
        select_stem(v,false);
        return;
    case DELETE_ENTRY:
        if (!b->count) return;
        SDL_snprintf(v->hint,sizeof v->hint,"Removed %s",base_name(b->items[at].path));
        bookmark_remove(b,at);
        store_bookmarks(a);
        return;
    case LINES_UP: case LINES_DOWN: {
        int to=at+(cmd==LINES_DOWN ? 1 : -1);
        if (to<0 || to>=b->count) return;
        bookmark_swap(b,at,to);
        popup_select(&v->popup,to);
        store_bookmarks(a);
        return;
    }
    default: return;
    }
}

// Return in the path box opened by a (add) or r (change).
static void finish_bookmark_path(App *a) {
    View *v=&a->view;
    Bookmarks *b=&a->marks;
    char *path=resolve_path(v->entry_name);
    if (!path) { error(a,"Out of memory."); return; }
    if (v->file_action==ENTRY_BOOKMARK_ADD) {
        int found=bookmark_find(b,path);
        if (found>=0) SDL_snprintf(v->hint,sizeof v->hint,"Already bookmark %d",found+1);
        else if (!bookmark_add(b,path,0)) error(a,"Out of memory.");
        else found=b->count-1;
        if (found>=0) popup_select(&v->popup,found);
    } else if (!bookmark_rename(b,v->popup.selected,path)) error(a,"Out of memory.");
    SDL_free(path);
    v->file_action=ENTRY_FILE_IDLE;
    store_bookmarks(a);
}

// Any popup ---------------------------------------------------------------------------------------

// Return (or 1 to 9 in a numbered list) picks a row; the popup closes first.
static void choose_popup(App *a, int index, OpenTarget target) {
    Popup *p=&a->view.popup;
    if (!p->count) { close_popup(a,true); return; }
    index=SDL_clamp(index,0,p->count-1);
    if (p->kind==POPUP_LUA) { lua_choose(a,index,target); return; }
    close_popup(a,false);
    open_bookmark(a,index,target);
}

static void popup_command(App *a, Command cmd, const char *name, bool printable) {
    Popup *p=&a->view.popup;
    // Keys here move through the list; none of them is part of an edit for "." to repeat.
    a->interface_key=true;
    if (printable && cmd==NONE && p->numbered && name[0]>='1' && name[0]<='9' && !name[1]) {
        int index=name[0]-'1';
        if (index<p->count) choose_popup(a,index,OPEN_HERE);
        return;
    }
    if (popup_move(p,cmd,popup_rows(&a->view))) return;
    switch (cmd) {
    case ESCAPE: close_popup(a,true); return;
    case ACCEPT: choose_popup(a,p->selected,OPEN_HERE); return;
    case ACCEPT_RIGHT: choose_popup(a,p->selected,OPEN_RIGHT); return;
    case ACCEPT_TAB: choose_popup(a,p->selected,OPEN_TAB); return;
    // The key that opened the bookmarks closes them again.
    case BOOKMARKS:
        if (p->kind==POPUP_BOOKMARKS) close_popup(a,true);
        else show_bookmarks(a);
        return;
    case BOOKMARK_ADD: add_bookmark(a); return;
    default: break;
    }
    if (cmd>=BOOKMARK_1 && cmd<=BOOKMARK_9) {
        close_popup(a,true);
        jump_bookmark(a,cmd-BOOKMARK_1);
        return;
    }
    if (p->kind==POPUP_BOOKMARKS) bookmarks_command(a,cmd);
}

static void play_macro(App *a,char letter,unsigned times);
static void stop_recording(App *a);
static void repeat_change(App *a,unsigned times);

static void dispatch_key(App *a, const char *name, bool printable) {
    Panel *old=panel(a);
    Editor *e=&old->editor;
    Modal *m=&a->view.modal;
    Scope scope=input_scope(&a->view,old->kind);
    Mode mode=input_mode(&a->view,scope,old);
    // Reuse the terminal's scrollback bindings, including user remaps and sequences.
    // act() still dispatches on the actual panel kind.
    if (scope==S_GLOBAL && old->kind==PANEL_CHAT && old->transcript.browsing)
        scope=S_TERMINAL;
    const char *token=printable && !strcmp(name," ") ? "Space" :
                      printable && !strcmp(name,",") ? "Comma" : name;
    // ASTRA-6.2: literal search text takes priority over modal popup bindings.
    if (a->view.popup.kind==POPUP_SESSIONS) {
        session_key(a,name,printable);
        return;
    }
    // A Lua popup's own keys come before any binding.
    if (scope==S_POPUP && !*a->view.sequence && lua_popup_key(a,token)) return;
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

static bool ask_servers(App *a, Question question, bool quiet);

// ctrl+x: offer what the language servers suggest at the cursor, then the words in open files
// that start with what is typed before it. The words show at once; the servers' suggestions go
// in ahead of them as they answer.
static void open_completion(App *a) {
    Panel *p=panel(a);
    Completion *c=&a->view.completion;
    const Document *d=&p->editor.doc;
    size_t cursor=p->editor.caret.cursor, start=completion_start(d,cursor);
    const Document *others[MAX_TABS*MAX_PANES];
    int count=0;
    for (int i=0;i<a->ws.count;i++)
        for (int j=0;j<a->ws.pages[i].layout.count;j++) {
            Panel *q=&a->ws.pages[i].panels[j];
            if (q->kind==PANEL_EDITOR && q!=p) others[count++]=&q->editor.doc;
        }
    completion_open(c,p->id,d,start,cursor,others,count);
    c->waiting=ask_servers(a,ASK_COMPLETION,true);
    a->completion_from=c->waiting ? p->id : 0;
    if (!c->count && !c->waiting) {
        completion_close(c);
        SDL_strlcpy(a->view.hint,"No words to complete",sizeof a->view.hint);
    }
}

static bool word_text(const char *text) {
    for (const unsigned char *c=(const unsigned char *)text; *c; c++)
        if (!SDL_isalnum(*c) && *c!='_' && *c<128) return false;
    return *text!=0;
}

// While the word list is open, the keys of the "complete" scope in init.lua come first.
// Typing more of the word narrows the list; any other key closes it and does what it always does.
static void dispatch(App *a, const char *name, bool printable) {
    Completion *c=&a->view.completion;
    Panel *p=panel(a);
    if (c->panel && (p->kind!=PANEL_EDITOR || p->id!=c->panel || input_scope(&a->view,p->kind)!=S_FILE ||
                     a->view.modal.mode!=INSERT))
        completion_close(c);
    if (!c->panel) { dispatch_key(a,name,printable); return; }
    const char *token=printable && !strcmp(name," ") ? "Space" : printable && !strcmp(name,",") ? "Comma" : name;
    Editor *e=&p->editor;
    // While the list is empty, waiting for servers, its keys do what they always do.
    switch (c->count ? lookup(&a->map,S_COMPLETE,INSERT,token) : NONE) {
    case COMPLETE: case MOVE_DOWN: c->selected=(c->selected+1)%c->count; return;
    case MOVE_UP: c->selected=(c->selected+c->count-1)%c->count; return;
    case ACCEPT: {
        const Choice *chosen=&c->items[c->selected];
        if (!replace(e,SDL_min(chosen->start,e->caret.cursor),e->caret.cursor,choice_text(chosen))) error(a,"Out of memory.");
        completion_close(c);
        a->completion_from=0;
        return;
    }
    default: break;
    }
    // Server suggestions can hold more than a word, such as bg-red-500 or ../path, so with
    // any in the list every character but a space narrows it.
    bool servers=c->waiting;
    for (int i=0;i<c->count && !servers;i++) servers=c->items[i].server;
    bool narrows=printable && (word_text(name) || (servers && !SDL_isspace((unsigned char)*name)));
    if (!narrows) {
        a->completion_from=0;
        completion_close(c);
        dispatch_key(a,name,printable);
        return;
    }
    dispatch_key(a,name,printable);
    p=panel(a);
    if (!c->panel) return;
    if (p->id!=c->panel || a->view.modal.mode!=INSERT) completion_close(c);
    else completion_narrow(c,&p->editor.doc,p->editor.caret.cursor);
}

static bool browse_chat(App *a,Panel *p,Command cmd,const char *key,bool printable) {
    Transcript *t=&p->transcript;
    Modal *m=&t->modal;
    Editor *e=&p->editor;
    if (printable && key[0]>='0' && key[0]<='9' && !key[1] &&
        (cmd==NONE || (m->count && cmd==START))) {
        m->count=SDL_min(9999u,m->count*10+(unsigned)(key[0]-'0'));
        return true;
    }
    if (cmd==ESCAPE || (cmd>=ENTER_INSERT && cmd<=END_INSERT)) {
        if (cmd!=ESCAPE || m->mode==NORMAL) {
            t->browsing=false;
            a->view.chat.scroll=0;
        }
        *m=(Modal){0};
        return true;
    }
    if (cmd==YANK || cmd==YANK_LINE || cmd==COPY_OS || cmd==CUT_OS) {
        size_t lo,hi;
        selection(m,e,&lo,&hi);
        bool whole=m->mode!=VISUAL || cmd==YANK_LINE;
        if (whole) {
            lo=line_start(&e->doc,lo);
            size_t last=hi>lo ? previous(&e->doc,hi) : e->caret.cursor;
            hi=line_end(&e->doc,last);
            if (m->mode==NORMAL) {
                for (unsigned n=1;n<m->count && hi<e->doc.length;n++)
                    hi=line_end(&e->doc,next_char(&e->doc,hi));
            }
        }
        char *clip=SDL_strndup(e->doc.bytes+lo,hi-lo);
        if (clip && set_register(e,clip,whole) && SDL_SetClipboardText(clip))
            SDL_strlcpy(a->view.hint,"Copied",sizeof a->view.hint);
        else error(a,"Could not copy chat text.");
        SDL_free(clip);
        *m=(Modal){0};
        return true;
    }
    if ((cmd>=MOVE_LEFT && cmd<=WORD_END) || (cmd>=FIRST_LINE && cmd<=SCREEN_BOTTOM) ||
        cmd==SELECT_CHAR || cmd==SELECT_LINE || cmd==LINE_TEXT ||
        (cmd>=WORD_LEFT && cmd<=SMART_HOME) || cmd==HALF_UP || cmd==HALF_DOWN || cmd==CENTER_VIEW) {
        transcript_move(t,e,cmd);
        return true;
    }
    unsigned count=m->count ? m->count : 1;
    m->count=0;
    if (cmd==FIND_NEXT || cmd==FIND_PREV) {
        while (count--) if (!*e->query || !find_match(e,e->query,(cmd==FIND_PREV)!=e->backward,false)) {
            SDL_strlcpy(a->view.hint,"No match",sizeof a->view.hint);
            break;
        }
        return true;
    }
    return cmd<COMMAND_LINE || cmd==PASTE || cmd==TERM_ENTER;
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
    if (cmd==COMMAND_PALETTE) {
        a->interface_key=true;
        if (s->mode==COMMAND_PALETTE) search_reset(s);
        else if (scope==S_FILE || scope==S_TERMINAL || scope==S_IMAGE || scope==S_EXPLORER || old->kind==PANEL_CHAT) {
            s->mode=COMMAND_PALETTE;
            s->origin=e->caret;
            s->palette_map=&a->map;
            s->palette_scope=scope;
            s->palette_mode=input_mode(&a->view,scope,old);
            search_update(s,e);
        }
        return;
    }
    if (cmd>=ZOOM_IN && cmd<=ZOOM_RESET) { zoom(a,cmd); return; }
    if (cmd==RELOAD) {
        // A Lua function cannot reload the state it is running in, so that waits for it to return.
        if (a->in_binding) a->reload_later=true;
        else reload_map(a);
        return;
    }
    if (cmd==MAXIMIZE_WINDOW) {
        SDL_WindowFlags flags=SDL_GetWindowFlags(a->window);
        if (!(flags & SDL_WINDOW_FULLSCREEN)) {
            bool ok=flags & SDL_WINDOW_MAXIMIZED ? SDL_RestoreWindow(a->window) : SDL_MaximizeWindow(a->window);
            if (!ok) error(a,SDL_GetError());
        }
        return;
    }
    if (cmd==FULLSCREEN) {
        bool full=(SDL_GetWindowFlags(a->window) & SDL_WINDOW_FULLSCREEN)!=0;
        if (!SDL_SetWindowFullscreen(a->window,!full)) error(a,SDL_GetError());
        return;
    }
    OpenTarget destination=cmd==ACCEPT_RIGHT ? OPEN_RIGHT : cmd==ACCEPT_TAB ? OPEN_TAB : OPEN_HERE;
    if (a->view.file_action) { filename_key(a,text,cmd); return; }
    if (scope==S_POPUP) { popup_command(a,cmd,name,printable); return; }
    if (scope==S_SEARCH) {
        if (s->mode==COMMAND_PALETTE) a->interface_key=true;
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
    // While a command's output shows, the copy key copies all of it and leaves it up.
    if (cmd==COPY_OS && shell->visible && !shell->editing) {
        a->interface_key=true;
        if (!*shell->output) SDL_strlcpy(a->view.hint,"No output to copy",sizeof a->view.hint);
        else if (SDL_SetClipboardText(shell->output)) SDL_strlcpy(a->view.hint,"Output copied",sizeof a->view.hint);
        else error(a,SDL_GetError());
        return;
    }
    if (old->kind==PANEL_CHAT && old->transcript.browsing &&
        browse_chat(a,old,cmd,name,printable)) return;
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
            Terminal *next=terminal_open(term->cols,term->rows,term->start_dir);
            if (next) { terminal_close(term); old->terminal=next; }
            else error(a,SDL_GetError());
        } else if (cmd==PASTE) {
            char *clip=clipboard_text(true);
            if (clip) terminal_paste(term,clip);
            SDL_free(clip);
        }
        else if (cmd==TERM_ENTER) terminal_input(term,"Return",false);
        // AltGr and the right alt key type characters, which already arrive as text.
        else if (!printable && SDL_strstr(name,"alt+") &&
                 (SDL_strstr(name,"ctrl+") || !(SDL_GetModState() & SDL_KMOD_LALT))) return;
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
    bool chat_find=old->kind==PANEL_CHAT && old->transcript.browsing && cmd==FIND_TEXT;
    if (scope!=S_FILE && !terminal_find && !chat_find && (cmd<COMMAND_LINE || cmd==SAVE_FILE || cmd==SAVE_AS || cmd==PASTE ||
        (cmd>=HALF_DOWN && cmd<=FIND_PREV))) return;
    if (cmd==NONE && printable && m->mode==INSERT) {
        if (!type_insert_text(e,name,syntax_for(&a->map,old->path),a->map.auto_indent,m->overwrite)) error(a,"Out of memory.");
        return;
    }
    if (cmd<COMMAND_LINE) {
        size_t pos=e->caret.cursor;
        bool far=!m->pending && (cmd==FIRST_LINE || cmd==LAST_LINE || cmd==TOP_OF_FILE || cmd==END_OF_FILE ||
                                 (cmd>=MATCH_PAIR && cmd<=PARAGRAPH_DOWN));
        m->rows=visible_rows(&a->view,t->boxes[t->focus]);
        m->auto_indent=a->map.auto_indent;
        m->syntax=syntax_for(&a->map,old->path);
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
    case COMPLETE:
        // Part of the typing, so "." brings the same word back.
        a->interface_key=false;
        if (scope==S_FILE && m->mode==INSERT) open_completion(a);
        return;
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
    case BOOKMARKS: show_bookmarks(a); return;
    case BOOKMARK_ADD: add_bookmark(a); return;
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
    case SET_CWD: {
        char *here=SDL_GetCurrentDirectory();
        const char *seed=old->kind==PANEL_EXPLORER ? old->explorer.dir : here;
        if (!seed || strlen(seed)>=sizeof a->view.entry_name) error(a,"Cannot display the working directory.");
        else {
            open_prompt(&a->view,ENTRY_CWD,seed);
            a->view.entry_anchor=0;
        }
        SDL_free(here);
        return;
    }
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
    case LUA_EXECUTOR: case COMMAND_PROMPT:
        shell->visible=false;
        // Other windows may have added to the history since it was last read.
        history_load(cmd==LUA_EXECUTOR ? &a->lua_history : &a->command_history);
        open_prompt(&a->view,cmd==LUA_EXECUTOR ? ENTRY_LUA : ENTRY_COMMAND,"");
        return;
    case NEW_EXPLORER: case NEW_TERMINAL:
        new_tool_tab(a,cmd==NEW_TERMINAL ? TERMINAL : EXPLORER,
                     old->kind==PANEL_EXPLORER ? old->explorer.dir : NULL);
        return;
    case REVEAL_IN_EXPLORER:
        if (scope==S_FILE || scope==S_IMAGE) reveal_in_explorer(a);
        return;
    case NEW_TAB: new_tab(a); return;
    case CLOSE_TAB: close_tab(a); return;
    case NEW_WINDOW: if (!start_new_window()) error(a,SDL_GetError()); return;
    case NEXT_TAB: switch_tab(a,(a->ws.active+1)%a->ws.count); return;
    case PREVIOUS_TAB: switch_tab(a,(a->ws.active+a->ws.count-1)%a->ws.count); return;
    case EXPLORER: case TERMINAL: case SPLIT_RIGHT: case SPLIT_DOWN: split_pane(a,cmd); return;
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
        if (cmd>=BOOKMARK_1 && cmd<=BOOKMARK_9) jump_bookmark(a,cmd-BOOKMARK_1);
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
    // Every key of a long Insert session lands here, so the list grows by doubling.
    if (macro->count==macro->capacity) {
        int capacity=macro->capacity ? 2*macro->capacity : 16;
        Step *grown=SDL_realloc(macro->steps,(size_t)capacity*sizeof *grown);
        if (!grown) return false;
        macro->steps=grown;
        macro->capacity=capacity;
    }
    char *copy=SDL_strdup(text);
    if (!copy) return false;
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
        a->change_panel=panel(a)->id;
        a->change_from=panel(a)->editor.current;
    }
    a->interface_key=false;
    dispatch(a,text,printable);
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR || p->id!=a->change_panel) { clear_macro(&a->typing); return; }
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

// Each tab has at most one chat pane. Only the transcript, draft and worker
// are shared, so moving or closing a pane never invalidates a pending request.
static void toggle_chat_focus(App *a) {
    Page *pg=page(a);
    Tab *t=&pg->layout;
    Panel *old=panel(a);
    if (old->kind==PANEL_CHAT) {
        if (t->count==1) return;
        int target=(t->focus+1)%t->count;
        for (int i=0;i<t->count;i++)
            if (pg->panels[i].id==old->transcript.origin) target=i;
        t->focus=target;
        changed_focus(a,old);
        return;
    }
    size_t lo=0,hi=0;
    if (a->map.chat.prefill && old->kind==PANEL_EDITOR)
        selection(&a->view.modal,&old->editor,&lo,&hi);
    int found=-1;
    for (int i=0;i<t->count;i++)
        if (pg->panels[i].kind==PANEL_CHAT) { found=i; break; }
    if (found>=0) {
        t->focus=found;
        changed_focus(a,old);
    } else {
        Rect box=t->boxes[t->focus];
        if (!split_pane(a,SPLIT_RIGHT)) return;
        panel(a)->kind=PANEL_CHAT;
        panel(a)->transcript.origin=old->id;
        // Only seed the new branch. Normal layout owns its ratio thereafter.
        int width=a->map.chat.width;
        if (!width) width=SDL_clamp(box.w/3,340,560);
        int branch=t->count-2;
        t->branches[branch].area=box;
        drag_divider(t,branch,box.w-1-SDL_min(width,box.w/2));
    }
    chat_focus(&a->view.chat,hi>lo ? old->editor.doc.bytes+lo : NULL,hi-lo);
}

static bool chat_typing(App *a) {
    return panel(a)->kind==PANEL_CHAT && !panel(a)->transcript.browsing && input_scope(&a->view,PANEL_CHAT)==S_GLOBAL;
}

static void pane_normal(App *a) {
    Panel *p=panel(a);
    View *v=&a->view;
    if (v->popup.kind) return;
    if (v->search.mode) act(a,ESCAPE,"Escape",false);
    if (v->file_action) filename_key(a,NULL,ESCAPE);
    if (v->shell.editing) shell_input(&v->shell,NULL,ESCAPE);
    completion_close(&v->completion);
    v->sequence[0]=0;
    a->macro_wait=NONE;
    if (p->kind==PANEL_EDITOR && v->modal.mode==INSERT) {
        v->modal.seeking=NONE;
        execute(&v->modal,&p->editor,ESCAPE);
    }
    v->modal=(Modal){0};
    switch (p->kind) {
    case PANEL_TERMINAL:
        if (!p->terminal->browsing) terminal_browse(p->terminal,true);
        p->terminal->selected=false;
        break;
    case PANEL_EXPLORER:
        p->explorer.range=0;
        break;
    case PANEL_CHAT: {
        Transcript *t=&p->transcript;
        if (!transcript_update(t,&p->editor,v->chat.messages,&a->map.chat,v->chat_revision)) {
            error(a,"Cannot load chat text.");
            return;
        }
        if (!t->browsing) {
            size_t start=p->editor.doc.length;
            if (v->chat.scroll && t->rows)
                start=t->starts[SDL_min(t->rows-1,t->first+t->visible/2)];
            p->editor.caret.cursor=start;
        }
        t->modal=(Modal){0};
        normalize(&t->modal,&p->editor);
        t->browsing=true;
        break;
    }
    case PANEL_EDITOR: case PANEL_IMAGE: break;
    }
}

static void key(App *a, SDL_KeyboardEvent k) {
    bool ctrl=(k.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI))!=0;
    bool alt=(k.mod & SDL_KMOD_ALT)!=0;
    View *v=&a->view;
    if (alt && !ctrl && (k.mod & SDL_KMOD_SHIFT) && k.key==SDLK_N) {
        if (!k.repeat) pane_normal(a);
        return;
    }
    if (alt && !ctrl && (k.mod & SDL_KMOD_SHIFT) && k.key==SDLK_V && chat_typing(a)) {
        if (!k.repeat) {
            pane_normal(a);
            if (panel(a)->transcript.browsing) act(a,SELECT_CHAR,"alt+shift+v",false);
        }
        return;
    }
    if (alt && !ctrl && k.key==SDLK_APOSTROPHE) {
        if (k.repeat || v->popup.kind || v->search.mode || v->file_action || v->shell.editing) return;
        toggle_chat_focus(a);
        return;
    }
    if (panel(a)->kind==PANEL_CHAT && input_scope(v,PANEL_CHAT)==S_GLOBAL) {
        if (ctrl && k.key==SDLK_C && panel(a)->transcript.browsing) {
            if (!k.repeat) act(a,COPY_OS,"ctrl+c",false);
            return;
        }
        if (k.key==SDLK_ESCAPE && !panel(a)->transcript.browsing) { if (!k.repeat) toggle_chat_focus(a); return; }
        if (ctrl && k.key==SDLK_W) { if (!k.repeat) close_focused(a); return; }
    }
    const char *name=NULL;
    char letter[2]={0};
    switch (k.key) {
    // Holding shift for a capital must not cancel a pending count or operator.
    case SDLK_LSHIFT: case SDLK_RSHIFT: case SDLK_LCTRL: case SDLK_RCTRL: case SDLK_LALT: case SDLK_RALT:
    case SDLK_LGUI: case SDLK_RGUI: case SDLK_MODE: case SDLK_CAPSLOCK: case SDLK_NUMLOCKCLEAR: return;
    case SDLK_SPACE:
        if (!ctrl && !alt) return;
        name="Space"; break;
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
    SDL_snprintf(token,sizeof token,"%s%s%s%s",ctrl ? "ctrl+" : "",alt ? "alt+" : "",
                 (k.mod & SDL_KMOD_SHIFT) ? "shift+" : "",name);
    if (chat_typing(a)) {
        Command cmd=lookup(&a->map,S_GLOBAL,INSERT,token);
        if (cmd==NONE || cmd==COPY_OS || cmd==PASTE) {
            if (cmd==COPY_OS || cmd==PASTE) {
                k.key=cmd==COPY_OS ? SDLK_C : SDLK_V;
                k.mod|=SDL_KMOD_CTRL;
            }
            chat_key(&v->chat,k);
            return;
        }
    }
    if (ctrl && k.repeat) {
        Scope scope=input_scope(&a->view,panel(a)->kind);
        Command repeat=lookup(&a->map,scope,input_mode(&a->view,scope,panel(a)),token);
        // Holding ctrl repeats only keys that are safe to repeat, and every key a terminal gets.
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
    completion_close(&v->completion);
    if (v->file_action || v->search.mode || v->popup.kind || a->pointer_button) return;
    SDL_Keymod mods=SDL_GetModState();
    char token[48];
    SDL_snprintf(token,sizeof token,"%s%s%sMouse%u",
                 mods & (SDL_KMOD_CTRL|SDL_KMOD_GUI) ? "ctrl+" : "",
                 mods & SDL_KMOD_ALT ? "alt+" : "",
                 mods & SDL_KMOD_SHIFT ? "shift+" : "",(unsigned)button.button);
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
            // The first ctrl+click also keeps the entry that was already current.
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
    if (v->file_action || v->search.mode || v->popup.kind) return;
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
    } else if (item->kind==PANEL_CHAT) {
        Transcript *t=&item->transcript;
        if (t->browsing) {
            t->modal.count=(unsigned)SDL_abs(lines);
            transcript_move(t,&item->editor,lines>0 ? MOVE_UP : MOVE_DOWN);
            t->first=SDL_max(0,t->first-lines);
        } else v->chat.scroll=SDL_max(0,v->chat.scroll+lines);
    }
    else if (item->kind==PANEL_IMAGE) item->image.pan_y-=lines*16;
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
        change_directory(a,path);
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
    lua_pushinteger(L,line_of(d,cursor)+1);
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

// ge.shell(command): run a command, showing its output as alt+; does.
static int ge_shell(lua_State *L) {
    App *a=app_for(L);
    const char *command=luaL_checkstring(L,1);
    if (a->view.shell.process) return luaL_error(L,"a command is still running");
    run_shell(a,command);
    return 0;
}

// ge.terminal(command): open a terminal below the focused pane (or in a new tab when there is
// no room) and run the command in it. Without a command it just opens the terminal.
static int ge_terminal(lua_State *L) {
    App *a=app_for(L);
    run_in_terminal(a,luaL_optstring(L,1,""));
    return 0;
}

// ge.command(name, function(args, bang)): a command of your own for the ":" command line.
// args is the text after the name, trimmed ("" for none); bang is true for ":name!".
// It works while init.lua loads, and one named like a built-in command replaces it.
#define USER_COMMANDS "ge.commands"
static int ge_command(lua_State *L) {
    const char *name=luaL_checkstring(L,1);
    luaL_checktype(L,2,LUA_TFUNCTION);
    bool valid=*name && !SDL_isdigit((unsigned char)*name);
    for (const char *c=name;*c;c++) valid&=SDL_isalnum((unsigned char)*c) || *c=='_';
    if (!valid) return luaL_error(L,"command names are letters, digits and _, not starting with a digit: '%s'",name);
    lua_getfield(L,LUA_REGISTRYINDEX,USER_COMMANDS);
    lua_pushvalue(L,2);
    lua_setfield(L,-2,name);
    lua_pop(L,1);
    return 0;
}

// ge.state: a table for your own values that outlives reloading init.lua (F5), so init.lua can
// read what an earlier run of it, or a key's function, put there. Strings, numbers, booleans and
// tables of them carry over; functions cannot, as each reload starts a fresh Lua.
//   ge.state.theme = "classic"                  set a field
//   local state = ge.state()                    the table itself
//   ge.state({ theme = "classic", size = 16 })  set several fields at once
// The values last as long as this window; closing ge clears them.
enum { STATE_DEPTH=32 };
static bool carried(int type) {
    return type==LUA_TBOOLEAN || type==LUA_TNUMBER || type==LUA_TSTRING || type==LUA_TTABLE;
}

// Push onto one Lua state a copy of a value in another. seen_from and seen_to are tables, one in
// each state, matching every table copied so far with its copy, so a table that appears twice is
// copied once and both places share it, as they did before; one holding itself works too.
// Tables nested deeper than STATE_DEPTH are left out.
static void copy_value(lua_State *from, int index, lua_State *to, int seen_from, int seen_to, int depth) {
    luaL_checkstack(to,4,"ge.state is too deep");
    switch (lua_type(from,index)) {
    case LUA_TBOOLEAN: lua_pushboolean(to,lua_toboolean(from,index)); return;
    case LUA_TNUMBER:
        if (lua_isinteger(from,index)) lua_pushinteger(to,lua_tointeger(from,index));
        else lua_pushnumber(to,lua_tonumber(from,index));
        return;
    case LUA_TSTRING: {
        size_t n;
        const char *text=lua_tolstring(from,index,&n);
        lua_pushlstring(to,text,n);
        return;
    }
    case LUA_TTABLE: {
        if (depth>=STATE_DEPTH || !lua_checkstack(from,3)) break;
        index=lua_absindex(from,index);
        lua_pushvalue(from,index);
        if (lua_rawget(from,seen_from)==LUA_TNUMBER) {
            lua_rawgeti(to,seen_to,lua_tointeger(from,-1));
            lua_pop(from,1);
            return;
        }
        lua_pop(from,1);
        lua_Integer id=(lua_Integer)lua_rawlen(to,seen_to)+1;
        lua_newtable(to);
        lua_pushvalue(to,-1);
        lua_rawseti(to,seen_to,id);
        lua_pushvalue(from,index);
        lua_pushinteger(from,id);
        lua_rawset(from,seen_from);
        lua_pushnil(from);
        while (lua_next(from,index)) {
            int key=lua_type(from,-2);
            if (key!=LUA_TTABLE && carried(key) && carried(lua_type(from,-1))) {
                copy_value(from,-2,to,seen_from,seen_to,depth+1);
                copy_value(from,-1,to,seen_from,seen_to,depth+1);
                lua_rawset(to,-3);
            }
            lua_pop(from,1);
        }
        return;
    }
    default: break;
    }
    lua_pushnil(to);
}

// ge.state(fields): set each field given, and return the table.
static int call_state(lua_State *L) {
    if (!lua_isnoneornil(L,2)) {
        luaL_checktype(L,2,LUA_TTABLE);
        lua_pushnil(L);
        while (lua_next(L,2)) {
            lua_pushvalue(L,-2);
            lua_insert(L,-2);
            lua_settable(L,1);
        }
    }
    lua_settop(L,1);
    return 1;
}

// Make ge.state in a new Lua state, with the values of the one it replaces.
static void make_state(lua_State *L, lua_State *old) {
    int top=old ? lua_gettop(old) : 0;
    lua_pushnil(L);
    if (old && old!=L && lua_getglobal(old,"ge")==LUA_TTABLE && lua_getfield(old,-1,"state")==LUA_TTABLE) {
        lua_pop(L,1);
        lua_newtable(old);
        lua_newtable(L);
        int seen_from=lua_gettop(old), seen_to=lua_gettop(L);
        copy_value(old,-2,L,seen_from,seen_to,0);
        lua_remove(L,seen_to);
    }
    if (old && old!=L) lua_settop(old,top);
    if (!lua_istable(L,-1)) {
        lua_pop(L,1);
        lua_newtable(L);
    }
    lua_newtable(L);
    lua_pushcfunction(L,call_state);
    lua_setfield(L,-2,"__call");
    lua_setmetatable(L,-2);
    lua_getglobal(L,"ge");
    lua_insert(L,-2);
    lua_setfield(L,-2,"state");
    lua_pop(L,1);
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

// Popups from Lua -------------------------------------------------------------------------------
// ge.popup{...} opens a list. ge keeps the table and reads it again after each of its functions
// runs, so a function can change popup.items or popup.title and the list shows the change.
// Fields are read directly (rawget), so a table with metatables behaves as a plain one.

static const char *const places[]={[OPEN_HERE]="here",[OPEN_RIGHT]="right",[OPEN_TAB]="tab"};

// Field name of the table at index t onto the stack.
static int raw_field(lua_State *L, int t, const char *name) {
    lua_pushstring(L,name);
    return lua_rawget(L,t);
}

// Read title, empty, numbered and items from the table at index t into the open popup.
// On a mistake nothing changes and the message says what is wrong.
static const char *read_popup(App *a, lua_State *L, int t) {
    static char problem[160];
    Popup *p=&a->view.popup;
    int top=lua_gettop(L);
    const char *texts[2]={NULL,NULL};
    static const char *const text_fields[2]={"title","empty"};
    for (int i=0;i<2;i++) {
        int type=raw_field(L,t,text_fields[i]);
        if (type!=LUA_TNIL && type!=LUA_TSTRING) {
            SDL_snprintf(problem,sizeof problem,"popup %s must be a string",text_fields[i]);
            lua_settop(L,top);
            return problem;
        }
        texts[i]=lua_tostring(L,-1);
    }
    int type=raw_field(L,t,"numbered");
    if (type!=LUA_TNIL && type!=LUA_TBOOLEAN) { lua_settop(L,top); return "popup numbered must be true or false"; }
    bool numbered=lua_toboolean(L,-1);
    type=raw_field(L,t,"items");
    if (type!=LUA_TNIL && type!=LUA_TTABLE) { lua_settop(L,top); return "popup items must be a list"; }
    int items=lua_gettop(L), n=type==LUA_TTABLE ? (int)lua_rawlen(L,items) : 0;
    // Check every item before changing anything, so a mistake leaves the list as it was.
    for (int i=1;i<=n;i++) {
        int kind=lua_rawgeti(L,items,i);
        bool fine=kind==LUA_TSTRING || kind==LUA_TNUMBER;
        if (kind==LUA_TTABLE) {
            int item=lua_gettop(L);
            fine=raw_field(L,item,"text")==LUA_TSTRING;
            int detail=raw_field(L,item,"detail");
            fine=fine && (detail==LUA_TNIL || detail==LUA_TSTRING);
        }
        lua_settop(L,items);
        if (!fine) {
            SDL_snprintf(problem,sizeof problem,"popup item %d must be a string or {text=, detail=}",i);
            lua_settop(L,top);
            return problem;
        }
    }
    SDL_strlcpy(p->title,texts[0] ? texts[0] : "",sizeof p->title);
    SDL_strlcpy(p->empty,texts[1] ? texts[1] : "Nothing here",sizeof p->empty);
    p->numbered=numbered;
    int keep=p->selected;
    popup_clear_rows(p);
    for (int i=1;i<=n;i++) {
        int item=lua_gettop(L)+1;
        const char *text, *detail=NULL;
        if (lua_rawgeti(L,items,i)==LUA_TTABLE) {
            raw_field(L,item,"text");
            raw_field(L,item,"detail");
            text=lua_tostring(L,-2);
            detail=lua_tostring(L,-1);
        } else text=lua_tostring(L,-1);
        bool added=popup_add(p,text,detail);
        lua_settop(L,items);
        if (!added) { lua_settop(L,top); return "out of memory"; }
    }
    popup_select(p,keep);
    lua_settop(L,top);
    return NULL;
}

// Push items[index+1] of the popup table at t, or nil.
static void push_item(lua_State *L, int t, int index) {
    if (raw_field(L,t,"items")==LUA_TTABLE && index>=0) {
        lua_rawgeti(L,-1,index+1);
        lua_remove(L,-2);
    } else {
        lua_pop(L,1);
        lua_pushnil(L);
    }
}

// After one of the popup's functions ran: show what it changed, if the popup is still open.
static void reread_popup(App *a, unsigned serial) {
    Popup *p=&a->view.popup;
    lua_State *L=a->map.lua;
    if (p->kind!=POPUP_LUA || p->serial!=serial || !L) return;
    lua_rawgeti(L,LUA_REGISTRYINDEX,p->ref);
    const char *problem=read_popup(a,L,lua_gettop(L));
    lua_pop(L,1);
    if (problem) error(a,problem);
}

// Close the popup. Cancelling it (Escape) runs a Lua popup's on_close first.
static void close_popup(App *a, bool cancelled) {
    Popup *p=&a->view.popup;
    lua_State *L=a->map.lua;
    if (p->kind!=POPUP_LUA || !L) { popup_close(p); return; }
    bool call=false;
    if (cancelled) {
        lua_rawgeti(L,LUA_REGISTRYINDEX,p->ref);
        raw_field(L,lua_gettop(L),"on_close");
        lua_remove(L,-2);
        call=lua_isfunction(L,-1);
        if (!call) lua_pop(L,1);
    }
    luaL_unref(L,LUA_REGISTRYINDEX,p->ref);
    popup_close(p);
    if (call) call_lua(a,0);
}

// A key the popup's keys table names: call its function with the row, the item and the popup.
static bool lua_popup_key(App *a, const char *token) {
    Popup *p=&a->view.popup;
    lua_State *L=a->map.lua;
    if (p->kind!=POPUP_LUA || !L) return false;
    int base=lua_gettop(L);
    lua_rawgeti(L,LUA_REGISTRYINDEX,p->ref);
    if (raw_field(L,base+1,"keys")!=LUA_TTABLE) { lua_settop(L,base); return false; }
    if (raw_field(L,base+2,token)!=LUA_TFUNCTION && strchr(token,'+')) {
        char legacy[48];
        SDL_strlcpy(legacy,token,sizeof legacy);
        key_modifiers(legacy,true);
        lua_pop(L,1);
        raw_field(L,base+2,legacy);
    }
    if (!lua_isfunction(L,-1)) {
        lua_settop(L,base);
        return false;
    }
    if (p->count) lua_pushinteger(L,p->selected+1);
    else lua_pushnil(L);
    push_item(L,base+1,p->count ? p->selected : -1);
    lua_pushvalue(L,base+1);
    // Leave just the function and its three arguments.
    lua_remove(L,base+2);
    lua_remove(L,base+1);
    unsigned serial=p->serial;
    a->interface_key=true;
    call_lua(a,3);
    reread_popup(a,serial);
    return true;
}

// Return on a row: close the popup, then call on_choose(index, item, where).
static void lua_choose(App *a, int index, OpenTarget target) {
    Popup *p=&a->view.popup;
    lua_State *L=a->map.lua;
    int base=lua_gettop(L);
    lua_rawgeti(L,LUA_REGISTRYINDEX,p->ref);
    bool call=raw_field(L,base+1,"on_choose")==LUA_TFUNCTION;
    lua_pushinteger(L,index+1);
    push_item(L,base+1,index);
    lua_pushstring(L,places[target]);
    lua_remove(L,base+1);
    luaL_unref(L,LUA_REGISTRYINDEX,p->ref);
    popup_close(p);
    if (call) call_lua(a,3);
    else lua_settop(L,base);
}

// ge.popup{title=, items=, numbered=, selected=, empty=, on_choose=, on_close=, keys=}
static int ge_popup(lua_State *L) {
    App *a=app_for(L);
    luaL_checktype(L,1,LUA_TTABLE);
    Popup *p=&a->view.popup;
    // A new popup replaces the old one without its on_close.
    close_popup(a,false);
    popup_open(p,POPUP_LUA,"","",false);
    const char *problem=read_popup(a,L,1);
    if (problem) {
        popup_close(p);
        return luaL_error(L,"%s",problem);
    }
    if (raw_field(L,1,"selected")==LUA_TNUMBER) popup_select(p,(int)lua_tointeger(L,-1)-1);
    lua_pop(L,1);
    lua_pushvalue(L,1);
    p->ref=luaL_ref(L,LUA_REGISTRYINDEX);
    return 0;
}

// ge.popup_close(): close the Lua popup that is open, without its on_close.
static int ge_popup_close(lua_State *L) {
    App *a=app_for(L);
    if (a->view.popup.kind==POPUP_LUA) close_popup(a,false);
    return 0;
}

// ge.popup_select(n): move the selection to row n (from 1).
static int ge_popup_select(lua_State *L) {
    App *a=app_for(L);
    lua_Integer n=luaL_checkinteger(L,1);
    if (a->view.popup.kind==POPUP_LUA) popup_select(&a->view.popup,(int)SDL_clamp(n,1,100000)-1);
    return 0;
}

static int ge_sessions(lua_State *L) {
    App *a=app_for(L);
    View *v=&a->view;
    if (!v->file_action && !v->search.mode && !v->popup.kind && !v->shell.editing)
        session_command(a,"list");
    return 0;
}

static void lua_api(lua_State *L, void *user) {
    static const luaL_Reg functions[]={
        {"sessions",ge_sessions},{"run",ge_run},{"message",ge_message},{"mode",ge_mode},{"path",ge_path},
        {"cursor",ge_cursor},{"set_cursor",ge_set_cursor},{"line",ge_line},
        {"line_count",ge_line_count},{"text",ge_text},{"selection",ge_selection},
        {"insert",ge_insert},{"set_line",ge_set_line},{"open",ge_open},{"shell",ge_shell},
        {"entry",ge_entry},{"popup",ge_popup},{"popup_close",ge_popup_close},
        {"popup_select",ge_popup_select},{"terminal",ge_terminal},{"command",ge_command},{NULL,NULL}
    };
    lua_getglobal(L,"ge");
    lua_pushlightuserdata(L,user);
    luaL_setfuncs(L,functions,1);
    lua_pop(L,1);
    lua_newtable(L);
    lua_setfield(L,LUA_REGISTRYINDEX,USER_COMMANDS);
    // The state init.lua last ran in is still open while the new one loads.
    App *a=user;
    make_state(L,a->map.lua);
}

// Call the function under nargs arguments on the Lua stack. ge's functions work inside it, and
// an error stops it and shows in the status bar. A function can lead to another (a key's function
// choosing in a popup, say); reloading init.lua waits until the first one returns, as the state
// they run in goes with it. Nothing may be left on the stack across this call for that reason.
static void call_lua(App *a, int nargs) {
    lua_State *L=a->map.lua;
    bool first=!a->in_binding;
    a->in_binding=true;
    if (lua_pcall(L,nargs,0,0)!=LUA_OK) {
        const char *why=lua_tostring(L,-1);
        error(a,why ? why : "A Lua function failed.");
        lua_pop(L,1);
    }
    if (!first) return;
    a->in_binding=false;
    if (a->reload_later) {
        a->reload_later=false;
        reload_map(a);
    }
}

// A key bound to a function: call it with the count typed before the key (1 if none).
static void run_binding(App *a, int ref) {
    lua_State *L=a->map.lua;
    if (!L) return;
    unsigned count=a->view.modal.count;
    a->view.modal.count=0;
    lua_rawgeti(L,LUA_REGISTRYINDEX,ref);
    lua_pushinteger(L,count ? count : 1);
    call_lua(a,1);
}

// The ":" command line ---------------------------------------------------------------------------
// Like Vim's: a line number goes to that line, and the rest are commands, some with text after
// them. Commands from ge.command in init.lua come first, then the built-in ones below, then the
// name of any action a key can be bound to (":split_right", ":reload").

// Go to a line of the file in front, counted from 1, at its first character after the indent.
static void go_to_line(App *a,long long number) {
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR) { error(a,"Line numbers go to a line in a file."); return; }
    Editor *e=&p->editor;
    int line=(int)SDL_clamp(number,1,(long long)SDL_MAX_SINT32)-1;
    size_t pos=offset_at(&e->doc,line,0);
    while (pos<e->doc.length && (e->doc.bytes[pos]==' ' || e->doc.bytes[pos]=='\t')) pos++;
    push_jump(a,e->caret.cursor);
    e->caret.cursor=pos;
    a->view.modal=(Modal){0};
    normalize(&a->view.modal,e);
}

// Save the file in front: to path, or where it came from, or else ask where.
static bool save_command(App *a,const char *path) {
    Panel *p=panel(a);
    if (p->kind!=PANEL_EDITOR) { error(a,"Only a file can be saved."); return false; }
    if (!*path && !p->path) { prompt_path(a,ENTRY_SAVE); return false; }
    if (!*path) return save(a,p->path);
    char *full=resolve_path(path);
    bool ok=full && save(a,full);
    SDL_free(full);
    return ok;
}

// Close the pane in front. With force, unsaved changes are dropped without asking.
static void quit_command(App *a,bool force) {
    if (force) panel(a)->editor.doc.dirty=false;
    close_focused(a);
}

static bool user_command(App *a,const char *name,const char *args,bool bang) {
    lua_State *L=a->map.lua;
    if (!L) return false;
    lua_getfield(L,LUA_REGISTRYINDEX,USER_COMMANDS);
    if (lua_getfield(L,-1,name)!=LUA_TFUNCTION) { lua_pop(L,2); return false; }
    lua_remove(L,-2);
    lua_pushstring(L,args);
    lua_pushboolean(L,bang);
    call_lua(a,2);
    return true;
}

#include "sessions.h" /* ASTRA-6.2: session commands and persistence */

static void run_command_line(App *a) {
    View *v=&a->view;
    char line[sizeof v->entry_name];
    SDL_strlcpy(line,v->entry_name,sizeof line);
    v->file_action=ENTRY_FILE_IDLE;
    history_remember(&a->command_history,line);
    // Leading spaces and extra colons, as in "::w", are allowed.
    char *at=line;
    while (*at==':' || SDL_isspace((unsigned char)*at)) at++;
    size_t length=strlen(at);
    while (length && SDL_isspace((unsigned char)at[length-1])) at[--length]=0;
    if (!*at) return;
    // ":123" goes to line 123.
    if (SDL_isdigit((unsigned char)*at)) {
        char *end;
        long long number=SDL_strtoll(at,&end,10);
        if (*end) error(a,"A line number is digits only, as in :120.");
        else go_to_line(a,number);
        return;
    }
    // ":!command" runs it as ":term command" does.
    if (*at=='!') {
        char *command=at+1;
        while (SDL_isspace((unsigned char)*command)) command++;
        if (*command) run_shell(a,command);
        else error(a,"Give a command after !, as in :!ls");
        return;
    }
    // The name, then an optional ! (":q!"), then the rest of the line.
    char *rest=at;
    while (SDL_isalnum((unsigned char)*rest) || *rest=='_') rest++;
    if (rest==at) { error(a,"Not a command. Try :w, :q, :term ls or a line number."); return; }
    bool bang=*rest=='!';
    char name[64];
    SDL_strlcpy(name,at,SDL_min(sizeof name,(size_t)(rest-at)+1));
    if (bang) rest++;
    if (*rest && !SDL_isspace((unsigned char)*rest)) {
        SDL_snprintf(v->notice,sizeof v->notice,"Put a space after :%s",name);
        return;
    }
    while (SDL_isspace((unsigned char)*rest)) rest++;
    const char *args=rest;

    if (!strcmp(name,"session")) { session_command(a,args); return; } /* ASTRA-6.2 */
    if (user_command(a,name,args,bang)) return;
    if (!strcmp(name,"w") || !strcmp(name,"write")) { save_command(a,args); return; }
    if (!strcmp(name,"q") || !strcmp(name,"quit")) { quit_command(a,bang); return; }
    if (!strcmp(name,"wq") || !strcmp(name,"x")) {
        // :x saves only when something changed, as in Vim.
        Panel *p=panel(a);
        bool unchanged=!strcmp(name,"x") && !*args && p->kind==PANEL_EDITOR && !p->editor.doc.dirty;
        if (unchanged || p->kind!=PANEL_EDITOR || save_command(a,args)) quit_command(a,false);
        return;
    }
    if (!strcmp(name,"qa") || !strcmp(name,"qall") || !strcmp(name,"quitall")) {
        // Closing the window asks about each unsaved file, unless ! drops them all.
        a->force_quit=bang;
        SDL_Event quit={.type=SDL_EVENT_QUIT};
        SDL_PushEvent(&quit);
        return;
    }
    if (!strcmp(name,"e") || !strcmp(name,"edit")) {
        if (!*args) { prompt_path(a,ENTRY_OPEN); return; }
        char *path=resolve_path(args);
        if (path && (panel(a)->kind!=PANEL_EDITOR || bang || discard(a))) {
            if (bang) panel(a)->editor.doc.dirty=false;
            push_jump(a,panel(a)->editor.caret.cursor);
            open_target(a,path,OPEN_HERE);
        }
        SDL_free(path);
        return;
    }
    if (!strcmp(name,"new") || !strcmp(name,"tabnew")) {
        if (!*args) { new_tab(a); return; }
        char *path=resolve_path(args);
        if (path) open_target(a,path,OPEN_TAB);
        SDL_free(path);
        return;
    }
    if (!strcmp(name,"term") || !strcmp(name,"terminal")) {
        if (*args) run_shell(a,args);
        else split_pane(a,TERMINAL);
        return;
    }
    Command cmd=command_named(name);
    if (cmd!=NONE && cmd!=RUN_LUA && cmd!=COMMAND_PROMPT) {
        if (*args) { SDL_snprintf(v->notice,sizeof v->notice,":%s takes nothing after it",name); return; }
        act(a,cmd,"",false);
        return;
    }
    SDL_snprintf(v->notice,sizeof v->notice,"Not a command: %s",name);
}

// Language servers -------------------------------------------------------------------------------

// A file's language is the name of its highlighting rules, or else its extension, so a server
// works without rules for it. NULL when it has neither.
static const char *file_language(App *a, const char *path) {
    if (!path) return NULL;
    const char *name=syntax_name(&a->map,path), *dot=strrchr(path,'.');
    if (!name && dot && !strpbrk(dot,"/\\") && dot[1]) name=dot+1;
    return name;
}

// The language as server s names it, when s handles it; otherwise NULL.
static const char *server_handles(App *a, int s, const char *language) {
    const LspServer *server=a->map.servers[s];
    for (int j=0; language && j<server->language_count; j++)
        if (!SDL_strcasecmp(server->languages[j],language)) return server->languages[j];
    return NULL;
}

static void forget_roots(App *a) {
    for (int i=0; i<a->root_count; i++) {
        SDL_free(a->roots[i].dir);
        SDL_free(a->roots[i].root);
    }
    SDL_free(a->roots);
    a->roots=NULL;
    a->root_count=a->root_capacity=0;
}

// The nearest folder at or above the file's own that holds one of the server's root_markers,
// such as tailwind.config.js. NULL when there is none: the server has nothing to do with the
// file. A server without markers works on every file it handles, from the folder ge runs in ("").
static const char *server_root(App *a, int s, const char *path) {
    const LspServer *server=a->map.servers[s];
    if (!server->marker_count) return "";
    for (int i=0; i<a->root_count; i++)
        if (a->roots[i].server==s && !strcmp(a->roots[i].dir,path)) return *a->roots[i].root ? a->roots[i].root : NULL;
    char *folder=absolute_path(path), *found=NULL;
    for (char *p=folder; p && *p; p++) if (*p=='\\') *p='/';
    // Each step up cuts the last name off; the drive or / is the last folder tried.
    while (folder && !found) {
        char *slash=strrchr(folder,'/');
        if (!slash) break;
        slash[1]=0;
        for (int m=0; m<server->marker_count && !found; m++) {
            char *candidate=NULL;
            if (SDL_asprintf(&candidate,"%s%s",folder,server->markers[m])<0) break;
            if (path_exists(candidate)) found=SDL_strdup(folder);
            SDL_free(candidate);
        }
        *slash=0;
        if (!strchr(folder,'/')) break;
    }
    SDL_free(folder);
    if (a->root_count==a->root_capacity) {
        int capacity=a->root_capacity ? 2*a->root_capacity : 16;
        RootCache *grown=SDL_realloc(a->roots,(size_t)capacity*sizeof *grown);
        if (!grown) { SDL_free(found); return NULL; }
        a->roots=grown;
        a->root_capacity=capacity;
    }
    char *dir=SDL_strdup(path), *root=found ? found : SDL_strdup("");
    if (!dir || !root) { SDL_free(dir); SDL_free(root); return NULL; }
    a->roots[a->root_count++]=(RootCache){s,dir,root};
    return *root ? root : NULL;
}

// The language as server s names it, when s is for this file: it handles the language and,
// if it has root_markers, the file is inside such a project. Otherwise NULL.
static const char *server_for_file(App *a, int s, const char *language, const char *path, const char **root) {
    const char *named=server_handles(a,s,language);
    const char *found=named ? server_root(a,s,path) : NULL;
    if (root) *root=found;
    return found ? named : NULL;
}

static void clear_slot(ServerSlot *slot) {
    lsp_stop(slot->lsp);
    SDL_free(slot->hover);
    *slot=(ServerSlot){0};
}

// Stop every server and make one empty slot for each server init.lua now lists. Questions in
// flight are dropped; panes notice their copies of the old errors are stale and let them go.
static void reset_servers(App *a) {
    for (int s=0; s<a->server_slots; s++) clear_slot(&a->servers[s]);
    SDL_free(a->servers);
    forget_roots(a);
    a->server_slots=0;
    a->definition_from=a->hover_from=a->completion_from=0;
    a->servers=a->map.server_count ? SDL_calloc((size_t)a->map.server_count,sizeof *a->servers) : NULL;
    if (a->servers) a->server_slots=a->map.server_count;
    for (int t=0; t<a->ws.count; t++)
        for (int i=0; i<a->ws.pages[t].layout.count; i++) drop_diagnostics(&a->ws.pages[t].panels[i]);
}

// Bring a pane's copy of its file's errors up to date with every server for the file.
// The copy is rebuilt only when one of their lists has changed since it was made.
static void refresh_diagnostics(App *a, Panel *p, const char *language) {
    const FileDiagnostics *found[64];
    int count=0, total=0;
    u64 key=0;
    for (int s=0; language && s<a->server_slots; s++) {
        Lsp *l=a->servers[s].lsp;
        const FileDiagnostics *f=l && server_for_file(a,s,language,p->path,NULL) ? lsp_diagnostics(l,p->path) : NULL;
        if (!f) continue;
        // Mix in which server it was and its list's stamp; stamps never repeat.
        key=(key^(u64)(s+1))*UINT64_C(1000003)^f->stamp;
        if (f->count && count<(int)SDL_arraysize(found)) {
            found[count++]=f;
            total+=f->count;
        }
    }
    if (key==p->diagnostics_key && (key || !p->diagnostics)) return;
    drop_diagnostics(p);
    p->diagnostics_key=key;
    if (!total) return;
    FileDiagnostics *merged=SDL_calloc(1,sizeof *merged);
    Diagnostic *items=merged ? SDL_calloc((size_t)total,sizeof *items) : NULL;
    if (!items) { SDL_free(merged); return; }
    merged->items=items;
    for (int i=0; i<count; i++)
        for (int j=0; j<found[i]->count; j++) {
            Diagnostic item=found[i]->items[j];
            if (!(item.message=SDL_strdup(item.message ? item.message : ""))) continue;
            items[merged->count++]=item;
            merged->errors+=item.severity==1;
            merged->warnings+=item.severity==2;
        }
    p->diagnostics=merged;
    a->redraw=true;
}

// A server no open file has needed for this long is stopped. It starts again when one does.
enum { SERVER_IDLE_MS=60000 };

// Start the servers that open files need, send them changes, and take in what they found.
// Servers start only for files they are for, so a project without Tailwind never starts
// tailwindcss. True while changes wait to be sent, so the main loop keeps ticking.
static bool language_servers(App *a) {
    bool busy=false, changed=false;
    for (int s=0; s<a->server_slots; s++) a->servers[s].used=false;
    for (int t=0;t<a->ws.count;t++)
        for (int i=0;i<a->ws.pages[t].layout.count;i++) {
            Panel *p=&a->ws.pages[t].panels[i];
            const char *language=p->kind==PANEL_EDITOR ? file_language(a,p->path) : NULL;
            for (int s=0; language && s<a->server_slots; s++) {
                const char *root;
                const char *named=server_for_file(a,s,language,p->path,&root);
                if (!named) continue;
                ServerSlot *slot=&a->servers[s];
                slot->used=true;
                if (!slot->lsp) {
                    slot->lsp=lsp_start(a->map.servers[s],*root ? root : NULL);
                    SDL_strlcpy(slot->root,root,sizeof slot->root);
                }
                if (slot->lsp) lsp_sync(slot->lsp,p->path,named,&p->editor.doc,false);
            }
        }
    Uint64 now=SDL_GetTicks();
    for (int s=0;s<a->server_slots;s++) {
        ServerSlot *slot=&a->servers[s];
        Lsp *l=slot->lsp;
        if (!l) continue;
        if (!slot->used) {
            if (!slot->idle_since) slot->idle_since=now;
            else if (now-slot->idle_since>=SERVER_IDLE_MS) { clear_slot(slot); continue; }
        } else slot->idle_since=0;
        lsp_forget_unseen(l);
        changed|=lsp_poll(l);
        busy|=lsp_busy(l);
        const char *failure=lsp_failure(l);
        char *message=lsp_take_message(l);
        if (message) {
            error(a,message);
            SDL_free(message);
        }
        if (failure && !slot->reported) {
            slot->reported=true;
            error(a,failure);
            changed=true;
        }
    }
    for (int t=0;t<a->ws.count;t++)
        for (int i=0;i<a->ws.pages[t].layout.count;i++) {
            Panel *p=&a->ws.pages[t].panels[i];
            refresh_diagnostics(a,p,p->kind==PANEL_EDITOR ? file_language(a,p->path) : NULL);
        }
    if (changed) a->redraw=true;
    return busy;
}

// Ask every running server for the focused file. False, with a hint shown unless quiet,
// when none could be asked.
static bool ask_servers(App *a, Question question, bool quiet) {
    Panel *p=panel(a);
    const char *language=p->kind==PANEL_EDITOR ? file_language(a,p->path) : NULL;
    const Document *d=&p->editor.doc;
    size_t cursor=p->editor.caret.cursor;
    int line=line_of(d,cursor), col=(int)(cursor-line_start(d,cursor));
    int handled=0, asked=0;
    const char *failure=NULL;
    for (int s=0; s<a->server_slots; s++) {
        ServerSlot *slot=&a->servers[s];
        const char *named=server_for_file(a,s,language,p->path,NULL);
        if (!named) continue;
        handled++;
        Lsp *l=slot->lsp;
        if (!l || lsp_failure(l)) { if (l) failure=lsp_failure(l); continue; }
        // The server must see the latest text before it can answer about it.
        lsp_sync(l,p->path,named,d,true);
        if (question==ASK_DEFINITION) asked+=slot->asked_definition=lsp_definition(l,p->path,line,col);
        else if (question==ASK_COMPLETION) asked+=slot->asked_completion=lsp_completion(l,p->path,line,col);
        else {
            SDL_free(slot->hover);
            slot->hover=NULL;
            asked+=slot->asked_hover=lsp_hover(l,p->path,line,col);
        }
    }
    if (asked || quiet) return asked>0;
    if (!handled) SDL_strlcpy(a->view.hint,"No language server for this file",sizeof a->view.hint);
    else if (failure) error(a,failure);
    else SDL_strlcpy(a->view.hint,"The language server is still starting",sizeof a->view.hint);
    return false;
}

// alt+j / alt+k: the next or previous error or warning in this file, going round at the ends.
static void goto_problem(App *a, bool next) {
    Panel *p=panel(a);
    const FileDiagnostics *f=p->kind==PANEL_EDITOR ? p->diagnostics : NULL;
    const Document *d=&p->editor.doc;
    size_t cursor=p->editor.caret.cursor;
    int line=line_of(d,cursor), col=(int)(cursor-line_start(d,cursor));
    // Positions as one number, so "after the cursor" is a single comparison.
    i64 here=(i64)line*100000+col, best=-1, wrap=-1;
    for (int i=0; f && i<f->count; i++) {
        if (f->items[i].severity>2) continue;
        i64 at=(i64)f->items[i].line*100000+SDL_min(f->items[i].col,99999);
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

// After a save: bring the file's servers up to date, then tell them it was saved.
static void saved_file(App *a, Panel *p) {
    const char *language=file_language(a,p->path);
    for (int s=0; s<a->server_slots; s++) {
        const char *named=server_for_file(a,s,language,p->path,NULL);
        Lsp *l=named ? a->servers[s].lsp : NULL;
        if (!l || lsp_failure(l)) continue;
        lsp_sync(l,p->path,named,&p->editor.doc,true);
        lsp_saved(l,p->path);
    }
}

// gd: ask where the name under the cursor is defined.
static void ask_definition(App *a) {
    if (ask_servers(a,ASK_DEFINITION,false)) a->definition_from=panel(a)->id;
}

// K: ask what the name under the cursor is, for a card beside it.
static void ask_hover(App *a) {
    if (ask_servers(a,ASK_HOVER,false)) a->hover_from=panel(a)->id;
}

// Show the hover card once every server asked has answered: their answers together, in the
// order init.lua lists the servers. Only if the pane that asked is still in front.
static void take_hover(App *a) {
    if (!a->hover_from) return;
    bool waiting=false;
    for (int s=0; s<a->server_slots; s++) {
        ServerSlot *slot=&a->servers[s];
        if (!slot->asked_hover) continue;
        if (!slot->lsp || lsp_failure(slot->lsp)) { slot->asked_hover=false; continue; }
        bool answered;
        char *text=lsp_take_hover(slot->lsp,&answered);
        if (!answered) { waiting=true; continue; }
        slot->asked_hover=false;
        SDL_free(slot->hover);
        slot->hover=text;
    }
    if (waiting) return;
    bool here=a->hover_from==panel(a)->id;
    a->hover_from=0;
    char *joined=NULL;
    for (int s=0; s<a->server_slots; s++) {
        ServerSlot *slot=&a->servers[s];
        if (slot->hover && *slot->hover && here) {
            char *next=NULL;
            if (SDL_asprintf(&next,"%s%s%s",joined ? joined : "",joined ? "\n\n" : "",slot->hover)>=0) {
                SDL_free(joined);
                joined=next;
            }
        }
        SDL_free(slot->hover);
        slot->hover=NULL;
    }
    if (!here) { SDL_free(joined); return; }
    SDL_free(a->view.hover);
    a->view.hover=joined;
    if (!joined) SDL_strlcpy(a->view.hint,"Nothing to show here",sizeof a->view.hint);
}

// Put the servers' suggestions into the list as each server answers, ahead of the words.
// Only while the list asked for is still open in the same pane.
static void take_completion(App *a) {
    if (!a->completion_from) return;
    Completion *c=&a->view.completion;
    Panel *p=panel(a);
    bool here=c->panel==a->completion_from && p->id==c->panel && p->kind==PANEL_EDITOR &&
              a->view.modal.mode==INSERT;
    bool waiting=false;
    for (int s=a->server_slots-1; s>=0; s--) {
        ServerSlot *slot=&a->servers[s];
        if (!slot->asked_completion) continue;
        if (!slot->lsp || lsp_failure(slot->lsp)) { slot->asked_completion=false; continue; }
        bool answered;
        int count;
        LspCompletion *items=lsp_take_completion(slot->lsp,&answered,&count);
        if (!answered) { waiting=true; continue; }
        slot->asked_completion=false;
        const Document *d=&p->editor.doc;
        size_t cursor=p->editor.caret.cursor, line=line_start(d,cursor);
        // Servers can send thousands (tailwindcss sends every class), so only those that fit
        // what is typed are kept.
        Choice *batch=here && count ? SDL_malloc((size_t)count*sizeof *batch) : NULL;
        int kept=0;
        for (int i=0; batch && i<count; i++) {
            const LspCompletion *item=&items[i];
            // The server says where the text it replaces starts; else it is the word at the cursor.
            size_t start=item->line>=0 ? offset_at(d,item->line,item->col) : c->start;
            if (start>cursor || start<line) start=c->start;
            Choice choice;
            if (!completion_choice(&choice,item->label,item->insert,item->filter,item->detail,start)) continue;
            if (completion_fits(&choice,d,cursor)) batch[kept++]=choice;
            else completion_free_choice(&choice);
        }
        if (batch && !completion_add(c,batch,kept))
            for (int i=0; i<kept; i++) completion_free_choice(&batch[i]);
        SDL_free(batch);
        lsp_free_completions(items,count);
    }
    if (!waiting) a->completion_from=0;
    if (!here) return;
    c->waiting=waiting;
    c->selected=c->top=0;
    // What was typed while the servers worked narrows their suggestions too.
    if (!completion_narrow(c,&p->editor.doc,p->editor.caret.cursor))
        SDL_strlcpy(a->view.hint,"No words to complete",sizeof a->view.hint);
}

// Go to the definition, if the same pane is still in front. Servers are tried in the order
// init.lua lists them: the first that knows a definition wins, so a later one is waited for
// only while every server before it has answered without one.
static void take_definition(App *a) {
    if (!a->definition_from) return;
    bool found=false;
    char path[1024];
    int line=0, col=0;
    Lsp *from=NULL;
    for (int s=0; s<a->server_slots && !found; s++) {
        ServerSlot *slot=&a->servers[s];
        if (!slot->asked_definition) continue;
        if (!slot->lsp || lsp_failure(slot->lsp)) { slot->asked_definition=false; continue; }
        if (!lsp_take_definition(slot->lsp,&found,path,sizeof path,&line,&col)) return;
        slot->asked_definition=false;
        from=slot->lsp;
    }
    // Answers still to come from later servers are no longer needed.
    for (int s=0; s<a->server_slots; s++) a->servers[s].asked_definition=false;
    bool here=a->definition_from==panel(a)->id;
    a->definition_from=0;
    if (!here) return;
    Panel *p=panel(a);
    if (!found) { SDL_strlcpy(a->view.hint,"No definition found",sizeof a->view.hint); return; }
    push_jump(a,p->editor.caret.cursor);
    if (!lsp_same_file(from,path,p->path)) {
        if (!discard(a) || !open_target(a,path,OPEN_HERE)) return;
        p=panel(a);
    }
    p->editor.caret.cursor=offset_at(&p->editor.doc,line,col);
    normalize(&a->view.modal,&p->editor);
}

int main(int argc, char **argv) {
    App a = {0};
    a.ws.count=1;
    a.width=1000;
    a.height=680;
    a.view.workspace=&a.ws;
    a.view.keys=&a.map;
    if (!SDL_Init(SDL_INIT_VIDEO) || !TTF_Init() ||
        !SDL_CreateWindowAndRenderer("ge",1000,680,SDL_WINDOW_RESIZABLE,&a.window,&a.view.renderer)) {
        fatal(&a,SDL_GetError());
        return 1;
    }
    if (!init_page(page(&a))) { fatal(&a,"Out of memory."); return 1; }
    history_keep(&a.lua_history,"lua_history.txt");
    history_keep(&a.command_history,"command_history.txt");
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
    else session_start(&a);
    // ASTRA-6.2: an explicit path opens independently of the last saved layout.
    if (argc>1) session_fresh_name(&a,"workspace");
    title(&a);
    show(&a);
    SDL_Event event;
    bool running=true;
    // Events only mark the window as changed; next_event draws it once they have all been handled.
    while (running && next_event(&a,&event)) {
        if (lsp_event && event.type==lsp_event) {
            // A server answered. Background work has taken it in; a definition may be waiting.
            language_servers(&a);
            take_definition(&a);
            take_hover(&a);
            take_completion(&a);
            a.redraw=true;
            continue;
        }
        if (picked_event && event.type==picked_event) {
            // Cancelling the picker closes ge, as nothing was chosen.
            char *path=event.user.data1;
            if (path) open_start(&a,path);
            else running=false;
            SDL_free(path);
            picked_event=0;
            if (running) a.redraw=true;
            continue;
        }
        switch (event.type) {
        case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            search_reset(&a.view.search);
            if (a.view.file_action) filename_key(&a,NULL,ESCAPE);
            if (sessions_quit(&a)) running=false;
            a.force_quit=false;
            break;
        case SDL_EVENT_KEY_DOWN:
            a.view.notice[0]=a.view.hint[0]=0;
            SDL_free(a.view.hover);
            a.view.hover=NULL;
            a.view.moving=a.view.drop=0;
            key(&a,event.key);
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (!(SDL_GetModState() & SDL_KMOD_LALT)) {
                if (chat_typing(&a)) chat_input(&a.view.chat,event.text.text);
                else feed(&a,event.text.text,true);
            }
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
            // Show changes made in other programs, which may also have made a project file,
            // such as tailwind.config.js, that decides which language servers a file needs.
            forget_roots(&a);
            if (a.view.file_action) continue;
            refresh_explorers(&a);
            break;
        case SDL_EVENT_RENDER_DEVICE_RESET:
            // The graphics device lost what it held, so text is rendered again as it is needed.
            text_cache_clear(a.view.text);
            break;
        case SDL_EVENT_WINDOW_EXPOSED: case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: break;
        default: continue;
        }
        if (running) a.redraw=true;
    }
    search_reset(&a.view.search);
    chat_destroy(&a.view.chat);
    while (a.parked) session_free(&a.parked);
    SDL_free(a.previous_json);
    popup_close(&a.view.popup);
    note_bookmarks(&a,NULL);
    bookmarks_free(&a.marks);
    shell_destroy(&a.view.shell);
    for (int s=0;s<a.server_slots;s++) clear_slot(&a.servers[s]);
    SDL_free(a.servers);
    forget_roots(&a);
    SDL_free(a.view.hover);
    completion_close(&a.view.completion);
    history_clear(&a.lua_history);
    history_clear(&a.command_history);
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
    text_cache_destroy(a.view.text);
    SDL_DestroyRenderer(a.view.renderer);
    SDL_DestroyWindow(a.window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
