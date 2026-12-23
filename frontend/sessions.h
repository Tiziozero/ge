/* ASTRA-6.2: persistent workspace snapshots; included after the app helpers. */
#include "cJSON.h"

static bool session_name_ok(const char *s) {
    if (!*s || strlen(s)>63) return false;
    for (;*s;s++) if (!SDL_isalnum((unsigned char)*s) && *s!='_' && *s!='-') return false;
    return true;
}
static char *session_path(const char *name) {
    char *dir=SDL_GetPrefPath("ge","ge"), *path=NULL;
    if (dir) SDL_asprintf(&path,"%s%s.json",dir,name);
    SDL_free(dir);
    return path;
}
static bool session_exists(const char *name) {
    char *path=session_path(name);
    bool found=path && path_exists(path);
    SDL_free(path);
    return found;
}

static char *session_bytes(const char *name) {
    char *path=session_path(name);
    SDL_PathInfo info;
    char *data=NULL;
    if (path && SDL_GetPathInfo(path,&info) && info.type==SDL_PATHTYPE_FILE && info.size<4194304)
        data=SDL_LoadFile(path,NULL);
    SDL_free(path);
    return data;
}

static bool session_write(const char *name,const char *data) {
    char *path=session_path(name);
    bool ok=path && write_file(path,data,strlen(data));
    SDL_free(path);
    return ok;
}

