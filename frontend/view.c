#include "view.h"
#include <string.h>

enum { PAD=8, PANE_PAD=6, MARGIN=4, PANE_GAP=2, TAB_GAP=4, RADIUS=9 };

static Rect inset(Rect box, int padding) {
    return (Rect){box.x+padding,box.y+padding,box.w-2*padding,box.h-2*padding};
}

static Rect pane_frame(Rect box) {
    return inset(box,PANE_GAP);
}

static Rect pane_content(Rect box) {
    return inset(pane_frame(box),PANE_PAD);
}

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
    static const char *ui_paths[]={
        "C:/Windows/Fonts/segoeui.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/TTF/DejaVuSans.ttf",
        "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf"
    };
    TTF_Font *ui=NULL;
    for (size_t i=0;i<SDL_arraysize(ui_paths) && !ui;i++)
        ui=TTF_OpenFont(ui_paths[i],(float)SDL_clamp(size-2,12,24));
    if (v->ui_font) TTF_CloseFont(v->ui_font);
    if (v->font) TTF_CloseFont(v->font);
    v->ui_font=ui;
    v->font=font;
    v->size=size;
    v->cell=cell;
    v->height=TTF_GetFontLineSkip(font)+4;
    v->bar=SDL_max(36,SDL_max(height,TTF_GetFontHeight(font))+14);
    return true;
}

static SDL_Color rgb(unsigned color) {
    return (SDL_Color){color>>16, color>>8, color, 255};
}

static unsigned mix(unsigned a, unsigned b, int weight) {
    unsigned out=0;
    for (int shift=0;shift<24;shift+=8) {
        unsigned first=(a>>shift)&255, second=(b>>shift)&255;
        out|=((first*(100-weight)+second*weight)/100)<<shift;
    }
    return out;
}

static void fill(View *v, Rect box, unsigned color) {
    if (box.w<=0 || box.h<=0) return;
    SDL_Color c = rgb(color);
    SDL_SetRenderDrawColor(v->renderer,c.r,c.g,c.b,255);
    SDL_FRect r = {box.x,box.y,box.w,box.h};
    SDL_RenderFillRect(v->renderer,&r);
}

static void rounded(View *v, Rect box, int radius, unsigned color) {
    radius=SDL_min(radius,SDL_min(box.w,box.h)/2);
    if (radius<=0) {
        fill(v,box,color);
        return;
    }
    fill(v,(Rect){box.x,box.y+radius,box.w,box.h-2*radius},color);
    SDL_Color c=rgb(color);
    SDL_SetRenderDrawColor(v->renderer,c.r,c.g,c.b,255);
    for (int y=0;y<radius;y++) {
        float dy=radius-y-0.5f;
        float edge=radius-SDL_sqrtf(radius*radius-dy*dy);
        SDL_FRect ends[]={
            {box.x+edge,box.y+y,box.w-2*edge,1},
            {box.x+edge,box.y+box.h-y-1,box.w-2*edge,1}
        };
        SDL_RenderFillRects(v->renderer,ends,SDL_arraysize(ends));
    }
}

static void card(View *v, Rect box, unsigned background, unsigned border) {
    rounded(v,box,RADIUS,border);
    rounded(v,inset(box,1),RADIUS-1,background);
}

static void clip_to(View *v, Rect box) {
    SDL_Rect clip={box.x,box.y,SDL_max(0,box.w),SDL_max(0,box.h)};
    SDL_SetRenderClipRect(v->renderer,&clip);
}

static void text_at(View *v, TTF_Font *font, int x, int y, const char *text, size_t n, unsigned color) {
    if (!n) return;
    SDL_Surface *s = TTF_RenderText_Blended(font,text,n,rgb(color));
    if (!s) return;
    SDL_Texture *texture = SDL_CreateTextureFromSurface(v->renderer,s);
    SDL_FRect dst = {x,y,s->w,s->h};
    if (texture) SDL_RenderTexture(v->renderer,texture,NULL,&dst);
    SDL_DestroyTexture(texture);
    SDL_DestroySurface(s);
}

static void label(View *v, int x, int y, const char *text, size_t n, unsigned color) {
    text_at(v,v->font,x,y,text,n,color);
}

static TTF_Font *ui_font(View *v) {
    return v->ui_font ? v->ui_font : v->font;
}

