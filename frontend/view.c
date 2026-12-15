#include "view.h"
#include <string.h>

enum { PAD=14 };

static unsigned tint(const View *v,ThemeRole role) {
    return v->theme.colors[role];
}

bool set_font(View *v,const char *path,int size) {
    const char *defaults[] = {
        SDL_getenv("GE_FONT"), "C:/Windows/Fonts/consola.ttf",
        "/System/Library/Fonts/Menlo.ttc", "/System/Library/Fonts/Monaco.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf",
        "/usr/share/fonts/TTF/DejaVuSansMono.ttf",
        "/usr/share/fonts/dejavu-sans-mono-fonts/DejaVuSansMono.ttf"
    };
    TTF_Font *font=NULL;
    if (*path && strcmp(path,"auto")) {
        char *absolute=NULL;
        if (path[0]!='/' && path[0]!='\\' && path[1]!=':') {
            if (SDL_asprintf(&absolute,"%s%s",SDL_GetBasePath(),path)<0) return false;
            path=absolute;
        }
        font=TTF_OpenFont(path,(float)size);
        SDL_free(absolute);
    } else {
        for (size_t i=0; i<SDL_arraysize(defaults) && !font; i++)
            if (defaults[i]) font=TTF_OpenFont(defaults[i],(float)size);
    }
    if (!font) return false;
    int cell,height;
    if (!TTF_FontIsFixedWidth(font) || !TTF_GetStringSize(font,"M",1,&cell,&height) || cell<1) {
        TTF_CloseFont(font);
        return SDL_SetError("Choose a monospaced font for ge.");
    }
    if (v->font) TTF_CloseFont(v->font);
    v->font=font;
    v->size=size;
    v->cell=cell;
    v->height=TTF_GetFontLineSkip(font)+4;
    v->bar=SDL_max(34,SDL_max(height,TTF_GetFontHeight(font))+14);
    return true;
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

// Highlight only visible rows. Token boundaries use byte offsets into the document.
static ThemeRole token(const char *s,size_t *pos,size_t end) {
    size_t start=*pos;
    unsigned char ch=s[(*pos)++];
    if (ch=='/' && *pos<end && (s[*pos]=='/' || s[*pos]=='*')) {
        if (s[*pos]=='/') *pos=end;
        else {
            (*pos)++;
            while (*pos+1<end && !(s[*pos]=='*' && s[*pos+1]=='/')) (*pos)++;
            *pos=SDL_min(*pos+2,end);
        }
        return THEME_SUBTLE;
    }
    if (ch=='"' || ch=='\'' || ch=='`') {
        while (*pos<end) {
            char c=s[(*pos)++];
            if (c=='\\' && *pos<end) (*pos)++;
            else if (c==ch) break;
        }
        return THEME_GOLD;
    }
    if (SDL_isalnum(ch) || ch=='_' || ch=='@' || ch=='#' || ch>=128) {
        while (*pos<end) {
            unsigned char c=s[*pos];
            if (c<128 && !SDL_isalnum(c) && c!='_') break;
            (*pos)++;
        }
        if (SDL_isdigit(ch)) return THEME_ROSE;
        if (ch=='@' || ch=='#') return THEME_IRIS;
        static const char *keywords[]={
            "fn","return","if","else","for","in","while","do","break","continue",
            "switch","case","default","struct","union","enum","typedef","const",
            "static","extern","import","alias","defer","cast","sizeof","goto"
        };
        static const char *types[]={
            "void","int","float","double","char","unsigned","long","short","bool",
            "size_t","string","byte","cstring","rawptr","i8","i16","i32","i64",
            "u8","u16","u32","u64","f32","f64"
        };
        size_t len=*pos-start;
        for (size_t i=0;i<SDL_arraysize(keywords);i++)
            if (strlen(keywords[i])==len && !memcmp(s+start,keywords[i],len)) return THEME_IRIS;
        for (size_t i=0;i<SDL_arraysize(types);i++)
            if (strlen(types[i])==len && !memcmp(s+start,types[i],len)) return THEME_FOAM;
        if (*pos<end && s[*pos]=='(') return THEME_ROSE;
        if (SDL_isupper(ch)) return THEME_FOAM;
    }
    if (strchr("+-*/%=<>!&|^?:",ch)) return THEME_LOVE;
    return THEME_TEXT;
}

static bool highlight_path(const char *path) {
    const char *ext=path ? strrchr(path,'.') : NULL;
    return ext && (!SDL_strcasecmp(ext,".gala") || !SDL_strcasecmp(ext,".c") ||
                   !SDL_strcasecmp(ext,".h"));
}

static void draw_pane(View *v, Panel *panel, Rect box, bool active) {
    Editor *e=&panel->editor;
    Pane *p=focused(e);
    bool highlight=v->theme.syntax && highlight_path(panel->path);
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
            fill(v,(Rect){box.x,y-2,box.w,v->height},tint(v,THEME_LINE));
        if (active && hi>lo && hi>start && lo<=end) {
            size_t a=lo<=start ? 0 : column(d,lo);
            size_t b=hi>end ? column(d,end)+1 : column(d,hi);
            a=SDL_max(a,p->left);
            b=SDL_min(b,p->left+cols);
            if (b>a) fill(v,(Rect){x+(int)(a-p->left)*v->cell,y-2,
                                   (int)(b-a)*v->cell,v->height},tint(v,THEME_SELECTION));
        }
        if (active && start == line) {
            int caret=x+(int)(col-p->left)*v->cell;
            if (v->modal.mode==INSERT) fill(v,(Rect){caret,y,2,v->height-4},tint(v,THEME_FOAM));
            else fill(v,(Rect){caret,y+v->height-4,v->cell,2},tint(v,THEME_ROSE));
        }
        size_t i=at_column(d,start,p->left);
        size_t c=column(d,i), token_end=start;
        ThemeRole role=THEME_TEXT;
        while (i<end && c<p->left+cols) {
            if (d->bytes[i]=='\t') {
                c+=4-c%4;
                i++;
                continue;
            }
            if (highlight) {
                while (token_end<=i) role=token(d->bytes,&token_end,end);
            } else token_end=end;
            size_t run=i,first=c;
            while (i<token_end && c<p->left+cols && d->bytes[i]!='\t') {
                i=next_char(d,i);
                c++;
            }
            if (!highlight || i-run>1 || d->bytes[run]!=' ')
                label(v,x+(int)(first-p->left)*v->cell,y,d->bytes+run,i-run,tint(v,role));
        }
        if (end == d->length) break;
        start = next_char(d,end);
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

static void prompt(View *v, int w, int h) {
    Shell *s=&v->shell;
    int y=h-v->height-8;
    fill(v,(Rect){0,y,w,h-y},tint(v,THEME_SURFACE));
    size_t cols=(size_t)SDL_max(1,(w-2*PAD)/v->cell-2);
    if (s->editing) {
        size_t skip=0, len=strlen(s->command);
        if (len>cols) skip=len-cols;
        while ((s->command[skip]&0xc0)==0x80) skip++;
        label(v,PAD,y+4,":",1,tint(v,THEME_ROSE));
        label(v,PAD+v->cell,y+4,s->command+skip,len-skip,tint(v,THEME_TEXT));
        return;
    }
    char header[64];
    if (s->process) SDL_strlcpy(header,"running",sizeof header);
    else SDL_snprintf(header,sizeof header,"exit %d",s->status);
    label(v,PAD,y+4,header,strlen(header),tint(v,s->process || !s->status ? THEME_FOAM : THEME_LOVE));
    label(v,PAD+10*v->cell,y+4,s->command,strlen(s->command),tint(v,THEME_TEXT));
    size_t end=s->used;
    if (end && s->output[end-1]=='\n') end--;
    for (int i=0; i<8 && end && y>v->bar+v->height; i++) {
        size_t start=end;
        while (start && s->output[start-1]!='\n') start--;
        if (end>start && s->output[end-1]=='\r') end--;
        y-=v->height;
        fill(v,(Rect){0,y,w,v->height},tint(v,THEME_SURFACE));
        label(v,PAD,y,s->output+start,SDL_min(end-start,cols),tint(v,THEME_TEXT));
        end=start ? start-1 : 0;
    }
    fill(v,(Rect){0,y-1,w,1},tint(v,THEME_DIVIDER));
}

static void draw_search(View *v, int w, int h) {
    Search *s=&v->search;
    int total=SDL_GetAtomicInt(&s->count);
    int rows=SDL_min(total,SDL_min(10,(h-v->bar)/v->height-1));
    int first=SDL_max(0,s->selected-rows+1);
    int y=s->mode==FIND_TEXT ? 0 : h-v->bar-rows*v->height;
    fill(v,(Rect){0,y,w,v->bar+rows*v->height},tint(v,THEME_SURFACE));
    fill(v,(Rect){0,y,w,1},tint(v,THEME_ROSE));
    char status[64]="";
    if (s->mode==FIND_TEXT) {
        if (*s->query && !s->found) SDL_strlcpy(status,"No match",sizeof status);
    } else if (s->failed) SDL_strlcpy(status,"Scan failed",sizeof status);
    else if (s->thread && !SDL_GetAtomicInt(&s->done)) SDL_strlcpy(status,"Searching...",sizeof status);
    else if (total) SDL_snprintf(status,sizeof status,"%d / %d%s",s->selected+1,total,
                                  total==RESULT_LIMIT ? "+" : "");
    else if (*s->query || s->mode==FIND_FILE) SDL_strlcpy(status,"No results",sizeof status);
    const char *prefix=s->mode==FIND_TEXT ? "Find" : s->mode==FIND_FILE ? "Files" : "Grep";
    label(v,PAD,y+7,prefix,strlen(prefix),tint(v,THEME_ROSE));
    int status_x=w-PAD-(int)strlen(status)*v->cell;
    int left=PAD+6*v->cell;
    if (status_x-left<4*v->cell) {
        status[0]=0;
        status_x=w-PAD;
    }
    int width=0,height=0;
    TTF_GetStringSize(v->font,s->query,0,&width,&height);
    int x=SDL_min(left,status_x-width-PAD);
    SDL_Rect clip={left,y,SDL_max(1,status_x-left),v->bar};
    SDL_SetRenderClipRect(v->renderer,&clip);
    label(v,x,y+7,s->query,strlen(s->query),tint(v,THEME_TEXT));
    fill(v,(Rect){x+width,y+6,2,v->height-3},tint(v,THEME_ROSE));
    SDL_SetRenderClipRect(v->renderer,NULL);
    label(v,status_x,y+7,status,strlen(status),tint(v,THEME_ROSE));
    y+=v->bar;
    for (int i=first; i<first+rows; i++,y+=v->height) {
        Match *row=&s->hits[i];
        char text[1024];
        if (row->line) SDL_snprintf(text,sizeof text,"%s:%d   %s",row->path,row->line,row->excerpt);
        else SDL_strlcpy(text,row->path,sizeof text);
        if (i==s->selected) fill(v,(Rect){0,y,w,v->height},tint(v,THEME_SELECTION));
        label(v,PAD,y+1,text,strlen(text),i==s->selected ? tint(v,THEME_GOLD) : tint(v,THEME_TEXT));
    }
}

static unsigned terminal_color(View *v,Terminal *t,VTermColor c) {
    if (VTERM_COLOR_IS_DEFAULT_FG(&c)) return tint(v,THEME_TEXT);
    if (VTERM_COLOR_IS_DEFAULT_BG(&c)) return tint(v,THEME_BASE);
    static const ThemeRole ansi[]={
        THEME_OVERLAY,THEME_LOVE,THEME_FOAM,THEME_GOLD,THEME_IRIS,THEME_ROSE,THEME_PINE,THEME_TEXT,
        THEME_MUTED,THEME_LOVE,THEME_FOAM,THEME_GOLD,THEME_IRIS,THEME_ROSE,THEME_FOAM,THEME_TEXT
    };
    if (v->theme.terminal_palette && VTERM_COLOR_IS_INDEXED(&c) && c.indexed.idx<16)
        return tint(v,ansi[c.indexed.idx]);
    vterm_screen_convert_color_to_rgb(t->screen,&c);
    return ((unsigned)c.rgb.red<<16) | ((unsigned)c.rgb.green<<8) | c.rgb.blue;
}

static void draw_terminal(View *v,Terminal *t,Rect box,bool active) {
    int cols=SDL_max(2,(box.w-2*PAD)/v->cell);
    terminal_size(t,cols,visible_rows(v,box));
    VTermPos caret;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt),&caret);
    for (int r=0;r<t->rows;r++) {
        int y=box.y+PAD+r*v->height;
        char run[1024];
        int first=0;
        unsigned color=tint(v,THEME_TEXT);
        size_t used=0;
        for (int c=0;c<=cols;c++) {
            VTermScreenCell cell={0};
            if (c<cols) vterm_screen_get_cell(t->screen,(VTermPos){r,c},&cell);
            unsigned fg=terminal_color(v,t,cell.fg),bg=terminal_color(v,t,cell.bg);
            if (cell.attrs.reverse) { unsigned tmp=fg; fg=bg; bg=tmp; }
            int at=r*cols+c;
            if (t->anchor>=0 && at>=SDL_min(t->anchor,t->end) && at<=SDL_max(t->anchor,t->end))
                bg=tint(v,THEME_SELECTION);
            bool blank=!cell.chars[0] || cell.chars[0]==UINT32_MAX;
            if (used && (blank || color!=fg || used+4*VTERM_MAX_CHARS_PER_CELL>=sizeof run)) {
                label(v,box.x+PAD+first*v->cell,y,run,used,color);
                used=0;
            }
            if (c==cols) break;
            int x=box.x+PAD+c*v->cell;
            if (bg!=tint(v,THEME_BASE)) fill(v,(Rect){x,y-2,v->cell,v->height},bg);
            if (active && r==caret.row && c==caret.col)
                fill(v,(Rect){x,y,2,v->height-4},tint(v,THEME_ROSE));
            if (blank) continue;
            if (!used) { first=c; color=fg; }
            for (int j=0;j<VTERM_MAX_CHARS_PER_CELL && cell.chars[j];j++)
                used=(size_t)(SDL_UCS4ToUTF8(cell.chars[j],run+used)-run);
        }
    }
    if (!t->pty) {
        fill(v,(Rect){box.x,box.y,box.w,v->height+4},tint(v,THEME_BASE));
        label(v,box.x+PAD,box.y+2,"Exited. Enter to restart",24,tint(v,THEME_ROSE));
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
        if (!dir->count) label(v,x,y,"Empty directory",15,tint(v,THEME_TEXT));
        for (int i=dir->top;i<dir->count && i<dir->top+rows;i++,y+=v->height) {
            Entry item=dir->entries[i];
            if (i==dir->selected)
                fill(v,(Rect){box.x,y-2,box.w,v->height},active ? tint(v,THEME_SELECTION) : tint(v,THEME_OVERLAY));
            char text[1024];
            SDL_snprintf(text,sizeof text,"%s%s",item.name,item.directory ? "/" : "");
            label(v,x,y,text,strlen(text),item.directory ? tint(v,THEME_FOAM) : tint(v,THEME_TEXT));
        }
    } else {
        draw_terminal(v,p->terminal,box,active);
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
    layout(t,(Rect){0,v->bar,w,h-v->bar});
    fill(v,(Rect){0,0,w,h},tint(v,THEME_SURFACE));
    fill(v,(Rect){0,v->bar,w,h-v->bar},tint(v,THEME_BASE));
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
        SDL_Rect clip={x,0,v->tab_width-1,v->bar};
        SDL_SetRenderClipRect(v->renderer,&clip);
        if (i==ws->active) {
            fill(v,(Rect){x,0,v->tab_width,v->bar},tint(v,THEME_BASE));
            fill(v,(Rect){x,0,v->tab_width,2},tint(v,THEME_ROSE));
        }
        label(v,x+SDL_min(10,v->tab_width/8),(v->bar-TTF_GetFontHeight(v->font))/2,
              title,strlen(title),i==ws->active ? tint(v,THEME_TEXT) : tint(v,THEME_SUBTLE));
        SDL_SetRenderClipRect(v->renderer,NULL);
    }
    for (int i=0; i<t->count; i++) {
        Panel *item=&current->panels[i];
        if (t->boxes[i].w<1 || t->boxes[i].h<1) continue;
        if (item->kind==PANEL_EDITOR)
            draw_pane(v,item,t->boxes[i],i==t->focus);
        else draw_tool(v,item,t->boxes[i],i==t->focus);
    }
    for (int i=0; i<t->count-1; i++)
        fill(v,t->branches[i].divider,v->dragging==i+1 ? tint(v,THEME_ROSE) : tint(v,THEME_DIVIDER));
    if (v->moving && v->drop && v->drop<=t->count) {
        Rect target=t->boxes[v->drop-1];
        SDL_FRect frame={target.x+1,target.y+1,target.w-2,target.h-2};
        SDL_Color outline=rgb(tint(v,THEME_ROSE));
        SDL_SetRenderDrawColor(v->renderer,outline.r,outline.g,outline.b,255);
        SDL_RenderRect(v->renderer,&frame);
    }
    const char *modes[]={"NORMAL","INSERT","VISUAL","VISUAL LINE"};
    char status[64], count[16]="";
    Modal *m=&v->modal;
    if (m->count) SDL_snprintf(count,sizeof count,"%u",m->count);
    PanelKind type=current->panels[t->focus].kind;
    const char *mode=type==PANEL_TERMINAL ? "TERMINAL" : type==PANEL_EXPLORER ? "EXPLORER" : modes[m->mode];
    if (m->seeking) mode=m->seeking==REPLACE_CHAR ? "REPLACE CHAR" : "CHARACTER";
    if (v->moving) mode="MOVE";
    SDL_snprintf(status,sizeof status,"%s%s%s%s",*v->sequence ? v->sequence : mode,
                 m->pending==YANK ? "  YANK" : m->pending==DELETE_OP ? "  DELETE" : m->pending==CHANGE_OP ? "  CHANGE" : "",
                 m->count ? "  " : "",count);
    int sw=0,sh=0;
    TTF_GetStringSize(v->font,status,0,&sw,&sh);
    fill(v,(Rect){w-sw-2*PAD,0,sw+2*PAD,v->bar},tint(v,THEME_SURFACE));
    label(v,w-sw-PAD,(v->bar-sh)/2,status,strlen(status),
          tint(v,m->mode==INSERT ? THEME_FOAM : m->mode==NORMAL ? THEME_IRIS : THEME_GOLD));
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
        int position=b->stacked ? (int)y-r.y : (int)x-r.x;
        drag_divider(t,v->dragging-1,position);
        return;
    }
    if (!press) {
        Panel *item=&current->panels[t->focus];
        if (item->kind==PANEL_TERMINAL && item->terminal->dragging) {
            Terminal *term=item->terminal;
            Rect r=t->boxes[t->focus];
            int row=SDL_clamp(((int)y-r.y-PAD)/v->height,0,term->rows-1);
            int col=SDL_clamp(((int)x-r.x-PAD)/v->cell,0,term->cols-1);
            term->end=row*term->cols+col;
        }
        return;
    }
    for (int i=0; i<t->count; i++) {
        Rect r = t->boxes[i];
        if (x<r.x || x>=r.x+r.w || y<r.y || y>=r.y+r.h) continue;
        t->focus = i;
        if (current->panels[i].kind==PANEL_TERMINAL) {
            Terminal *term=current->panels[i].terminal;
            term->dragging=true;
            pointer(v,x,y,false);
            term->anchor=term->end;
            return;
        }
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