static int snum(cJSON *j,const char *key,int fallback) {
    cJSON *v=cJSON_GetObjectItemCaseSensitive(j,key);
    return cJSON_IsNumber(v) ? v->valueint : fallback;
}
static const char *sstr(cJSON *j,const char *key) {
    const char *s=cJSON_GetStringValue(cJSON_GetObjectItemCaseSensitive(j,key));
    return s ? s : "";
}
static cJSON *snapshot(App *a) {
    cJSON *j=cJSON_CreateObject(), *tabs=cJSON_AddArrayToObject(j,"tabs");
    char *cwd=SDL_GetCurrentDirectory();
    cJSON_AddStringToObject(j,"cwd",cwd ? cwd : "");
    SDL_free(cwd);
    cJSON_AddNumberToObject(j,"version",1);
    cJSON_AddNumberToObject(j,"active",a->ws.active);
    cJSON_AddNumberToObject(j,"width",a->width);
    cJSON_AddNumberToObject(j,"height",a->height);
    cJSON_AddBoolToObject(j,"maximized",a->maximized);
    for (int i=0;i<a->ws.count;i++) {
        Page *p=&a->ws.pages[i];
        Tab *t=&p->layout;
        cJSON *tab=cJSON_CreateObject();
        cJSON_AddItemToArray(tabs,tab);
        cJSON_AddNumberToObject(tab,"focus",t->focus); cJSON_AddNumberToObject(tab,"root",t->root);
        cJSON *branches=cJSON_AddArrayToObject(tab,"branches"), *panes=cJSON_AddArrayToObject(tab,"panes");
        for (int k=0;k<t->count-1;k++) {
            Branch *b=&t->branches[k];
            cJSON *v=cJSON_CreateObject();
            cJSON_AddItemToArray(branches,v);
            cJSON_AddNumberToObject(v,"first",b->first); cJSON_AddNumberToObject(v,"second",b->second);
            cJSON_AddBoolToObject(v,"stacked",b->stacked); cJSON_AddNumberToObject(v,"ratio",b->ratio);
        }
        for (int k=0;k<t->count;k++) {
            Panel *pnl=&p->panels[k];
            cJSON *v=cJSON_CreateObject();
            cJSON_AddItemToArray(panes,v);
            const char *path=pnl->path;
            if (pnl->kind==PANEL_EXPLORER) path=pnl->explorer.dir;
            if (pnl->kind==PANEL_TERMINAL) path=pnl->terminal->start_dir;
            cJSON_AddNumberToObject(v,"kind",pnl->kind); cJSON_AddStringToObject(v,"path",path?path:"");
            if (pnl->kind==PANEL_EDITOR) {
                Pane caret=pnl->editor.caret;
                cJSON_AddNumberToObject(v,"cursor",(double)caret.cursor);
                cJSON_AddNumberToObject(v,"top",(double)caret.top);
                cJSON_AddNumberToObject(v,"left",(double)caret.left);
            } else if (pnl->kind==PANEL_EXPLORER) {
                Explorer *x=&pnl->explorer;
                cJSON_AddNumberToObject(v,"sort",x->sort);
                cJSON_AddBoolToObject(v,"hideDots",x->hide_dots);
                cJSON_AddStringToObject(v,"filter",x->filter);
                cJSON_AddNumberToObject(v,"top",x->top);
                if (x->count) cJSON_AddStringToObject(v,"selected",visible_entry(x,x->selected).name);
            } else if (pnl->kind==PANEL_IMAGE) {
                cJSON_AddNumberToObject(v,"scale",pnl->image.scale);
                cJSON_AddNumberToObject(v,"panX",pnl->image.pan_x);
                cJSON_AddNumberToObject(v,"panY",pnl->image.pan_y);
            }
        }
    }
    return j;
}
/* Reject cycles, duplicate leaves and invalid branch indices before layout() sees them. */
static bool session_tree(Tab *t,int node,unsigned *leaves,unsigned *branches) {
    if (node<0) return false;
    if (node<MAX_PANES) {
        if (node>=t->count || (*leaves&(1u<<node))) return false;
        *leaves|=1u<<node; return true;
    }
    int k=node-MAX_PANES;
    if (k>=t->count-1 || (*branches&(1u<<k))) return false;
    *branches|=1u<<k;
    return session_tree(t,t->branches[k].first,leaves,branches) && session_tree(t,t->branches[k].second,leaves,branches);
}
static bool session_layout(cJSON *j,Workspace *ws) {
    cJSON *tabs=cJSON_GetObjectItemCaseSensitive(j,"tabs");
    int n=cJSON_GetArraySize(tabs);
    if (snum(j,"version",0)!=1 || !cJSON_IsArray(tabs) || n<1 || n>MAX_TABS) return false;
    ws->count=n; ws->active=SDL_clamp(snum(j,"active",0),0,n-1);
    for (int i=0;i<n;i++) {
        cJSON *v=cJSON_GetArrayItem(tabs,i);
        cJSON *panes=cJSON_GetObjectItemCaseSensitive(v,"panes");
        cJSON *bs=cJSON_GetObjectItemCaseSensitive(v,"branches");
        Tab *t=&ws->pages[i].layout;
        t->count=cJSON_GetArraySize(panes);
        if (!cJSON_IsArray(panes) || !cJSON_IsArray(bs) || t->count<1 ||
            t->count>MAX_PANES || cJSON_GetArraySize(bs)!=t->count-1) return false;
        for (int k=0;k<t->count;k++) {
            cJSON *pane=cJSON_GetArrayItem(panes,k);
            int kind=snum(pane,"kind",-1);
            if (kind<PANEL_EDITOR || kind>PANEL_CHAT ||
                !cJSON_IsString(cJSON_GetObjectItemCaseSensitive(pane,"path"))) return false;
        }
        t->focus=SDL_clamp(snum(v,"focus",0),0,t->count-1); t->root=snum(v,"root",-1);
        for (int k=0;k<t->count-1;k++) {
            cJSON *b=cJSON_GetArrayItem(bs,k), *r=cJSON_GetObjectItemCaseSensitive(b,"ratio");
            Branch *branch=&t->branches[k];
            branch->first=snum(b,"first",-1);
            branch->second=snum(b,"second",-1);
            branch->stacked=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(b,"stacked"));
            if (!cJSON_IsNumber(r) || !(r->valuedouble>0 && r->valuedouble<1)) return false;
            branch->ratio=(float)r->valuedouble;
        }
        unsigned leaves=0,branches=0;
        if (!session_tree(t,t->root,&leaves,&branches)||leaves!=((1u<<t->count)-1)) return false;
    }
    return true;
}

// ASTRA-6.2: keep the normal window dimensions while maximized.
static void session_geometry(App *a) {
    SDL_WindowFlags flags=SDL_GetWindowFlags(a->window);
    if (flags & (SDL_WINDOW_MINIMIZED|SDL_WINDOW_FULLSCREEN)) return;
    a->maximized=(flags & SDL_WINDOW_MAXIMIZED)!=0;
    if (!a->maximized) SDL_GetWindowSize(a->window,&a->width,&a->height);
}

static void session_fresh_name(App *a,const char *base) {
    SDL_strlcpy(a->session,base,sizeof a->session);
    for (int i=2;session_exists(a->session);i++)
        SDL_snprintf(a->session,sizeof a->session,"%s-%d",base,i);
}

