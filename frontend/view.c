#include "view.h"
#include <string.h>

enum { PAD=14, BG=0x181b21, INK=0xd3dae5, ACCENT=0x8ed7bd };

bool open_font(View *v) {
    const char *paths[] = {
        SDL_getenv("GE_FONT"), "C:/Windows/Fonts/consola.ttf",
        "/System/Library/Fonts/Menlo.ttc", "/System/Library/Fonts/Monaco.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf"
    };
    for (size_t i=0; i<SDL_arraysize(paths); i++) {
        if (paths[i]) v->font = TTF_OpenFont(paths[i],16);
        if (v->font) break;
    }
    if (!v->font) return false;
    int h;
    v->height = TTF_GetFontLineSkip(v->font)+4;
    return TTF_GetStringSize(v->font,"M",1,&v->cell,&h) && v->cell > 0;
}

static SDL_Color rgb(unsigned color) {
    return (SDL_Color){color>>16, color>>8, color, 255};
}

static void fill(View *v, Rect box, unsigned color) {
    SDL_Color c = rgb(color);
    SDL_SetRenderDrawColor(v->renderer,c.r,c.g,c.b,255);
    SDL_FRect r = {box.x,box.y,box.w,box.h};
    SDL_RenderFillRect(v->renderer,&r);
}

static void label(View *v, int x, int y, const char *text, size_t n, unsigned color) {
    if (!n) return;
    SDL_Surface *s = TTF_RenderText_Blended(v->font,text,n,rgb(color));
    if (!s) return;
    SDL_Texture *texture = SDL_CreateTextureFromSurface(v->renderer,s);
    SDL_FRect dst = {x,y,s->w,s->h};
    if (texture) SDL_RenderTexture(v->renderer,texture,NULL,&dst);
    SDL_DestroyTexture(texture);
    SDL_DestroySurface(s);
}

int visible_rows(View *v, Rect box) {
    return SDL_max(1,(box.h-2*PAD)/v->height);
}