static int text_width(TTF_Font *font, const char *text) {
    int width=0;
    if (*text) TTF_GetStringSize(font,text,0,&width,NULL);
    return width;
}

static void ui_label(View *v, int x, Rect row, const char *text, unsigned color) {
    TTF_Font *font=ui_font(v);
    text_at(v,font,x,row.y+(row.h-TTF_GetFontHeight(font))/2,text,strlen(text),color);
}

static unsigned border_color(View *v) {
    return mix(tint(v,THEME_SURFACE),tint(v,THEME_DIVIDER),56);
}

int visible_rows(View *v, Rect box) {
    return SDL_max(1,pane_content(box).h/v->height);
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
    int rows=visible_rows(v,box);
    Rect content=pane_content(box);
    Rect clip=pane_frame(box);
    clip_to(v,inset(clip,4));
    size_t cols=SDL_max(1,content.w/v->cell);
    reveal_cursor(d,p,rows,cols);
    size_t col = column(d,p->cursor);
    size_t line = line_start(d,p->cursor);
    size_t start = p->top;
    for (int row=0; row<rows; row++) {
        int y=content.y+row*v->height;
        int x=content.x;
        size_t end = line_end(d,start);
        if (active && start == line)
            rounded(v,(Rect){clip.x+5,y-2,clip.w-10,v->height},5,tint(v,THEME_LINE));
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
    size_t starts[8], lengths[8];
    int width=SDL_min(w-4*MARGIN,760);
    int limit=SDL_clamp((h-2*v->bar-4*MARGIN)/v->height,0,8);
    size_t end=s->editing ? 0 : s->used;
    if (end && s->output[end-1]=='\n') end--;
    int rows=0;
    while (end && rows<limit) {
        size_t start=end;
        while (start && s->output[start-1]!='\n') start--;
        starts[rows]=start;
        lengths[rows]=end-start-(end>start && s->output[end-1]=='\r');
        rows++;
        end=start ? start-1 : 0;
    }
    int panel_height=v->bar+rows*v->height+(rows ? 8 : 0);
    Rect box={(w-width)/2,h-v->bar-MARGIN-panel_height,width,panel_height};
    Rect header={box.x+PAD,box.y+panel_height-v->bar,box.w-2*PAD,v->bar};
    card(v,box,tint(v,THEME_SURFACE),border_color(v));
    clip_to(v,inset(box,5));
    for (int row=rows-1;row>=0;row--) {
        int y=box.y+8+(rows-1-row)*v->height;
        label(v,header.x,y,s->output+starts[row],lengths[row],tint(v,THEME_TEXT));
    }
    if (rows) fill(v,(Rect){header.x,header.y,header.w,1},border_color(v));
    char status[32];
    if (s->editing) SDL_strlcpy(status,">",sizeof status);
    else if (s->process) SDL_strlcpy(status,"Running",sizeof status);
    else SDL_snprintf(status,sizeof status,"Exit %d",s->status);
    unsigned accent=tint(v,s->editing ? THEME_ROSE : s->process || !s->status ? THEME_FOAM : THEME_LOVE);
    ui_label(v,header.x,header,status,accent);
    int x=header.x+text_width(ui_font(v),status)+PAD;
    size_t skip=0, len=strlen(s->command);
    if (s->editing) {
        size_t cols=SDL_max(1,(header.x+header.w-x)/v->cell-1);
        if (len>cols) skip=len-cols;
        while ((s->command[skip]&0xc0)==0x80) skip++;
    }
    int y=header.y+(header.h-TTF_GetFontHeight(v->font))/2;
    label(v,x,y,s->command+skip,len-skip,tint(v,THEME_TEXT));
    if (s->editing) {
        int caret=x+text_width(v->font,s->command+skip);
        fill(v,(Rect){caret,y,2,TTF_GetFontHeight(v->font)},accent);
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

static void draw_search(View *v, int w, int h) {
    Search *s=&v->search;
    int total=SDL_GetAtomicInt(&s->count);
    int row_height=v->height+4;
    int capacity=SDL_clamp((h-2*v->bar-4*MARGIN)/row_height,0,10);
    int rows=SDL_min(total,capacity);
    int first=SDL_max(0,s->selected-rows+1);
    int width=SDL_min(w-4*MARGIN,680);
    Rect box={(w-width)/2,v->bar+2*MARGIN,width,v->bar+rows*row_height+(rows ? MARGIN : 0)};
    Rect header={box.x+PAD,box.y,box.w-2*PAD,v->bar};
    card(v,box,tint(v,THEME_SURFACE),border_color(v));
    char status[64]="";
    if (s->mode==FIND_TEXT) {
        if (*s->query && !s->found) SDL_strlcpy(status,"No match",sizeof status);
    } else if (s->failed) SDL_strlcpy(status,"Scan failed",sizeof status);
    else if (s->thread && !SDL_GetAtomicInt(&s->done)) SDL_strlcpy(status,"Searching...",sizeof status);
    else if (total) SDL_snprintf(status,sizeof status,"%d / %d%s",s->selected+1,total,
                                  total==RESULT_LIMIT ? "+" : "");
    else if (*s->query || s->mode==FIND_FILE) SDL_strlcpy(status,"No results",sizeof status);
    const char *prefix=s->mode==FIND_TEXT ? "Find" : s->mode==FIND_FILE ? "Files" : "Grep";
    unsigned subtle=tint(v,THEME_SUBTLE), text=tint(v,THEME_TEXT), rose=tint(v,THEME_ROSE);
    TTF_Font *font=ui_font(v);
    int left=header.x+text_width(font,prefix)+PAD;
    int status_x=header.x+header.w-text_width(font,status);
    if (status_x-left<5*v->cell) {
        status[0]=0;
        status_x=header.x+header.w;
    }
    ui_label(v,header.x,header,prefix,rose);
    ui_label(v,status_x,header,status,subtle);
    Rect field={left,header.y+6,status_x-left-8,header.h-12};
    rounded(v,field,6,tint(v,THEME_BASE));
    Rect input={field.x+6,field.y+1,field.w-12,field.h-2};
    clip_to(v,input);
    int query_width=text_width(v->font,s->query);
    int x=SDL_min(input.x,input.x+input.w-query_width-2);
    int y=field.y+(field.h-TTF_GetFontHeight(v->font))/2;
    label(v,x,y,s->query,strlen(s->query),text);
    fill(v,(Rect){x+query_width,y,2,TTF_GetFontHeight(v->font)},rose);
    SDL_SetRenderClipRect(v->renderer,NULL);
    if (rows) fill(v,(Rect){header.x,header.y+header.h,header.w,1},border_color(v));
    Rect result={box.x+6,header.y+header.h+4,box.w-12,row_height};
    for (int i=first;i<first+rows;i++,result.y+=row_height) {
        Match *row=&s->hits[i];
        char description[1024];
        if (row->line) SDL_snprintf(description,sizeof description,"%s:%d   %s",row->path,row->line,row->excerpt);
        else SDL_strlcpy(description,row->path,sizeof description);
        if (i==s->selected) rounded(v,result,6,tint(v,THEME_SELECTION));
        clip_to(v,(Rect){header.x,result.y,header.w,result.h});
        ui_label(v,header.x,result,description,text);
        // Clear the clip so the next row's highlight is not cut off.
        SDL_SetRenderClipRect(v->renderer,NULL);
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
    Rect content=pane_content(box);
    int cols=SDL_max(2,content.w/v->cell);
    terminal_size(t,cols,visible_rows(v,box));
    VTermPos caret;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt),&caret);
    for (int r=0;r<t->rows;r++) {
        int y=content.y+r*v->height;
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
                label(v,content.x+first*v->cell,y,run,used,color);
                used=0;
            }
            if (c==cols) break;
            int x=content.x+c*v->cell;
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
        fill(v,(Rect){content.x,content.y,content.w,v->height},tint(v,THEME_BASE));
        label(v,content.x,content.y,"Exited. Enter to restart",24,tint(v,THEME_ROSE));
    }
}

static float image_scale(const ImageView *image, Rect content) {
    if (image->scale>0) return image->scale;
    float horizontal=(float)content.w/image->texture->w;
    float vertical=(float)content.h/image->texture->h;
    return SDL_min(1.0f,SDL_min(horizontal,vertical));
}

void zoom_image(ImageView *image, Rect box, Command cmd) {
    if (cmd==ZOOM_RESET) {
        image->scale=image->pan_x=image->pan_y=0;
        return;
    }
    Rect content=pane_content(box);
    if (content.w<=0 || content.h<=0) return;
    float previous=image_scale(image,content);
    float step=cmd==ZOOM_IN ? 1.25f : 0.8f;
    float minimum=SDL_min(previous,1.0f/64);
    image->scale=SDL_clamp(previous*step,minimum,16.0f);
    image->pan_x*=image->scale/previous;
    image->pan_y*=image->scale/previous;
}

static void draw_image(View *v, ImageView *image, Rect box) {
    Rect content=pane_content(box);
    if (content.w<=0 || content.h<=0) return;
    float scale=image_scale(image,content);
    float w=image->texture->w*scale, h=image->texture->h*scale;
    float limit_x=SDL_max(0.0f,(w-content.w)*0.5f);
    float limit_y=SDL_max(0.0f,(h-content.h)*0.5f);
    image->pan_x=SDL_clamp(image->pan_x,-limit_x,limit_x);
    image->pan_y=SDL_clamp(image->pan_y,-limit_y,limit_y);
    SDL_FRect dst={content.x+(content.w-w)*0.5f-image->pan_x,
                   content.y+(content.h-h)*0.5f-image->pan_y,w,h};
    clip_to(v,content);
    SDL_RenderTexture(v->renderer,image->texture,NULL,&dst);
    SDL_SetRenderClipRect(v->renderer,NULL);
}

static void draw_tool(View *v,Panel *p,Rect box,bool active) {
    Rect frame=pane_frame(box);
    Rect content=pane_content(box);
    clip_to(v,inset(frame,4));
    int x=content.x, y=content.y;
    int rows=visible_rows(v,box);
    if (p->kind==PANEL_EXPLORER) {
        Explorer *dir=&p->explorer;
        if (*dir->filter || (active && v->file_action==ENTRY_FILTER)) {
            char status[340];
            const char *query=active && v->file_action==ENTRY_FILTER ? v->entry_name : dir->filter;
            SDL_snprintf(status,sizeof status,"%d/%d   %s",dir->count,dir->total,query);
            ui_label(v,x,(Rect){x,y,content.w,v->height},status,tint(v,THEME_ROSE));
            rows=SDL_max(0,rows-1);
            y+=v->height;
        }
        if (dir->selected<dir->top) dir->top=dir->selected;
        if (rows && dir->selected>=dir->top+rows) dir->top=dir->selected-rows+1;
        if (!dir->count) ui_label(v,x,(Rect){x,y,content.w,v->height},dir->total ? "No matches" : "Empty directory",tint(v,THEME_SUBTLE));
        for (int i=dir->top;i<dir->count && i<dir->top+rows;i++,y+=v->height) {
            Entry item=visible_entry(dir,i);
            if (i==dir->selected)
                rounded(v,(Rect){frame.x+5,y-2,frame.w-10,v->height},5,
                        tint(v,active ? THEME_SELECTION : THEME_OVERLAY));
            char text[1024];
            SDL_snprintf(text,sizeof text,"%s%s",item.name,item.directory ? "/" : "");
            label(v,x,y,text,strlen(text),item.directory ? tint(v,THEME_FOAM) : tint(v,THEME_TEXT));
        }
    } else {
        draw_terminal(v,p->terminal,box,active);
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

int tab_at(const View *v, float x, float y) {
    for (int i=0;i<v->workspace->count;i++) {
        Rect tab=v->tabs[i];
        if (x>=tab.x && x<tab.x+tab.w && y>=tab.y && y<tab.y+tab.h) return i;
    }
    return -1;
}

static const char *panel_name(Panel *panel) {
    if (panel->kind==PANEL_TERMINAL) return "Terminal";
    if (panel->kind==PANEL_EXPLORER) return "Explorer";
    const char *name=panel->path ? panel->path : "Untitled";
    for (const char *p=name;*p;p++)
        if (*p=='/' || *p=='\\') name=p+1;
    return name;
}

static void draw_tabs(View *v, int w) {
    Workspace *ws=v->workspace;
    TTF_Font *font=ui_font(v);
    int left=MARGIN+PANE_GAP;
    int available=w-2*left-(ws->count-1)*TAB_GAP;
    int min_width=SDL_min(78,available/ws->count);
    int extra=available-ws->count*min_width;
    int preferred[MAX_TABS], total=0;
    const char *names[MAX_TABS];
    bool dirty[MAX_TABS]={0};
    for (int i=0;i<ws->count;i++) {
        Page *page=&ws->pages[i];
        for (int j=0;j<page->layout.count;j++)
            if (page->panels[j].kind==PANEL_EDITOR && page->panels[j].editor.doc.dirty) dirty[i]=true;
        names[i]=panel_name(&page->panels[page->layout.focus]);
        preferred[i]=SDL_clamp(text_width(font,names[i])+42+(dirty[i] ? 10 : 0),78,192)-min_width;
        total+=preferred[i];
    }
    int x=left;
    for (int i=0;i<ws->count;i++) {
        int width=min_width+(total>extra ? preferred[i]*extra/total : preferred[i]);
        Rect tab={x,6,width,v->bar-10};
        v->tabs[i]=tab;
        x+=width+TAB_GAP;
        bool active=i==ws->active;
        if (active) card(v,tab,tint(v,THEME_OVERLAY),border_color(v));
        char number[4];
        SDL_snprintf(number,sizeof number,"%d",i+1);
        int number_width=text_width(font,number);
        int padding=SDL_min(10,tab.w/5);
        int right=tab.x+tab.w-padding-(dirty[i] ? 10 : 0);
        int start=tab.x+padding+number_width+9;
        const char *name=names[i];
        int limit=right-start;
        bool compact=limit<text_width(font,"M")*3;
        int number_x=compact ? tab.x+(tab.w-number_width-(dirty[i] ? 8 : 0))/2 : tab.x+padding;
        ui_label(v,number_x,tab,number,tint(v,active ? THEME_ROSE : THEME_SUBTLE));
        if (!compact) {
            size_t length=strlen(name), shown=0;
            unsigned color=tint(v,active ? THEME_TEXT : THEME_SUBTLE);
            int y=tab.y+(tab.h-TTF_GetFontHeight(font))/2;
            if (text_width(font,name)<=limit) {
                text_at(v,font,start,y,name,length,color);
            } else {
                const char *ellipsis="…";
                int ellipsis_width=text_width(font,ellipsis);
                int measured=0;
                TTF_MeasureString(font,name,length,limit-ellipsis_width,&measured,&shown);
                text_at(v,font,start,y,name,shown,color);
                ui_label(v,start+measured,tab,ellipsis,color);
            }
        }
        if (dirty[i]) rounded(v,(Rect){tab.x+tab.w-padding-5,tab.y+(tab.h-5)/2,5,5},2,tint(v,THEME_ROSE));
    }
}

static void draw_status(View *v, Panel *panel, int w, int h) {
    const char *modes[]={"Normal","Insert","Visual","Visual Line"};
    Modal *m=&v->modal;
    const char *mode=panel->kind==PANEL_EDITOR ? modes[m->mode] : panel_name(panel);
    if (panel->kind==PANEL_IMAGE) mode="Image";
    if (m->seeking) mode=m->seeking==REPLACE_CHAR ? "Replace Char" : "Character";
    if (v->moving) mode="Move";
    ThemeRole role=panel->kind!=PANEL_EDITOR || v->moving || m->seeking ? THEME_ROSE :
                   m->mode==INSERT ? THEME_FOAM : m->mode==NORMAL ? THEME_IRIS : THEME_GOLD;
    unsigned accent=tint(v,role), surface=tint(v,THEME_SURFACE);
    TTF_Font *font=ui_font(v);
    int height=SDL_min(v->bar-8,TTF_GetFontHeight(font)+8);
    Rect chip={MARGIN+PANE_GAP,h-v->bar+(v->bar-height)/2,text_width(font,mode)+18,height};
    rounded(v,chip,6,mix(surface,accent,16));
    ui_label(v,chip.x+9,chip,mode,accent);
    char count[16]="", pending[80];
    if (m->count) SDL_snprintf(count,sizeof count,"%u",m->count);
    const char *op=m->pending==YANK ? "Yank" : m->pending==DELETE_OP ? "Delete" :
                   m->pending==CHANGE_OP ? "Change" : "";
    SDL_snprintf(pending,sizeof pending,"%s%s%s%s%s",v->sequence,*v->sequence && *op ? "  " : "",
                 op,m->count && (*v->sequence || *op) ? "  " : "",count);
    if (panel->kind==PANEL_IMAGE && !*pending) {
        ImageView *image=&panel->image;
        SDL_snprintf(pending,sizeof pending,"%d × %d",image->texture->w,image->texture->h);
        size_t len=strlen(pending);
        if (image->scale>0) SDL_snprintf(pending+len,sizeof pending-len,"   %.0f%%",100*image->scale);
        else SDL_strlcat(pending,"   Fit",sizeof pending);
    }
    int left=chip.x+chip.w+12;
    unsigned subtle=tint(v,THEME_SUBTLE);
    ui_label(v,left,chip,pending,subtle);
    if (panel->path) {
        int start=left+text_width(font,pending)+PAD;
        int right=w-MARGIN-PANE_GAP;
        if (start>=right) return;
        int path_x=right-text_width(font,panel->path);
        clip_to(v,(Rect){start,chip.y,right-start,chip.h});
        ui_label(v,path_x,chip,panel->path,subtle);
        SDL_SetRenderClipRect(v->renderer,NULL);
    }
}

static void wrapped_text(View *v,int x,int y,int width,const char *text,unsigned color) {
    if (!*text) return;
    SDL_Surface *s=TTF_RenderText_Blended_Wrapped(ui_font(v),text,0,rgb(color),width);
    if (!s) return;
    SDL_Texture *texture=SDL_CreateTextureFromSurface(v->renderer,s);
    SDL_FRect dst={x,y,s->w,s->h};
    if (texture) SDL_RenderTexture(v->renderer,texture,NULL,&dst);
    SDL_DestroyTexture(texture);
    SDL_DestroySurface(s);
}

static void draw_notice(View *v,int w,int h) {
    int pad=PAD+4, limit=SDL_min(w-4*MARGIN,520)-2*pad;
    int text_w=0, text_h=0;
    TTF_GetStringSizeWrapped(ui_font(v),v->notice,0,limit,&text_w,&text_h);
    Rect box={w-text_w-2*pad-2*MARGIN,h-v->bar-text_h-2*pad-MARGIN,text_w+2*pad,text_h+2*pad};
    unsigned surface=tint(v,THEME_SURFACE);
    card(v,box,surface,mix(surface,tint(v,THEME_LOVE),55));
    wrapped_text(v,box.x+pad,box.y+pad,limit,v->notice,tint(v,THEME_TEXT));
}

static void draw_dialog(View *v,int w,int h) {
    Dialog *d=&v->dialog;
    TTF_Font *font=ui_font(v);
    int line=TTF_GetFontHeight(font), pad=2*PAD, button=line+12;
    int width=SDL_min(w-4*MARGIN,460), inner=width-2*pad;
    int detail_w=0, detail_h=0;
    if (*d->detail) TTF_GetStringSizeWrapped(font,d->detail,0,inner,&detail_w,&detail_h);
    int height=3*pad+line+PAD+detail_h+button;
    Rect box={(w-width)/2,SDL_max(MARGIN,(h-height)/2),width,height};

    SDL_Color shade=rgb(tint(v,THEME_BASE));
    SDL_FRect screen={0,0,w,h};
    SDL_SetRenderDrawBlendMode(v->renderer,SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(v->renderer,shade.r,shade.g,shade.b,160);
    SDL_RenderFillRect(v->renderer,&screen);
    SDL_SetRenderDrawBlendMode(v->renderer,SDL_BLENDMODE_NONE);

    card(v,box,tint(v,THEME_SURFACE),border_color(v));
    ui_label(v,box.x+pad,(Rect){box.x+pad,box.y+pad,inner,line},d->heading,tint(v,THEME_ROSE));
    wrapped_text(v,box.x+pad,box.y+pad+line+PAD,inner,d->detail,tint(v,THEME_TEXT));

    int right=box.x+width-pad, y=box.y+height-pad-button;
    for (int i=d->count-1;i>=0;i--) {
        const char *name=d->buttons[i];
        int button_width=text_width(font,name)+24;
        Rect r={right-button_width,y,button_width,button};
        bool on=i==d->selected;
        unsigned color=tint(v,on ? THEME_TEXT : THEME_SUBTLE);
        d->boxes[i]=r;
        right=r.x-PAD;
        rounded(v,r,6,tint(v,on ? THEME_SELECTION : THEME_OVERLAY));
        ui_label(v,r.x+12,r,name,color);
        // Underline the shortcut letter.
        char first[2]={name[0],0};
        fill(v,(Rect){r.x+12,r.y+(r.h+line)/2-1,text_width(font,first),1},color);
    }
}

int entry_at(const View *v,float x,float y) {
    const Page *current=&v->workspace->pages[v->workspace->active];
    const Panel *item=&current->panels[current->layout.focus];
    if (item->kind!=PANEL_EXPLORER) return -1;
    const Explorer *dir=&item->explorer;
    Rect content=pane_content(current->layout.boxes[current->layout.focus]);
    if (x<content.x || x>=content.x+content.w || y<content.y || y>=content.y+content.h) return -1;
    int row=((int)y-content.y)/v->height-(*dir->filter ? 1 : 0);
    int index=dir->top+row;
    return row>=0 && index<dir->count ? index : -1;
}
void draw(View *v) {
    int w,h;
    if (!SDL_GetCurrentRenderOutputSize(v->renderer,&w,&h) || w<100 || h<100) return;
    Workspace *ws=v->workspace;
    Page *current=&ws->pages[ws->active];
    Tab *t=&current->layout;
    layout(t,(Rect){MARGIN,v->bar+2,w-2*MARGIN,SDL_max(1,h-2*v->bar-4)});
    fill(v,(Rect){0,0,w,h},tint(v,THEME_BASE));
    draw_tabs(v,w);
    for (int i=0;i<t->count;i++) {
        Panel *item=&current->panels[i];
        Rect box=t->boxes[i];
        Rect frame=pane_frame(box);
        if (frame.w<1 || frame.h<1) continue;
        unsigned border=border_color(v);
        if (v->moving && v->drop==i+1) border=tint(v,THEME_ROSE);
        else if (i==t->focus && t->count>1) border=mix(border,tint(v,THEME_IRIS),28);
        card(v,frame,tint(v,THEME_BASE),border);
        if (item->kind==PANEL_EDITOR) draw_pane(v,item,box,i==t->focus);
        else if (item->kind==PANEL_IMAGE) draw_image(v,&item->image,box);
        else draw_tool(v,item,box,i==t->focus);
    }
    if (v->dragging>0 && v->dragging<t->count) {
        Rect divider=t->branches[v->dragging-1].divider;
        fill(v,divider,tint(v,THEME_ROSE));
    }
    if (v->file_action) {
        static const char *captions[]={
            [ENTRY_FILE_IDLE]="",[ENTRY_FILE_CREATE]="New file",[ENTRY_FOLDER_CREATE]="New folder",
            [ENTRY_FILE_RENAME]="Rename to",[ENTRY_FILE_DELETE]="",[ENTRY_FILTER]="Filter",
            [ENTRY_OPEN]="Open",[ENTRY_SAVE]="Save as"
        };
        const char *caption=captions[v->file_action];
        Rect row={PAD,h-v->bar,w-2*PAD,v->bar};
        ui_label(v,row.x,row,caption,tint(v,THEME_ROSE));
        int left=row.x+text_width(ui_font(v),caption)+PAD;
        int right=w-PAD-2;
        int width=text_width(v->font,v->entry_name);
        clip_to(v,(Rect){left,row.y,SDL_max(1,right-left+2),row.h});
        int x=SDL_min(left,right-width), y=row.y+(row.h-TTF_GetFontHeight(v->font))/2;
        label(v,x,y,v->entry_name,strlen(v->entry_name),tint(v,THEME_TEXT));
        fill(v,(Rect){x+width,y,2,TTF_GetFontHeight(v->font)},tint(v,THEME_ROSE));
        SDL_SetRenderClipRect(v->renderer,NULL);
    } else draw_status(v,&current->panels[t->focus],w,h);
    if (v->shell.editing || v->shell.visible) prompt(v,w,h);
    if (v->search.mode) draw_search(v,w,h);
    if (v->dialog.count) draw_dialog(v,w,h);
    else if (*v->notice) draw_notice(v,w,h);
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
            Rect content=pane_content(t->boxes[t->focus]);
            int row=SDL_clamp(((int)y-content.y)/v->height,0,term->rows-1);
            int col=SDL_clamp(((int)x-content.x)/v->cell,0,term->cols-1);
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
        Rect content=pane_content(r);
        int row=((int)y-content.y)/v->height;
        while (row-->0 && pos<d->length) pos = next_char(d,line_end(d,pos));
        int col=((int)x-content.x+v->cell/2)/v->cell;
        p->cursor = at_column(d,pos,p->left+SDL_max(col,0));
    }
}