static bool session_save(App *a,bool remember) {
    a->checkpoint=0;
    session_geometry(a);
    cJSON *json=snapshot(a);
    char *data=cJSON_PrintUnformatted(json);
    bool ok=data && *sstr(json,"cwd");
    cJSON_Delete(json);
    if (ok && (!a->previous_json || strcmp(data,a->previous_json))) {
        // Another window may have edited or removed this layout.
        char *disk=session_bytes(a->session);
        bool conflict=a->previous_json ? !disk || strcmp(disk,a->previous_json) : session_exists(a->session);
        SDL_free(disk);
        if (conflict) {
            session_fresh_name(a,"workspace");
            title(a);
            error(a,"Session changed elsewhere. Saving this window separately.");
        }
        char *copy=SDL_strdup(data);
        ok=copy && session_write(a->session,data);
        if (ok) {
            SDL_free(a->previous_json);
            a->previous_json=copy;
        } else SDL_free(copy);
    }
    cJSON_free(data);
    if (ok && remember) {
        char last[96];
        SDL_snprintf(last,sizeof last,"{\"name\":\"%s\"}",a->session);
        ok=session_write(".last",last);
    }
    if (!ok) error(a,"Could not write the session file.");
    return ok;
}

static void session_tick(App *a) {
    if (a->view.dialog.count) {
        a->checkpoint=0;
        return;
    }
    if (a->checkpoint && SDL_GetTicks()>=a->checkpoint) {
        if (!session_save(a,false)) draw(&a->view);
    }
}

static void session_free(Session **link) {
    Session *s=*link;
    *link=s->next;
    for (int i=0;i<s->ws.count;i++) destroy_page(&s->ws.pages[i]);
    for (int i=0;i<s->jump_count;i++) SDL_free(s->jumps[i].path);
    shell_destroy(&s->shell);
    SDL_free(s->root);
    SDL_free(s->previous_json);
    SDL_free(s);
}

static Session **session_find(App *a,const char *name) {
    Session **link=&a->parked;
    while (*link && strcmp((*link)->name,name)) link=&(*link)->next;
    return link;
}

static float session_float(cJSON *v,const char *key) {
    cJSON *number=cJSON_GetObjectItemCaseSensitive(v,key);
    if (!cJSON_IsNumber(number)) return 0;
    return (float)SDL_clamp(number->valuedouble,-1000000,1000000);
}

static bool restore_panel(App *a,Panel *p,cJSON *v,const char *root) {
    const char *path=sstr(v,"path");
    int kind=snum(v,"kind",-1);
    if (kind==PANEL_CHAT) {
        if (!start_panel(p,NONE,NULL)) return false;
        p->kind=PANEL_CHAT;
        return true;
    }
    if (kind==PANEL_TERMINAL)
        return start_panel(p,TERMINAL,*path ? path : root);
    if (kind==PANEL_EXPLORER) {
        Explorer *x=&p->explorer;
        x->sort=SDL_clamp(snum(v,"sort",0),0,SORT_COUNT-1);
        x->hide_dots=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(v,"hideDots"));
        if (!start_panel(p,EXPLORER,*path ? path : root)) return false;
        SDL_strlcpy(x->filter,sstr(v,"filter"),sizeof x->filter);
        filter_entries(x,x->filter);
        if (*sstr(v,"selected")) select_name(x,sstr(v,"selected"));
        x->top=SDL_clamp(snum(v,"top",0),0,x->selected);
        return true;
    }
    if (kind!=PANEL_EDITOR && kind!=PANEL_IMAGE) return false;
    if (!*path) return kind==PANEL_EDITOR && start_panel(p,NONE,NULL);
    SDL_PathInfo info;
    if (!SDL_GetPathInfo(path,&info) || info.type!=SDL_PATHTYPE_FILE) return false;
    p->id=new_panel_id();
    p->path=SDL_strdup(path);
    if (!p->path || !read_panel(a,p,path) || (int)p->kind!=kind) return false;
    if (kind==PANEL_IMAGE) {
        p->image.scale=SDL_clamp(session_float(v,"scale"),0,100);
        p->image.pan_x=session_float(v,"panX");
        p->image.pan_y=session_float(v,"panY");
    } else {
        Document *d=&p->editor.doc;
        Pane *c=&p->editor.caret;
        c->cursor=SDL_min((size_t)SDL_max(0,snum(v,"cursor",0)),d->length);
        while (c->cursor && (d->bytes[c->cursor]&0xc0)==0x80) c->cursor--;
        c->top=line_start(d,SDL_min((size_t)SDL_max(0,snum(v,"top",0)),d->length));
        c->left=(size_t)SDL_clamp(snum(v,"left",0),0,10000000);
    }
    return true;
}