static void draw_pane(View *v, Editor *e, Pane *p, Rect box, bool active) {
    Document *d=&e->doc;
    size_t lo,hi;
    selection(&v->modal,e,&lo,&hi);
    const char *query=v->search.mode==FIND_TEXT ? v->search.query : e->query;
    if (active && lo==hi && *query && v->modal.mode==NORMAL &&
        !strncmp(d->bytes+p->cursor,query,strlen(query))) {
        lo=p->cursor;
        hi=lo+strlen(query);
    }
    SDL_Rect clip = {box.x,box.y,box.w,box.h};
    SDL_SetRenderClipRect(v->renderer,&clip);
    int rows = visible_rows(v,box);
    size_t cols = SDL_max(1,(box.w-2*PAD)/v->cell);
    reveal_cursor(d,p,rows,cols);
    size_t col = column(d,p->cursor);
    size_t line = line_start(d,p->cursor);
    size_t start = p->top;
    for (int row=0; row<rows; row++) {
        int y = box.y+PAD+row*v->height;
        int x = box.x+PAD;
        size_t end = line_end(d,start);
        if (active && start == line)
            fill(v,(Rect){box.x,y-2,box.w,v->height},0x20252e);
        if (active && hi>lo && hi>start && lo<=end) {
            size_t a=lo<=start ? 0 : column(d,lo);
            size_t b=hi>end ? column(d,end)+1 : column(d,hi);
            a=SDL_max(a,p->left);
            b=SDL_min(b,p->left+cols);
            if (b>a) fill(v,(Rect){x+(int)(a-p->left)*v->cell,y-2,
                                   (int)(b-a)*v->cell,v->height},0x365574);
        }
        if (active && start == line) {
            int caret=x+(int)(col-p->left)*v->cell;
            if (v->modal.mode==INSERT) fill(v,(Rect){caret,y,2,v->height-4},ACCENT);
            else fill(v,(Rect){caret,y+v->height-4,v->cell,2},ACCENT);
        }
        size_t i = at_column(d,start,p->left);
        size_t c = column(d,i);
        while (i<end && c<p->left+cols) {
            if (d->bytes[i]=='\t') {
                c += 4-c%4;
                i++;
                continue;
            }
            size_t run = i, first = c;
            while (i<end && c<p->left+cols && d->bytes[i]!='\t') {
                i = next_char(d,i);
                c++;
            }
            label(v,x+(int)(first-p->left)*v->cell,y,d->bytes+run,i-run,INK);
        }
        if (end == d->length) break;
        start = next_char(d,end);
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

static void prompt(View *v, int w, int h) {
    Shell *s=&v->shell;
    int y=h-v->height-8;
    fill(v,(Rect){0,y,w,h-y},0x101419);
    size_t cols=(size_t)SDL_max(1,(w-2*PAD)/v->cell-2);
    if (s->editing) {
        size_t skip=0, len=strlen(s->command);
        if (len>cols) skip=len-cols;
        while ((s->command[skip]&0xc0)==0x80) skip++;
        label(v,PAD,y+4,":",1,ACCENT);
        label(v,PAD+v->cell,y+4,s->command+skip,len-skip,INK);
        return;
    }
    char header[64];
    if (s->process) SDL_strlcpy(header,"running",sizeof header);
    else SDL_snprintf(header,sizeof header,"exit %d",s->status);
    label(v,PAD,y+4,header,strlen(header),ACCENT);
    label(v,PAD+10*v->cell,y+4,s->command,strlen(s->command),INK);
    size_t end=s->used;
    if (end && s->output[end-1]=='\n') end--;
    for (int i=0; i<8 && end && y>BAR+v->height; i++) {
        size_t start=end;
        while (start && s->output[start-1]!='\n') start--;
        if (end>start && s->output[end-1]=='\r') end--;
        y-=v->height;
        fill(v,(Rect){0,y,w,v->height},0x101419);
        label(v,PAD,y,s->output+start,SDL_min(end-start,cols),INK);
        end=start ? start-1 : 0;
    }
    fill(v,(Rect){0,y-1,w,1},0x48505d);
}

static void draw_search(View *v, int w, int h) {
    Search *s=&v->search;
    int total=SDL_GetAtomicInt(&s->count);
    int rows=SDL_min(total,SDL_min(10,(h-BAR)/v->height-1));
    int first=SDL_max(0,s->selected-rows+1);
    int y=s->mode==FIND_TEXT ? 0 : h-BAR-rows*v->height;
    fill(v,(Rect){0,y,w,BAR+rows*v->height},0x111419);
    fill(v,(Rect){0,y,w,1},ACCENT);
    char status[64]="";
    if (s->mode==FIND_TEXT) {
        if (*s->query && !s->found) SDL_strlcpy(status,"No match",sizeof status);
    } else if (s->failed) SDL_strlcpy(status,"Scan failed",sizeof status);
    else if (s->thread && !SDL_GetAtomicInt(&s->done)) SDL_strlcpy(status,"Searching...",sizeof status);
    else if (total) SDL_snprintf(status,sizeof status,"%d / %d%s",s->selected+1,total,
                                  total==RESULT_LIMIT ? "+" : "");
    else if (*s->query || s->mode==FIND_FILE) SDL_strlcpy(status,"No results",sizeof status);
    const char *prefix=s->mode==FIND_TEXT ? "Find" : s->mode==FIND_FILE ? "Files" : "Grep";
    label(v,PAD,y+7,prefix,strlen(prefix),ACCENT);
    int status_x=w-PAD-(int)strlen(status)*v->cell;
    int left=PAD+7*v->cell;
    int width=0,height=0;
    TTF_GetStringSize(v->font,s->query,0,&width,&height);
    int x=SDL_min(left,status_x-width-PAD);
    SDL_Rect clip={left,y,status_x-left,BAR};
    SDL_SetRenderClipRect(v->renderer,&clip);
    label(v,x,y+7,s->query,strlen(s->query),INK);
    fill(v,(Rect){x+width,y+6,2,v->height-3},ACCENT);
    SDL_SetRenderClipRect(v->renderer,NULL);
    label(v,status_x,y+7,status,strlen(status),ACCENT);
    y+=BAR;
    for (int i=first; i<first+rows; i++,y+=v->height) {
        Match *row=&s->hits[i];
        char text[1024];
        if (row->line) SDL_snprintf(text,sizeof text,"%s:%d   %s",row->path,row->line,row->excerpt);
        else SDL_strlcpy(text,row->path,sizeof text);
        if (i==s->selected) fill(v,(Rect){0,y,w,v->height},0x304357);
        label(v,PAD,y+1,text,strlen(text),i==s->selected ? ACCENT : INK);
    }
}

static void draw_tool(View *v,Panel *p,Rect box,bool active) {
    SDL_Rect clip={box.x,box.y,box.w,box.h};
    SDL_SetRenderClipRect(v->renderer,&clip);
    int x=box.x+PAD, y=box.y+PAD;
    int rows=visible_rows(v,box);
    if (p->kind==PANEL_EXPLORER) {
        Explorer *dir=&p->explorer;
        if (dir->selected<dir->top) dir->top=dir->selected;
        if (dir->selected>=dir->top+rows) dir->top=dir->selected-rows+1;
        if (!dir->count) label(v,x,y,"Empty directory",15,INK);
        for (int i=dir->top;i<dir->count && i<dir->top+rows;i++,y+=v->height) {
            Entry item=dir->entries[i];
            if (i==dir->selected)
                fill(v,(Rect){box.x,y-2,box.w,v->height},active ? 0x304357 : 0x232832);
            char text[1024];
            SDL_snprintf(text,sizeof text,"%s%s",item.name,item.directory ? "/" : "");
            label(v,x,y,text,strlen(text),item.directory ? ACCENT : INK);
        }
    } else {
        Shell *s=p->terminal;
        y+=(rows-1)*v->height;
        const char *line=s->process ? s->command : "Exited. Enter to restart";
        size_t n=strlen(line), cols=(size_t)SDL_max(1,(box.w-2*PAD)/v->cell-3);
        size_t skip=n>cols ? n-cols : 0;
        while ((line[skip]&0xc0)==0x80) skip++;
        label(v,x,y,">",1,active ? ACCENT : INK);
        label(v,x+2*v->cell,y,line+skip,n-skip,INK);
        if (active && s->process)
            fill(v,(Rect){x+(2+(int)(n-skip))*v->cell,y,2,v->height-4},ACCENT);
        size_t end=s->used;
        if (end && s->output[end-1]=='\n') end--;
        while (--rows && end) {
            size_t start=end;
            while (start && s->output[start-1]!='\n') start--;
            if (end>start && s->output[end-1]=='\r') end--;
            y-=v->height;
            label(v,x,y,s->output+start,SDL_min(end-start,cols+3),INK);
            end=start ? start-1 : 0;
        }
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

void draw(View *v) {
    int w,h;
    SDL_GetRenderOutputSize(v->renderer,&w,&h);
    if (w<100 || h<100) return;
    Workspace *ws=v->workspace;
    Page *current=&ws->pages[ws->active];
    Tab *t=&current->layout;
    layout(t,(Rect){0,BAR,w,h-BAR});
    fill(v,(Rect){0,0,w,h},0x111419);
    fill(v,(Rect){0,BAR,w,h-BAR},BG);
    int available=w-SDL_min(w/2,22*v->cell);
    v->tab_width=SDL_min(210,available/ws->count);
    for (int i=0; i<ws->count; i++) {
        Page *page=&ws->pages[i];
        Panel *active=&page->panels[page->layout.focus];
        bool dirty=false;
        for (int j=0; j<page->layout.count; j++)
            if (page->panels[j].kind==PANEL_EDITOR && page->panels[j].editor.doc.dirty) dirty=true;
        const char *name=active->path ? active->path : "Untitled";
        for (const char *p=name; *p; p++)
            if (*p=='/' || *p=='\\') name=p+1;
        if (active->kind==PANEL_TERMINAL) name="Terminal";
        if (active->kind==PANEL_EXPLORER) name="Explorer";
        char title[512];
        SDL_snprintf(title,sizeof title,"%d%s %s",i+1,dirty ? "*" : "",name);
        int x=i*v->tab_width;
        SDL_Rect clip={x,0,v->tab_width-1,BAR};
        SDL_SetRenderClipRect(v->renderer,&clip);
        if (i==ws->active) {
            fill(v,(Rect){x,0,v->tab_width,BAR},BG);
            fill(v,(Rect){x,0,v->tab_width,2},ACCENT);
        }
        label(v,x+SDL_min(10,v->tab_width/8),(BAR-TTF_GetFontHeight(v->font))/2,
              title,strlen(title),i==ws->active ? INK : 0x949faf);
        SDL_SetRenderClipRect(v->renderer,NULL);
    }
    for (int i=0; i<t->count; i++) {
        Panel *item=&current->panels[i];
        if (t->boxes[i].w<1 || t->boxes[i].h<1) continue;
        if (item->kind==PANEL_EDITOR)
            draw_pane(v,&item->editor,focused(&item->editor),t->boxes[i],i==t->focus);
        else draw_tool(v,item,t->boxes[i],i==t->focus);
    }
    for (int i=0; i<t->count-1; i++)
        fill(v,t->branches[i].divider,v->dragging==i+1 ? ACCENT : 0x48505d);
    const char *modes[]={"NORMAL","INSERT","VISUAL","VISUAL LINE"};
    char status[64], count[16]="";
    Modal *m=&v->modal;
    if (m->count) SDL_snprintf(count,sizeof count,"%u",m->count);
    PanelKind type=current->panels[t->focus].kind;
    const char *mode=type==PANEL_TERMINAL ? "TERMINAL" : type==PANEL_EXPLORER ? "EXPLORER" : modes[m->mode];
    if (m->seeking) mode="CHARACTER";
    SDL_snprintf(status,sizeof status,"%s%s%s%s",*v->sequence ? v->sequence : mode,
                 m->pending==YANK ? "  YANK" : m->pending==DELETE_OP ? "  DELETE" : m->pending==CHANGE_OP ? "  CHANGE" : "",
                 m->count ? "  " : "",count);
    int sw=0,sh=0;
    TTF_GetStringSize(v->font,status,0,&sw,&sh);
    fill(v,(Rect){w-sw-2*PAD,0,sw+2*PAD,BAR},0x111419);
    label(v,w-sw-PAD,(BAR-sh)/2,status,strlen(status),ACCENT);
    if (v->shell.editing || v->shell.visible) prompt(v,w,h);
    if (v->search.mode) draw_search(v,w,h);
    SDL_RenderPresent(v->renderer);
}

void pointer(View *v, float x, float y, bool press) {
    Page *current=&v->workspace->pages[v->workspace->active];
    Tab *t=&current->layout;
    if (press) {
        v->dragging=0;
        for (int i=0; i<t->count-1; i++) {
            Rect r=t->branches[i].divider;
            if (x>=r.x-3 && x<r.x+r.w+3 && y>=r.y-3 && y<r.y+r.h+3) {
                v->dragging=i+1;
                break;
            }
        }
    }
    if (v->dragging) {
        Branch *b=&t->branches[v->dragging-1];
        Rect r=b->area;
        int span=b->stacked ? r.h : r.w;
        if (span>1) {
            float ratio=(b->stacked ? y-r.y : x-r.x)/(span-1);
            float limit=SDL_min(0.49f,(b->stacked ? 58.0f : 74.0f)/span);
            b->ratio=SDL_clamp(ratio,limit,1-limit);
        }
        return;
    }
    if (!press) return;
    for (int i=0; i<t->count; i++) {
        Rect r = t->boxes[i];
        if (x<r.x || x>=r.x+r.w || y<r.y || y>=r.y+r.h) continue;
        t->focus = i;
        if (current->panels[i].kind!=PANEL_EDITOR) return;
        Editor *e=&current->panels[i].editor;
        Document *d=&e->doc;
        Pane *p = focused(e);
        size_t pos = p->top;
        int row = ((int)y-r.y-PAD)/v->height;
        while (row-->0 && pos<d->length) pos = next_char(d,line_end(d,pos));
        int col = ((int)x-r.x-PAD+v->cell/2)/v->cell;
        p->cursor = at_column(d,pos,p->left+SDL_max(col,0));
    }
}
