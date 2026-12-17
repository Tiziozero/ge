#include "view.h"
#include "../engine/config.h"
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
    float scroll;
    Uint8 pointer_button;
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
            if (terminal_poll(term) && i==a->ws.active) changed=true;
            if (term->pty) running=true;
        }
    }
    if (changed) draw(&a->view);
    return running;
}

// Returns true while something needs regular polling.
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
    return running || search->thread || shell->process;
}

static bool next_event(App *a,SDL_Event *event) {
    while (background(a))
        if (SDL_WaitEventTimeout(event,16)) return true;
    return SDL_WaitEvent(event);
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
    const char *ext=strrchr(path,'.');
    bool png=ext && !SDL_strcasecmp(ext,".png");
    bool bmp=ext && !SDL_strcasecmp(ext,".bmp");
    if (png || bmp) {
        SDL_Surface *surface=NULL;
        if (bmp) surface=SDL_LoadBMP(path);
        else {
#if SDL_VERSION_ATLEAST(3,4,0)
            surface=SDL_LoadPNG(path);
#else
            return SDL_SetError("PNG viewing requires SDL 3.4 or newer.");
#endif
        }
        if (!surface) return false;
        next->kind=PANEL_IMAGE;
        next->image.texture=SDL_CreateTextureFromSurface(a->view.renderer,surface);
        SDL_DestroySurface(surface);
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
    bool ok=load_config(&next,source,length,base,detail,sizeof detail);
    SDL_free(source);
    if (!ok) {
        error(a,detail);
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

static void accept_search(App *a,OpenTarget target) {
    Search *s=&a->view.search;
    Editor *e=&panel(a)->editor;
    if (s->mode==FIND_TEXT) {
        if (!s->found) return;
        SDL_strlcpy(e->query,s->query,sizeof e->query);
    } else {
        if (s->selected>=SDL_GetAtomicInt(&s->count)) return;
        Match *hit=&s->hits[s->selected];
        if (target==OPEN_HERE && !discard(a)) return;
        if (!open_target(a,hit->path,target)) return;
        e=&panel(a)->editor;
        if (hit->line && panel(a)->kind==PANEL_EDITOR) {
            SDL_strlcpy(e->query,s->query,sizeof e->query);
            if (hit->offset<e->doc.length && !strncmp(e->doc.bytes+hit->offset,s->query,strlen(s->query)))
                e->caret.cursor=hit->offset;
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

static void replace_name(View *v,size_t first,size_t last,const char *text) {
    size_t n=strlen(text);
    char *at=v->entry_name+first;
    memmove(at+n,v->entry_name+last,strlen(v->entry_name+last)+1);
    memcpy(at,text,n);
    v->entry_cursor=v->entry_anchor=first+n;
}

static void filename_key(App *a,const char *text,Command cmd) {
    View *v=&a->view;
    Explorer *x=&panel(a)->explorer;
    bool filtering=v->file_action==ENTRY_FILTER;
    bool choosing=v->file_action==ENTRY_OPEN || v->file_action==ENTRY_SAVE || v->file_action==ENTRY_MOVE;
    const char *name=v->entry_name;
    size_t len=strlen(name);
    size_t lo=SDL_min(v->entry_cursor,v->entry_anchor), hi=SDL_max(v->entry_cursor,v->entry_anchor);
    size_t before=lo, after=hi;
    if (before) do { before--; } while (before && (name[before]&0xc0)==0x80);
    if (after<len) do { after++; } while ((name[after]&0xc0)==0x80);
    if (text) {
        size_t capacity=filtering ? sizeof x->filter : sizeof v->entry_name;
        if (strlen(text)>=capacity-(len-(hi-lo))) return;
        replace_name(v,lo,hi,text);
    } else switch (cmd) {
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
    // Moving off a selection first collapses it to that side.
    case MOVE_LEFT: v->entry_cursor=v->entry_anchor=lo<hi ? lo : before; return;
    case MOVE_RIGHT: v->entry_cursor=v->entry_anchor=lo<hi ? hi : after; return;
    case START: v->entry_cursor=v->entry_anchor=0; return;
    case FINISH: v->entry_cursor=v->entry_anchor=len; return;
    case ERASE: replace_name(v,lo<hi ? lo : before,hi,""); break;
    case REMOVE_NEXT: replace_name(v,lo,lo<hi ? hi : after,""); break;
    case PASTE: {
        char *clip=SDL_GetClipboardText();
        if (clip) {
            clip[strcspn(clip,"\r\n")]=0;
            if (*clip) filename_key(a,clip,NONE);
            SDL_free(clip);
        }
        return;
    }
    default: return;
    }
    if (filtering) filter_entries(x,v->entry_name);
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
    if (v->file_action==ENTRY_OPEN) done=discard(a) && load(a,path);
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

static Mode input_mode(const View *v,Scope scope) {
    if (scope==S_FILE) return v->modal.mode==LINES ? VISUAL : v->modal.mode;
    if (scope==S_SEARCH || scope==S_COMMAND || scope==S_FILENAME || scope==S_FILTER) return INSERT;
    return NORMAL;
}
static void explorer_command(App *a,Command cmd,unsigned count) {
    Tab *t=&page(a)->layout;
    OpenTarget target=cmd==ACCEPT_RIGHT ? OPEN_RIGHT : cmd==ACCEPT_TAB ? OPEN_TAB : OPEN_HERE;
    char *path=explorer_action(&panel(a)->explorer,cmd,count,
                               explorer_rows(&a->view,t->boxes[t->focus]));
    if (path) { open_target(a,path,target); SDL_free(path); }
}
static void dispatch(App *a, const char *name, bool printable) {
    Panel *old=panel(a);
    Editor *e=&old->editor;
    Tab *t=&page(a)->layout;
    Modal *m=&a->view.modal;
    Shell *shell=&a->view.shell;
    Search *s=&a->view.search;
    Scope scope=input_scope(&a->view,old->kind);
    Mode mode=input_mode(&a->view,scope);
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
    const char *text=printable && cmd==NONE ? name : NULL;
    if (cmd>=ZOOM_IN && cmd<=ZOOM_RESET) { zoom(a,cmd); return; }
    if (cmd==RELOAD) { reload_map(a); return; }
    OpenTarget destination=cmd==ACCEPT_RIGHT ? OPEN_RIGHT : cmd==ACCEPT_TAB ? OPEN_TAB : OPEN_HERE;
    if (scope==S_FILENAME || scope==S_FILTER) { filename_key(a,text,cmd); return; }
    if (scope==S_SEARCH) {
        if (cmd==ESCAPE) {
            e->caret=s->origin;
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
    if (scope!=S_FILE && (cmd<COMMAND_LINE || cmd==SAVE_FILE || cmd==SAVE_AS || cmd==PASTE ||
        (cmd>=HALF_DOWN && cmd<=FIND_PREV))) return;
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
        if (old->kind==PANEL_EDITOR) execute(m,e,ESCAPE);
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

static void key(App *a, SDL_KeyboardEvent k) {
    bool ctrl=(k.mod & (SDL_KMOD_CTRL|SDL_KMOD_GUI))!=0;
    bool alt=(k.mod & SDL_KMOD_ALT)!=0;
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
        Command repeat=lookup(&a->map,scope,input_mode(&a->view,scope),token);
        if (repeat!=HALF_DOWN && repeat!=HALF_UP && repeat!=ZOOM_IN && repeat!=ZOOM_OUT) return;
    }
    dispatch(a,token,false);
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
    Command click=lookup(&a->map,scope,input_mode(v,scope),token);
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
    int amount=SDL_abs(lines);
    if (item->kind==PANEL_EXPLORER)
        explorer_action(&item->explorer,lines>0 ? MOVE_UP : MOVE_DOWN,(unsigned)amount,0);
    else if (item->kind==PANEL_IMAGE) item->image.pan_y-=lines*16;
    else if (item->kind==PANEL_EDITOR) {
        half_page(&item->editor,2*amount,lines<0);
        if (index==tab->focus) normalize(&v->modal,&item->editor);
    }
}

int main(int argc, char **argv) {
    App a = {0};
    a.ws.count=1;
    a.view.workspace=&a.ws;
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
    SDL_StartTextInput(a.window);
    if (argc>1) load(&a,argv[1]);
    draw(&a.view);
    SDL_Event event;
    bool running=true;
    while (running && next_event(&a,&event)) {
        switch (event.type) {
        case SDL_EVENT_QUIT: case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            search_reset(&a.view.search);
            if (a.view.file_action) filename_key(&a,NULL,ESCAPE);
            if (confirm_quit(&a)) running=false;
            break;
        case SDL_EVENT_KEY_DOWN:
            a.view.notice[0]=a.view.hint[0]=0;
            a.view.moving=a.view.drop=0;
            key(&a,event.key);
            break;
        case SDL_EVENT_TEXT_INPUT:
            if (!(SDL_GetModState() & SDL_KMOD_LALT)) dispatch(&a,event.text.text,true);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN: mouse_press(&a,event.button); break;
        case SDL_EVENT_MOUSE_WHEEL: mouse_wheel(&a,event.wheel); break;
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
    free_files(&a.view.clip);
    for (int i=0; i<a.ws.count; i++) destroy_page(&a.ws.pages[i]);
    if (a.view.ui_font) TTF_CloseFont(a.view.ui_font);
    TTF_CloseFont(a.view.font);
    SDL_DestroyRenderer(a.view.renderer);
    SDL_DestroyWindow(a.window);
    TTF_Quit();
    SDL_Quit();
    return 0;
}