// Build the target in isolation. Validate the entire split tree before opening a single pane.
static Session *session_load(App *a,const char *name,const char *dir) {
    Session *s=SDL_calloc(1,sizeof *s);
    if (!s) return NULL;
    SDL_strlcpy(s->name,name,sizeof s->name);
    s->width=a->width;
    s->height=a->height;
    s->maximized=a->maximized;
    if (dir) {
        char *expanded=resolve_path(dir);
        s->root=expanded ? absolute_path(expanded) : NULL;
        SDL_free(expanded);
        s->ws.count=1;
        s->ws.pages[0].layout.count=1;
        if (s->root && start_panel(&s->ws.pages[0].panels[0],EXPLORER,s->root)) return s;
        error(a,"Cannot open that session directory.");
        session_free(&s);
        return NULL;
    }
    s->previous_json=session_bytes(name);
    cJSON *j=s->previous_json ? cJSON_ParseWithOpts(s->previous_json,NULL,true) : NULL;
    SDL_PathInfo info;
    const char *root=sstr(j,"cwd");
    if (!*root || !SDL_GetPathInfo(root,&info) || info.type!=SDL_PATHTYPE_DIRECTORY ||
        !session_layout(j,&s->ws)) {
        // A rejected layout may contain an invalid panel count.
        s->ws.count=0;
        error(a,"Session missing, invalid, or its folder is unavailable.");
        cJSON_Delete(j);
        session_free(&s);
        return NULL;
    }
    s->root=SDL_strdup(root);
    s->width=SDL_clamp(snum(j,"width",1000),400,16384);
    s->height=SDL_clamp(snum(j,"height",680),260,16384);
    s->maximized=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"maximized"));
    cJSON *tabs=cJSON_GetObjectItemCaseSensitive(j,"tabs");
    bool ok=s->root!=NULL;
    for (int i=0;ok && i<s->ws.count;i++) {
        Page *page=&s->ws.pages[i];
        cJSON *panes=cJSON_GetObjectItemCaseSensitive(cJSON_GetArrayItem(tabs,i),"panes");
        for (int k=0;k<page->layout.count;k++) {
            Panel *p=&page->panels[k];
            if (!restore_panel(a,p,cJSON_GetArrayItem(panes,k),root)) {
                destroy_panel(p);
                ok=start_panel(p,NONE,NULL);
                // A temporarily missing drive or file must not erase its saved layout.
                SDL_free(s->previous_json);
                s->previous_json=NULL;
                error(a,"Unavailable panes opened empty. The original layout is preserved.");
                if (!ok) break;
            }
        }
    }
    cJSON_Delete(j);
    if (!ok) session_free(&s);
    return s;
}

// Move ownership once. Parked sessions have no renderer or language-server state of their own.
static bool session_activate(App *a,Session **link,bool startup) {
    Session *next=*link;
    if (!next) return false;
    Session *old=SDL_calloc(1,sizeof *old);
    if (!old) return false;
    old->root=SDL_GetCurrentDirectory();
    if (!old->root || !change_directory(a,next->root)) {
        session_free(&old);
        return false;
    }
    *link=next->next;
    SDL_strlcpy(old->name,a->session,sizeof old->name);
    old->ws=a->ws;
    old->shell=a->view.shell;
    old->width=a->width;
    old->height=a->height;
    old->maximized=a->maximized;
    old->previous_json=a->previous_json;
    old->jump_count=a->jump_count;
    old->jump_at=a->jump_at;
    memcpy(old->jumps,a->jumps,sizeof old->jumps);
    if (startup) session_free(&old);
    else {
        old->next=a->parked;
        a->parked=old;
    }

    SDL_strlcpy(a->session,next->name,sizeof a->session);
    a->ws=next->ws;
    a->view.shell=next->shell;
    a->previous_json=next->previous_json;
    a->jump_count=next->jump_count;
    a->jump_at=next->jump_at;
    memcpy(a->jumps,next->jumps,sizeof a->jumps);
    a->width=next->width;
    a->height=next->height;
    a->maximized=next->maximized;
    SDL_free(next->root);
    SDL_free(next);

    completion_close(&a->view.completion);
    a->view.modal=(Modal){0};
    a->view.sequence[0]=0;
    a->view.dragging=a->view.moving=a->view.drop=0;
    a->pointer_button=0;
    a->change_from=NULL;
    a->change_panel=0;
    if (!a->previous_json && session_exists(a->session))
        session_fresh_name(a,"recovered");
    if (SDL_GetWindowFlags(a->window)&SDL_WINDOW_MAXIMIZED) {
        SDL_RestoreWindow(a->window);
        SDL_SyncWindow(a->window);
    }
    SDL_SetWindowSize(a->window,a->width,a->height);
    if (a->maximized) SDL_MaximizeWindow(a->window);
    SDL_SyncWindow(a->window);
    title(a);
    a->redraw=true;
    return true;
}

static void session_start(App *a) {
    char *data=session_bytes(".last");
    cJSON *j=data ? cJSON_Parse(data) : NULL;
    const char *name=sstr(j,"name");
    bool restored=false;
    if (session_name_ok(name)) {
        Session *s=session_load(a,name,NULL);
        if (s) {
            restored=session_activate(a,&s,true);
            if (!restored) session_free(&s);
        }
    }
    cJSON_Delete(j);
    SDL_free(data);
    if (!restored) session_fresh_name(a,"default");
}

static bool session_dirty(const Workspace *ws) {
    for (int t=0;t<ws->count;t++)
        for (int p=0;p<ws->pages[t].layout.count;p++)
            if (ws->pages[t].panels[p].editor.doc.dirty) return true;
    return false;
}

static bool sessions_quit(App *a) {
    if (a->view.popup.kind) close_popup(a,true);
    if (!a->force_quit) {
        // Only visit sessions that need a prompt. Keep the original active session on success.
        char original[64];
        SDL_strlcpy(original,a->session,sizeof original);
        if (session_dirty(&a->ws) && !confirm_quit(a)) return false;
        Session **link=&a->parked;
        while (*link) {
            if (!session_dirty(&(*link)->ws)) {
                link=&(*link)->next;
                continue;
            }
            Session *after=(*link)->next;
            if (!session_activate(a,link,false)) return false;
            if (!confirm_quit(a)) return false;
            if (!after) break;
            link=session_find(a,after->name);
        }
        if (strcmp(original,a->session) && !session_activate(a,session_find(a,original),false)) return false;
    }
    if (session_save(a,true) || a->force_quit) return true;
    static const char *const buttons[]={"Cancel","Quit"};
    return ask(a,"Quit without saving the layout?",a->view.notice,buttons,2)==1;
}

static SDL_EnumerationResult SDLCALL session_row(void *user,const char *dir,const char *file) {
    (void)dir;
    App *a=user;
    size_t n=strlen(file);
    if (n<=5 || n>68 || strcmp(file+n-5,".json")) return SDL_ENUM_CONTINUE;
    char name[64];
    memcpy(name,file,n-5);
    name[n-5]=0;
    if (session_name_ok(name) && (!*a->filter || SDL_strcasestr(name,a->filter)) &&
        strcmp(name,a->session) && !*session_find(a,name))
        popup_add(&a->view.popup,name,"saved");
    return SDL_ENUM_CONTINUE;
}

static void session_list(App *a) {
    Popup *p=&a->view.popup;
    char heading[128];
    SDL_snprintf(heading,sizeof heading,"Sessions  /  %s",a->filter);
    popup_open(p,POPUP_SESSIONS,heading,"No matches. ctrl+n creates a session.",false);
    for (Session *s=a->parked;s;s=s->next)
        if (!*a->filter || SDL_strcasestr(s->name,a->filter)) popup_add(p,s->name,s->root);
    if (!*a->filter || SDL_strcasestr(a->session,a->filter)) popup_add(p,a->session,"current");
    char *dir=SDL_GetPrefPath("ge","ge");
    if (dir) SDL_EnumerateDirectory(dir,session_row,a);
    SDL_free(dir);
}

static bool valid_name(const char *name) {
    return session_name_ok(name) && strcmp(name,"save") && strcmp(name,"list") &&
           strcmp(name,"new") && strcmp(name,"delete") && strcmp(name,"rename");
}

static void session_command(App *a,const char *args) {
    if (!*args || !strcmp(args,"list")) {
        a->filter[0]=0;
        session_list(a);
        return;
    }
    if (!strcmp(args,"save")) {
        if (session_save(a,true)) SDL_strlcpy(a->view.hint,"Session saved",sizeof a->view.hint);
        return;
    }

    bool create=!strncmp(args,"new ",4);
    bool rename=!strncmp(args,"rename ",7);
    bool remove=!strncmp(args,"delete ",7);
    const char *at=args+(create ? 4 : rename || remove ? 7 : 0);
    char name[64];
    size_t n=strcspn(at," \t");
    if (!n || n>=sizeof name) { error(a,"Expected a session name (1-63 characters)."); return; }
    memcpy(name,at,n);
    name[n]=0;
    at+=n;
    while (*at==' ' || *at=='\t') at++;
    if (!valid_name(name) || (!create && !rename && *at) || (rename && !valid_name(at))) {
        error(a,"Use a session name with letters, digits, _ or -.");
        return;
    }
    bool current=!strcmp(name,a->session);
    Session **link=session_find(a,name);
    if (remove) {
        if (current || (*link && session_dirty(&(*link)->ws))) {
            error(a,"Switch away and save any edits before deleting this session.");
            return;
        }
        if (!session_exists(name)) { error(a,"Session not found."); return; }
        static const char *const buttons[]={"Cancel","Delete"};
        char detail[180];
        SDL_snprintf(detail,sizeof detail,"Delete %s and close its terminal panes? Project files stay on disk.",name);
        if (ask(a,"Delete session?",detail,buttons,2)!=1) return;
        char *path=session_path(name);
        if (!path || !SDL_RemovePath(path)) error(a,"Could not delete session.");
        else if (*link) session_free(link);
        SDL_free(path);
        return;
    }
    if (rename) {
        if (session_exists(at) || *session_find(a,at) || !strcmp(at,a->session)) {
            error(a,"That name is taken.");
            return;
        }
        if (current && (!session_save(a,false) || strcmp(name,a->session))) return;
        char *src=session_path(name), *dst=session_path(at);
        if (!src || !dst || !SDL_RenamePath(src,dst)) error(a,"Could not rename session.");
        else if (current) {
            SDL_strlcpy(a->session,at,sizeof a->session);
            title(a);
            session_save(a,true);
        } else if (*link) SDL_strlcpy((*link)->name,at,sizeof (*link)->name);
        SDL_free(src);
        SDL_free(dst);
        return;
    }
    if (create && (current || *link || session_exists(name))) { error(a,"Session already exists."); return; }
    if (current || !session_save(a,false)) return;
    if (!strcmp(name,a->session)) return;
    Session *loaded=NULL;
    if (!*link) {
        loaded=session_load(a,name,create ? (*at ? at : ".") : NULL);
        if (!loaded) return;
        link=&loaded;
    }
    if (session_activate(a,link,false)) session_save(a,true);
    else if (loaded) session_free(&loaded);
}

static void session_key(App *a,const char *key,bool printable) {
    Popup *p=&a->view.popup;
    a->interface_key=true;
    if (printable) {
        size_t n=strlen(a->filter);
        if (session_name_ok(key) && n+strlen(key)<sizeof a->filter) {
            SDL_strlcat(a->filter,key,sizeof a->filter);
            session_list(a);
        }
        return;
    }
    if (!strcmp(key,"Backspace")) {
        size_t n=strlen(a->filter);
        if (n) a->filter[n-1]=0;
        session_list(a);
    } else if (!strcmp(key,"Escape") || !strcmp(key,"ctrl+c") || !strcmp(key,"alt+Space"))
        popup_close(p);
    else if (!strcmp(key,"Up") || !strcmp(key,"ctrl+k")) popup_select(p,p->selected-1);
    else if (!strcmp(key,"Down") || !strcmp(key,"ctrl+j")) popup_select(p,p->selected+1);
    else if (!strcmp(key,"ctrl+n")) {
        char line[96];
        SDL_snprintf(line,sizeof line,"session new %s",a->filter);
        popup_close(p);
        open_prompt(&a->view,ENTRY_COMMAND,line);
    } else if (p->count && (!strcmp(key,"Return") || !strcmp(key,"ctrl+r") || !strcmp(key,"Delete"))) {
        char name[64];
        SDL_strlcpy(name,p->rows[p->selected].text,sizeof name);
        popup_close(p);
        if (!strcmp(key,"Return")) session_command(a,name);
        else if (!strcmp(key,"Delete")) {
            char line[96];
            SDL_snprintf(line,sizeof line,"delete %s",name);
            session_command(a,line);
        } else {
            char line[96];
            SDL_snprintf(line,sizeof line,"session rename %s ",name);
            open_prompt(&a->view,ENTRY_COMMAND,line);
        }
    }
}
