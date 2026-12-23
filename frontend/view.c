#include "view.h"
#include <string.h>

enum { PAD=14, PANE_PAD=14, MARGIN=4, RADIUS=10 };

static Rect inset(Rect box, int padding) {
    return (Rect){box.x+padding,box.y+padding,box.w-2*padding,box.h-2*padding};
}

// A lone pane is already named by its tab, so only split panes need a title.
static int heading_height(const View *v, Rect box) {
    const Page *page=&v->workspace->pages[v->workspace->active];
    return page->layout.count>1 && box.h>=v->bar+2*PANE_PAD+v->height ? v->bar-8 : 0;
}

static Rect pane_content(const View *v, Rect box) {
    int heading=heading_height(v,box);
    box.y+=heading;
    box.h-=heading;
    return inset(box,PANE_PAD);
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
    if (!v->text && !(v->text=text_cache_create())) {
        TTF_CloseFont(font);
        return SDL_OutOfMemory();
    }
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
    // What was rendered in the old fonts is no use now.
    text_cache_clear(v->text);
    v->ui_font=ui;
    v->font=font;
    v->size=size;
    v->cell=cell;
    v->height=TTF_GetFontLineSkip(font)+4;
    v->bar=SDL_max(32,SDL_max(height,TTF_GetFontHeight(font))+10);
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

// Shapes made of many small rectangles, such as rounded corners and fading lines, are collected
// and drawn in one call, rather than one call for every rectangle.
static struct { SDL_Vertex *vertices; int *indices; int count, capacity; } shapes;

static void shape(float x, float y, float w, float h, SDL_FColor color) {
    if (w<=0 || h<=0) return;
    if (shapes.count==shapes.capacity) {
        int capacity=shapes.capacity ? 2*shapes.capacity : 128;
        SDL_Vertex *vertices=SDL_realloc(shapes.vertices,(size_t)capacity*4*sizeof *vertices);
        if (vertices) shapes.vertices=vertices;
        int *indices=SDL_realloc(shapes.indices,(size_t)capacity*6*sizeof *indices);
        if (indices) shapes.indices=indices;
        if (!vertices || !indices) return;
        shapes.capacity=capacity;
    }
    SDL_Vertex *v=&shapes.vertices[4*shapes.count];
    v[0]=(SDL_Vertex){{x,y},color,{0,0}};
    v[1]=(SDL_Vertex){{x+w,y},color,{0,0}};
    v[2]=(SDL_Vertex){{x+w,y+h},color,{0,0}};
    v[3]=(SDL_Vertex){{x,y+h},color,{0,0}};
    int *i=&shapes.indices[6*shapes.count], first=4*shapes.count;
    i[0]=first; i[1]=first+1; i[2]=first+2;
    i[3]=first; i[4]=first+2; i[5]=first+3;
    shapes.count++;
}

static SDL_FColor shade(unsigned color, Uint8 alpha) {
    SDL_Color c={color>>16, color>>8, color, alpha};
    return (SDL_FColor){c.r/255.0f,c.g/255.0f,c.b/255.0f,c.a/255.0f};
}

static void draw_shapes(View *v) {
    if (!shapes.count) return;
    SDL_SetRenderDrawBlendMode(v->renderer,SDL_BLENDMODE_BLEND);
    SDL_RenderGeometry(v->renderer,NULL,shapes.vertices,4*shapes.count,shapes.indices,6*shapes.count);
    SDL_SetRenderDrawBlendMode(v->renderer,SDL_BLENDMODE_NONE);
    shapes.count=0;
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
    SDL_FColor solid=shade(color,255);
    shape(box.x,box.y+radius,box.w,box.h-2*radius,solid);
    // Blend the pixel at each end of a corner row, so curves look smooth.
    for (int y=0;y<radius;y++) {
        float dy=radius-y-0.5f;
        float edge=radius-SDL_sqrtf(radius*radius-dy*dy);
        int whole=(int)edge+1;
        SDL_FColor soft=shade(color,(Uint8)(255*(whole-edge)));
        int rows[]={box.y+y,box.y+box.h-y-1};
        for (int i=0;i<2;i++) {
            shape(box.x+whole,rows[i],box.w-2*whole,1,solid);
            shape(box.x+whole-1,rows[i],1,1,soft);
            shape(box.x+box.w-whole,rows[i],1,1,soft);
        }
    }
    draw_shapes(v);
}

// The whole interface is the base color with a little purple mixed in.
static unsigned veil(const View *v, int amount) {
    return mix(tint(v,THEME_BASE),tint(v,THEME_IRIS),amount);
}

// A thin line that fades out towards both ends.
static void soft_line(View *v, Rect line) {
    bool tall=line.h>line.w;
    int length=tall ? line.h : line.w, fade=SDL_min(length/3,90);
    if (length<=0) return;
    for (int i=0;i<fade;i++) {
        SDL_FColor color=shade(veil(v,11*i/fade),255);
        if (tall) {
            shape(line.x,line.y+i,1,1,color);
            shape(line.x,line.y+length-1-i,1,1,color);
        } else {
            shape(line.x+i,line.y,1,1,color);
            shape(line.x+length-1-i,line.y,1,1,color);
        }
    }
    SDL_FColor middle=shade(veil(v,11),255);
    if (tall) shape(line.x,line.y+fade,1,length-2*fade,middle);
    else shape(line.x+fade,line.y,length-2*fade,1,middle);
    draw_shapes(v);
}

static void card(View *v, Rect box, unsigned background, unsigned border) {
    // A short offset shadow separates floating surfaces from the text beneath.
    rounded(v,(Rect){box.x+1,box.y+3,box.w,box.h},RADIUS,mix(tint(v,THEME_BASE),0,35));
    rounded(v,box,RADIUS,border);
    rounded(v,inset(box,1),RADIUS-1,background);
}

static void clip_to(View *v, Rect box) {
    SDL_Rect clip={box.x,box.y,SDL_max(0,box.w),SDL_max(0,box.h)};
    SDL_SetRenderClipRect(v->renderer,&clip);
}

// Text comes from the cache: the monospaced font a glyph at a time, other fonts a string at a time.
static void text_at(View *v, TTF_Font *font, int x, int y, const char *text, size_t n, unsigned color) {
    if (!n) return;
    if (font==v->font) text_cache_glyphs(v->text,v->renderer,font,x,y,text,n,rgb(color));
    else text_cache_string(v->text,v->renderer,font,x,y,text,n,-1,rgb(color));
}

static void label(View *v, int x, int y, const char *text, size_t n, unsigned color) {
    text_at(v,v->font,x,y,text,n,color);
}

static TTF_Font *ui_font(View *v) {
    return v->ui_font ? v->ui_font : v->font;
}

// Widths come from the text cache, which keeps them as long as the strings are in use.
static int span_width(View *v, TTF_Font *font, const char *text, size_t n) {
    return text_cache_width(v->text,font,text,n);
}

static int text_width(View *v, TTF_Font *font, const char *text) {
    return span_width(v,font,text,strlen(text));
}

static void ui_label(View *v, int x, Rect row, const char *text, unsigned color) {
    TTF_Font *font=ui_font(v);
    text_at(v,font,x,row.y+(row.h-TTF_GetFontHeight(font))/2,text,strlen(text),color);
}

static unsigned border_color(View *v) {
    return veil(v,22);
}

int visible_rows(View *v, Rect box) {
    return SDL_max(1,pane_content(v,box).h/v->height);
}

// Highlighting follows the rules from ge.syntax. Comments and strings can span lines,
// so the state carries from one line to the next.
typedef struct {
    const Keymap *keys;
    const Syntax *syntax;
    int state;          /* 0 code, 1 inside a block comment, 2 inside a string, 3 inside a long string */
    char quote;
    const char *close;  /* what ends the long string */
    bool declare;       /* the next name is being declared, as after "fn" */
    bool tag, tag_name; /* inside an HTML <tag>; its name comes next */
    int depth;          /* CSS { } nesting */
} Lexer;

const Syntax *syntax_for(const Keymap *keys, const char *path) {
    const char *dot=path ? strrchr(path,'.') : NULL;
    if (!keys || !dot || strpbrk(dot,"/\\")) return NULL;
    for (int i=0;i<keys->syntax_count;i++)
        for (int j=0;j<keys->syntaxes[i].extension_count;j++)
            if (!SDL_strcasecmp(dot+1,keys->syntaxes[i].extensions[j])) return &keys->syntaxes[i];
    return NULL;
}

const char *syntax_name(const Keymap *keys, const char *path) {
    const Syntax *s=syntax_for(keys,path);
    return s ? s->name : NULL;
}

static bool word_char(unsigned char c) { return SDL_isalnum(c) || c=='_' || c>=128; }

// A language can let names hold more characters, though a name never starts with a dash.
static bool name_char(const Syntax *s, unsigned char c, bool first) {
    return word_char(c) || (c && strchr(s->word_chars,c) && !(first && c=='-'));
}

static bool starts(const char *bytes, size_t at, size_t end, const char *text) {
    size_t n=strlen(text);
    return n && end-at>=n && !memcmp(bytes+at,text,n);
}

// Where text next starts, at or after at; end when it does not before end.
static size_t find_in_line(const char *b, size_t at, size_t end, const char *text) {
    size_t n=strlen(text);
    while (n && at<end && end-at>=n) {
        const char *hit=memchr(b+at,text[0],end-at-n+1);
        if (!hit) break;
        at=(size_t)(hit-b);
        if (!memcmp(hit,text,n)) return at;
        at++;
    }
    return end;
}

static size_t skip_blanks(const char *b, size_t at, size_t end) {
    while (at<end && (b[at]==' ' || b[at]=='\t')) at++;
    return at;
}

// Read one token at *pos, no further than end, and return its color.
static ThemeRole lex(Lexer *lx, const char *b, size_t *pos, size_t end) {
    const Syntax *s=lx->syntax;
    size_t at=*pos;
    if (lx->state==1) {
        at=find_in_line(b,at,end,s->block_close);
        if (at<end) { at+=strlen(s->block_close); lx->state=0; }
        *pos=at;
        return THEME_SUBTLE;
    }
    if (lx->state==2) {
        if (s->escape && b[at]==s->escape) {
            at=SDL_min(at+2,end);
            if (b[at-1]=='x') for (int i=0;i<2 && at<end && SDL_isxdigit((unsigned char)b[at]);i++) at++;
            *pos=at;
            return THEME_LOVE;
        }
        while (at<end && b[at]!=lx->quote && !(s->escape && b[at]==s->escape)) at++;
        if (at<end && b[at]==lx->quote) { at++; lx->state=0; }
        *pos=at;
        return THEME_GOLD;
    }
    if (lx->state==3) {
        at=find_in_line(b,at,end,lx->close);
        if (at<end) { at+=strlen(lx->close); lx->state=0; }
        *pos=at;
        return THEME_GOLD;
    }
    unsigned char ch=(unsigned char)b[at];
    // Block comments first, so Lua's --[[ is not taken for a -- line comment.
    if (starts(b,at,end,s->block_open)) {
        lx->state=1;
        *pos=at+strlen(s->block_open);
        return *pos<end ? lex(lx,b,pos,end) : THEME_SUBTLE;
    }
    if (starts(b,at,end,s->line_comment)) { *pos=end; return THEME_SUBTLE; }
    for (int i=0;i<s->long_count;i++) {
        if (!starts(b,at,end,s->long_open[i])) continue;
        lx->state=3;
        lx->close=s->long_close[i];
        *pos=at+strlen(s->long_open[i]);
        return *pos<end ? lex(lx,b,pos,end) : THEME_GOLD;
    }
    // HTML: tags hold a name, attributes and quoted values; text between tags stays plain.
    if (s->markup) {
        if (lx->tag) {
            if (ch=='>' || starts(b,at,end,"/>")) {
                lx->tag=lx->tag_name=false;
                *pos=at+(ch=='>' ? 1 : 2);
                return THEME_SUBTLE;
            }
            if (ch && strchr(s->quotes,ch)) {
                lx->state=2;
                lx->quote=(char)ch;
                *pos=at+1;
                return THEME_GOLD;
            }
            if (name_char(s,ch,true)) {
                while (at<end && (name_char(s,(unsigned char)b[at],false) || b[at]==':')) at++;
                *pos=at;
                bool named=lx->tag_name;
                lx->tag_name=false;
                return named ? THEME_FOAM : THEME_IRIS;
            }
            *pos=at+1;
            return ch=='=' ? THEME_LOVE : THEME_TEXT;
        }
        if (ch=='<' && at+1<end && (SDL_isalpha((unsigned char)b[at+1]) || b[at+1]=='/' || b[at+1]=='!')) {
            lx->tag=lx->tag_name=true;
            *pos=at+(b[at+1]=='/' || b[at+1]=='!' ? 2 : 1);
            return THEME_SUBTLE;
        }
        if (ch=='&') {
            size_t stop=at+1;
            while (stop<end && stop-at<12 && (SDL_isalnum((unsigned char)b[stop]) || b[stop]=='#')) stop++;
            if (stop<end && b[stop]==';') { *pos=stop+1; return THEME_LOVE; }
        }
        while (++at<end && b[at]!='<' && b[at]!='&' && !starts(b,at,end,s->block_open)) {}
        *pos=at;
        return THEME_TEXT;
    }
    if (ch && strchr(s->quotes,ch)) {
        lx->state=2;
        lx->quote=(char)ch;
        *pos=at+1;
        return THEME_GOLD;
    }
    if (ch && strchr(s->directive,ch) && at+1<end && name_char(s,(unsigned char)b[at+1],false)) {
        do at++; while (at<end && name_char(s,(unsigned char)b[at],false));
        *pos=at;
        return THEME_IRIS;
    }
    // A dash starts a name when a letter or second dash follows, as in -webkit- or --accent.
    bool dashed=ch=='-' && strchr(s->word_chars,'-') && at+1<end &&
                (b[at+1]=='-' || SDL_isalpha((unsigned char)b[at+1]));
    if (name_char(s,ch,true) || dashed) {
        bool declared=lx->declare;
        lx->declare=false;
        if (SDL_isdigit(ch)) {
            while (at<end && (word_char((unsigned char)b[at]) || b[at]=='.')) at++;
            *pos=at;
            return THEME_ROSE;
        }
        size_t start=at;
        if (dashed) at++;
        while (at<end && name_char(s,(unsigned char)b[at],false)) at++;
        *pos=at;
        size_t n=at-start;
        const Word *words=lx->keys->words+s->first;
        unsigned char lead=(unsigned char)b[start];
        for (int i=s->letters[lead];i<s->letters[lead+1];i++) {
            const Word *w=&words[i];
            if (w->length!=n || memcmp(w->text,b+start,n)) continue;
            static const ThemeRole roles[]={THEME_IRIS,THEME_IRIS,THEME_ROSE,THEME_FOAM,THEME_IRIS};
            lx->declare=w->kind==WORD_DECLARE;
            return roles[w->kind];
        }
        if (declared) return THEME_ROSE;
        size_t next=skip_blanks(b,at,end);
        // CSS: inside a rule, a name before a colon is a property.
        if (s->properties && lx->depth>0 && next<end && b[next]==':') return THEME_FOAM;
        return next<end && b[next]=='(' ? THEME_ROSE : THEME_TEXT;
    }
    *pos=at+1;
    if (ch!=' ' && ch!='\t') lx->declare=false;
    if (ch=='{') lx->depth++;
    if (ch=='}' && lx->depth>0) lx->depth--;
    return strchr("+-*/%=<>!&|^?:~",ch) ? THEME_LOVE : THEME_TEXT;
}

// Comments and strings can run on from far above the screen, so the highlighting state at the
// first line shown depends on the whole file before it. Panes keep that state, and the line
// number, at every CHECKPOINT_LINES-th line they have passed, so drawing starts from the nearest
// one instead of the top of the file. An edit drops the checkpoints after the first byte it touched.
enum { CHECKPOINT_LINES=64 };
typedef struct { size_t offset; int line; Lexer lexer; } Checkpoint;
struct Highlight {
    const Syntax *syntax;  /* the rules the checkpoints were made with */
    unsigned serial;       /* and which loading of init.lua they came from */
    Checkpoint *points;    /* in order down the file */
    int count, capacity;
};

void forget_highlight(Panel *p) {
    if (!p->highlight) return;
    SDL_free(p->highlight->points);
    SDL_free(p->highlight);
    p->highlight=NULL;
}

static void add_checkpoint(Highlight *h, size_t offset, int line, const Lexer *lx) {
    if (h->count==h->capacity) {
        int capacity=h->capacity ? 2*h->capacity : 64;
        Checkpoint *grown=SDL_realloc(h->points,(size_t)capacity*sizeof *grown);
        if (!grown) return;
        h->points=grown;
        h->capacity=capacity;
    }
    h->points[h->count++]=(Checkpoint){offset,line,*lx};
}

// Bring the lexer up to the line starting at to, such as the first line on screen,
// and return that line's 0-based number.
static int catch_up(View *v, Panel *panel, Lexer *lx, size_t to) {
    Document *d=&panel->editor.doc;
    Highlight *h=panel->highlight;
    if (!h) h=panel->highlight=SDL_calloc(1,sizeof *h);
    size_t at=0;
    int line=0;
    if (h) {
        if (h->syntax!=lx->syntax || h->serial!=v->config_serial) {
            h->count=0;
            h->syntax=lx->syntax;
            h->serial=v->config_serial;
        }
        // A checkpoint stays true while every byte before it does.
        while (h->count && h->points[h->count-1].offset>d->edited_from) h->count--;
        d->edited_from=SIZE_MAX;
        int low=0, high=h->count;
        while (low<high) {
            int middle=(low+high)/2;
            if (h->points[middle].offset<=to) low=middle+1;
            else high=middle;
        }
        if (low) {
            const Checkpoint *from=&h->points[low-1];
            at=from->offset;
            line=from->line;
            *lx=from->lexer;
        }
    }
    while (at<to) {
        if (lx->syntax) {
            size_t end=line_end(d,at);
            while (at<end) lex(lx,d->bytes,&at,end);
            if (end>=d->length) break;
            at=next_char(d,end);
        } else {
            // Without highlighting only the lines are counted, which memchr does fastest.
            const char *newline=memchr(d->bytes+at,'\n',d->length-at);
            if (!newline) break;
            at=(size_t)(newline-d->bytes)+1;
        }
        line++;
        if (h && line%CHECKPOINT_LINES==0 && (!h->count || h->points[h->count-1].offset<at))
            add_checkpoint(h,at,line,lx);
    }
    return line;
}

// A wavy line under part of a row: short dashes that step up and down.
static void squiggle(View *v, int x, int y, int width, unsigned color) {
    SDL_FColor ink=shade(color,255);
    for (int i=0; i<width; i+=2) shape(x+i,y+(i/2)%2,SDL_min(2,width-i),1,ink);
    draw_shapes(v);
}

// Underline what a language server found on one line: errors in red, warnings in gold.
static void draw_diagnostics(View *v, const Panel *panel, int line, size_t start, size_t end,
                             int x, int y, size_t left, size_t cols) {
    const FileDiagnostics *f=panel->diagnostics;
    const Document *d=&panel->editor.doc;
    for (int i=0; f && i<f->count; i++) {
        const Diagnostic *item=&f->items[i];
        if (item->severity>2 || line<item->line || line>item->end_line) continue;
        size_t from=line==item->line ? SDL_min(start+(size_t)item->col,end) : start;
        size_t to=line==item->end_line ? SDL_min(start+(size_t)item->end_col,end) : end;
        size_t a=column(d,from), b=to>from ? column(d,to) : a+1;
        a=SDL_max(a,left);
        b=SDL_min(b,left+cols);
        if (b<=a) continue;
        squiggle(v,x+(int)(a-left)*v->cell,y+v->height-4,(int)(b-a)*v->cell,
                 tint(v,item->severity==1 ? THEME_LOVE : THEME_GOLD));
    }
}

static void draw_pane(View *v, Panel *panel, Rect box, bool active) {
    Editor *e=&panel->editor;
    Pane *p=focused(e);
    Lexer lx={.keys=v->keys,.syntax=v->theme.syntax ? syntax_for(v->keys,panel->path) : NULL};
    bool highlight=lx.syntax!=NULL;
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
    Rect content=pane_content(v,box);
    // Whole rows rarely fill the pane exactly, so draw one more row into the leftover
    // space and the bottom padding, cut off just inside the border. The cursor still
    // scrolls by whole rows, so it never sits on this partial row.
    int bottom=box.y+box.h-MARGIN;
    clip_to(v,(Rect){box.x,content.y-2,box.w,bottom-(content.y-2)});
    size_t cols=SDL_max(1,content.w/v->cell);
    reveal_cursor(d,p,rows,cols,v->keys ? v->keys->scroll_margin : 0);
    int drawn=rows+(content.y+rows*v->height<bottom);
    size_t col = column(d,p->cursor);
    size_t line = line_start(d,p->cursor);
    size_t start = p->top;
    // Lines are counted from 0, as language servers do.
    int number=catch_up(v,panel,&lx,start);
    for (int row=0; row<drawn; row++, number++) {
        int y=content.y+row*v->height;
        int x=content.x;
        size_t end = line_end(d,start);
        if (active && start == line)
            rounded(v,(Rect){x-8,y-2,content.w+16,v->height},6,veil(v,5));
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
            v->caret_x=caret;
            v->caret_y=y;
            v->caret_line=number;
            // A thin bar while typing; a full block otherwise, with its character redrawn on top.
            if (v->modal.mode==INSERT) fill(v,(Rect){caret,y,2,v->height-4},tint(v,THEME_FOAM));
            else fill(v,(Rect){caret,y-2,v->cell,v->height},tint(v,THEME_ROSE));
        }
        size_t i=at_column(d,start,p->left);
        size_t c=column(d,i), token_end=start;
        ThemeRole role=THEME_TEXT;
        // The row's text goes to the screen in one call once it is all laid out.
        text_cache_batch(v->text);
        while (i<end && c<p->left+cols) {
            if (d->bytes[i]=='\t') {
                c=tab_stop(c);
                i++;
                continue;
            }
            if (highlight) {
                while (token_end<=i) role=lex(&lx,d->bytes,&token_end,end);
            } else token_end=end;
            size_t run=i,first=c;
            while (i<token_end && c<p->left+cols && d->bytes[i]!='\t') {
                i=next_char(d,i);
                c++;
            }
            if (!highlight || i-run>1 || d->bytes[run]!=' ')
                label(v,x+(int)(first-p->left)*v->cell,y,d->bytes+run,i-run,tint(v,role));
        }
        text_cache_flush(v->text,v->renderer);
        // Cover the character's first drawing, then draw it again in the background color.
        if (active && start==line && v->modal.mode!=INSERT && p->cursor<end &&
            d->bytes[p->cursor]!='\t' && col>=p->left && col<p->left+cols) {
            int caret=x+(int)(col-p->left)*v->cell;
            fill(v,(Rect){caret,y-2,v->cell,v->height},tint(v,THEME_ROSE));
            label(v,caret,y,d->bytes+p->cursor,next_char(d,p->cursor)-p->cursor,tint(v,THEME_BASE));
        }
        if (panel->diagnostics) draw_diagnostics(v,panel,number,start,end,x,y,p->left,cols);
        // Finish the line, even past the right edge, so the next one starts in the right state.
        while (highlight && token_end<end) lex(&lx,d->bytes,&token_end,end);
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
    card(v,box,veil(v,9),border_color(v));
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
    int x=header.x+text_width(v,ui_font(v),status)+PAD;
    size_t skip=0, len=strlen(s->command), cursor=SDL_min(s->cursor,len);
    if (s->editing) {
        // Scroll the line only as far as needed to keep the cursor in view.
        size_t cols=SDL_max(1,(header.x+header.w-x)/v->cell-1);
        if (cursor>cols) skip=cursor-cols;
        while ((s->command[skip]&0xc0)==0x80) skip++;
    }
    int y=header.y+(header.h-TTF_GetFontHeight(v->font))/2;
    label(v,x,y,s->command+skip,len-skip,tint(v,THEME_TEXT));
    if (s->editing) {
        int caret=x+span_width(v,v->font,s->command+skip,cursor-skip);
        fill(v,(Rect){caret,y,2,TTF_GetFontHeight(v->font)},accent);
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

// Text with some characters marked, drawn in runs: marked ones in the accent color.
static int marked_text(View *v, TTF_Font *font, int x, int y, const char *text, size_t n,
                       const bool *marked, unsigned color, unsigned accent) {
    size_t start=0;
    while (start<n) {
        size_t end=start;
        while (end<n && marked[end]==marked[start]) end++;
        // Keep multi-byte characters whole.
        while (end<n && (text[end]&0xc0)==0x80) end++;
        text_at(v,font,x,y,text+start,end-start,marked[start] ? accent : color);
        x+=span_width(v,font,text+start,end-start);
        start=end;
    }
    return x;
}

// The floating box at the top used for searching and filtering: its heading, a text field with a
// caret and optional selection, and a status on the right. Rows of results go below it.
static Rect query_card(View *v, int w, int rows, int row_height, const char *prefix, const char *text,
                       size_t cursor, size_t anchor, const char *status) {
    int width=SDL_min(w-4*MARGIN,680);
    Rect box={(w-width)/2,v->bar+2*MARGIN,width,v->bar+rows*row_height+(rows ? MARGIN : 0)};
    Rect header={box.x+PAD,box.y,box.w-2*PAD,v->bar};
    card(v,box,veil(v,9),border_color(v));
    TTF_Font *font=ui_font(v);
    int left=header.x+text_width(v,font,prefix)+PAD;
    int status_x=header.x+header.w-text_width(v,font,status);
    if (status_x-left<5*v->cell) status_x=header.x+header.w, status="";
    ui_label(v,header.x,header,prefix,tint(v,THEME_ROSE));
    ui_label(v,status_x,header,status,tint(v,THEME_SUBTLE));
    Rect field={left,header.y+6,status_x-left-8,header.h-12};
    fill(v,(Rect){left-PAD/2,field.y+3,1,field.h-6},border_color(v));
    Rect input={field.x+6,field.y+1,field.w-12,field.h-2};
    clip_to(v,input);
    int line=TTF_GetFontHeight(v->font);
    int caret=span_width(v,v->font,text,cursor), mark=span_width(v,v->font,text,anchor);
    // Long text stays right-aligned until the caret would leave the field.
    int x=SDL_min(input.x,input.x+input.w-text_width(v,v->font,text)-2);
    x=SDL_max(x,input.x-caret);
    int y=field.y+(field.h-line)/2;
    fill(v,(Rect){x+SDL_min(caret,mark),y,SDL_abs(caret-mark),line},tint(v,THEME_SELECTION));
    label(v,x,y,text,strlen(text),tint(v,THEME_TEXT));
    fill(v,(Rect){x+caret,y,2,line},tint(v,THEME_ROSE));
    SDL_SetRenderClipRect(v->renderer,NULL);
    if (rows) fill(v,(Rect){header.x,header.y+header.h,header.w,1},border_color(v));
    return box;
}

static void draw_search(View *v, int w, int h) {
    Search *s=&v->search;
    int total=SDL_GetAtomicInt(&s->count);
    int row_height=v->height+8;
    int capacity=SDL_clamp((h-2*v->bar-4*MARGIN)/row_height,0,10);
    int rows=SDL_min(total,capacity);
    int first=SDL_max(0,s->selected-rows+1);
    char status[64]="";
    if (s->mode==FIND_TEXT) {
        if (*s->query && !s->found) SDL_strlcpy(status,"No match",sizeof status);
    } else if (s->failed) SDL_strlcpy(status,"Scan failed",sizeof status);
    else if (s->mode==GREP_FILES && strlen(s->query)<2) SDL_strlcpy(status,"Type 2 letters",sizeof status);
    else if (s->mode!=COMMAND_PALETTE && !SDL_GetAtomicInt(&s->listed)) SDL_strlcpy(status,"Listing files...",sizeof status);
    else if (s->thread && !SDL_GetAtomicInt(&s->done)) SDL_strlcpy(status,"Searching...",sizeof status);
    else if (total) SDL_snprintf(status,sizeof status,"%d / %d%s",s->selected+1,total,
                                  total==RESULT_LIMIT ? "+" : "");
    else if (*s->query || s->mode==FIND_FILE || s->mode==COMMAND_PALETTE) SDL_strlcpy(status,"No results",sizeof status);
    const char *prefix=s->mode==FIND_TEXT ? (s->reverse ? "Find up" : "Find") : s->mode==COMMAND_PALETTE ? "Commands" : s->mode==FIND_FILE ? "Files" : "Grep";
    size_t end=strlen(s->query);
    Rect box=query_card(v,w,rows,row_height,prefix,s->query,SDL_min(s->cursor,end),SDL_min(s->anchor,end),status);
    unsigned subtle=tint(v,THEME_SUBTLE), text=tint(v,THEME_TEXT), rose=tint(v,THEME_ROSE);
    TTF_Font *font=ui_font(v);
    Rect header={box.x+PAD,box.y,box.w-2*PAD,v->bar};
    Rect result={box.x+6,header.y+header.h+4,box.w-12,row_height};
    bool marked[1024];
    for (int i=first;i<first+rows;i++,result.y+=row_height) {
        Match *row=&s->hits[i];
        size_t length=strlen(row->path);
        const char *name=row->path;
        for (const char *p=row->path;*p;p++)
            if (*p=='/' || *p=='\\') name=p+1;
        size_t at=(size_t)(name-row->path);
        // Matched letters show in the accent color: in names for files, in the line for grep.
        memset(marked,0,sizeof marked);
        if (s->mode==FIND_FILE && length<sizeof marked) search_marks(s,row->path,marked);
        if (i==s->selected) rounded(v,result,6,veil(v,20));
        clip_to(v,(Rect){header.x,result.y,header.w,result.h});
        int y=result.y+(result.h-TTF_GetFontHeight(font))/2;
        int x=marked_text(v,font,header.x,y,name,length-at,marked+at,text,rose);
        if (s->mode==COMMAND_PALETTE) ui_label(v,x+PAD,result,row->excerpt,subtle);
        else if (row->line) {
            char number[16];
            SDL_snprintf(number,sizeof number,":%d",row->line);
            text_at(v,font,x,y,number,strlen(number),text);
            x+=text_width(v,font,number)+PAD;
            bool hit[sizeof row->excerpt]={0};
            for (int j=row->mark;j<row->mark+row->mark_len;j++) hit[j]=true;
            x=marked_text(v,font,x,y,row->excerpt,strlen(row->excerpt),hit,subtle,rose);
        }
        if (at) marked_text(v,font,x+PAD,y,row->path,at,marked,subtle,rose);
        // Clear the clip so the next row's highlight is not cut off.
        SDL_SetRenderClipRect(v->renderer,NULL);
    }
}

int popup_rows(View *v) {
    int w,h;
    if (!SDL_GetCurrentRenderOutputSize(v->renderer,&w,&h)) return 10;
    return SDL_clamp((h-2*v->bar-4*MARGIN)/(v->height+8),1,12);
}

// A popup list: the same card as search, with a title in place of the text field.
static void draw_popup(View *v, int w, int h) {
    (void)h;
    Popup *p=&v->popup;
    int row_height=v->height+8, capacity=popup_rows(v);
    int rows=p->count ? SDL_min(p->count,capacity) : 1;
    // Scroll only as far as needed to keep the selection on show.
    if (p->selected<p->top) p->top=p->selected;
    if (p->selected>=p->top+rows) p->top=p->selected-rows+1;
    p->top=SDL_clamp(p->top,0,SDL_max(0,p->count-rows));
    TTF_Font *font=ui_font(v);
    int width=SDL_min(w-4*MARGIN,680);
    Rect box={(w-width)/2,v->bar+2*MARGIN,width,v->bar+rows*row_height+MARGIN};
    Rect header={box.x+PAD,box.y,box.w-2*PAD,v->bar};
    card(v,box,veil(v,9),border_color(v));
    unsigned subtle=tint(v,THEME_SUBTLE), text=tint(v,THEME_TEXT), rose=tint(v,THEME_ROSE);
    char status[32]="";
    if (p->count>1) SDL_snprintf(status,sizeof status,"%d / %d",p->selected+1,p->count);
    int status_x=header.x+header.w-text_width(v,font,status);
    clip_to(v,(Rect){header.x,header.y,SDL_max(0,status_x-header.x-PAD),header.h});
    ui_label(v,header.x,header,p->title,rose);
    SDL_SetRenderClipRect(v->renderer,NULL);
    ui_label(v,status_x,header,status,subtle);
    fill(v,(Rect){header.x,header.y+header.h,header.w,1},border_color(v));
    Rect result={box.x+6,header.y+header.h+4,box.w-12,row_height};
    if (!p->count) {
        ui_label(v,header.x,result,p->empty,subtle);
        return;
    }
    // Numbers line up in a column as wide as the largest one.
    char widest[16];
    SDL_snprintf(widest,sizeof widest,"%d",p->count);
    int number_width=p->numbered ? text_width(v,font,widest)+PAD : 0;
    for (int i=p->top; i<p->top+rows; i++, result.y+=row_height) {
        const PopupRow *row=&p->rows[i];
        if (i==p->selected) rounded(v,result,6,veil(v,20));
        clip_to(v,(Rect){header.x,result.y,header.w,result.h});
        int x=header.x;
        if (p->numbered) {
            char number[16];
            SDL_snprintf(number,sizeof number,"%d",i+1);
            // The first nine have keys of their own, so their numbers stand out.
            ui_label(v,x+number_width-PAD-text_width(v,font,number),result,number,i<9 ? rose : subtle);
            x+=number_width;
        }
        ui_label(v,x,result,row->text,text);
        if (row->detail) ui_label(v,x+text_width(v,font,row->text)+PAD,result,row->detail,subtle);
        SDL_SetRenderClipRect(v->renderer,NULL);
    }
}

// K: a language server's note on the name under the cursor, in a card just below it,
// or above it when there is no room below. Long lines are cut at the card's edge.
static void draw_hover(View *v, int w, int h) {
    enum { MOST_LINES=14, MOST_COLUMNS=88 };
    const char *starts[MOST_LINES];
    size_t lengths[MOST_LINES];
    int rows=0, widest=0;
    for (const char *line=v->hover; *line && rows<MOST_LINES; ) {
        size_t n=strcspn(line,"\n");
        // Servers space their notes out with blank lines; the card keeps it compact.
        size_t blank=0;
        while (blank<n && (line[blank]==' ' || line[blank]=='\t' || line[blank]=='\r')) blank++;
        if (blank==n) {
            line+=n+(line[n]=='\n');
            continue;
        }
        starts[rows]=line;
        lengths[rows]=n;
        widest=SDL_max(widest,span_width(v,v->font,line,n));
        rows++;
        line+=n+(line[n]=='\n');
    }
    if (!rows) return;
    int width=SDL_min(widest,MOST_COLUMNS*v->cell)+2*PAD;
    width=SDL_min(width,w-2*MARGIN);
    Rect box={SDL_clamp(v->caret_x-PAD,MARGIN,SDL_max(MARGIN,w-MARGIN-width)),v->caret_y+v->height+4,
              width,rows*v->height+PAD};
    if (box.y+box.h>h-v->bar-MARGIN) box.y=v->caret_y-box.h-4;
    card(v,box,veil(v,9),border_color(v));
    clip_to(v,inset(box,PAD/2));
    for (int i=0;i<rows;i++)
        label(v,box.x+PAD,box.y+PAD/2+i*v->height,starts[i],lengths[i],tint(v,i ? THEME_TEXT : THEME_FOAM));
    SDL_SetRenderClipRect(v->renderer,NULL);
}

// The words ctrl+x offers, in a card just below the word being typed, or above it when there is
// no room below. The part already typed shows in the accent color.
static void ellipsized(View *v, int x, Rect row, int limit, const char *text, unsigned color);

// The list under the cursor. Each line shows the suggestion, what is typed so far in the accent
// color, and on the right, for a language server's suggestion, its type or signature.
static void draw_completion(View *v, int w, int h) {
    enum { MOST_ROWS=10, MOST_COLUMNS=72 };
    Completion *c=&v->completion;
    const Page *page=&v->workspace->pages[v->workspace->active];
    const Panel *panel=&page->panels[page->layout.focus];
    if (!c->count || panel->kind!=PANEL_EDITOR || panel->id!=c->panel || v->modal.mode!=INSERT || v->caret_line<0) return;
    const Document *d=&panel->editor.doc;
    size_t cursor=panel->editor.caret.cursor;
    int typed_columns=0;
    for (size_t i=c->start;i<cursor;i++) if ((d->bytes[i]&0xc0)!=0x80) typed_columns++;
    int rows=SDL_min(c->count,MOST_ROWS);
    // Scroll only as far as needed to keep the selection on show.
    if (c->selected<c->top) c->top=c->selected;
    if (c->selected>=c->top+rows) c->top=c->selected-rows+1;
    int widest=0, widest_detail=0;
    for (int i=c->top;i<c->top+rows;i++) {
        widest=SDL_max(widest,text_width(v,v->font,c->items[i].label));
        if (c->items[i].detail) widest_detail=SDL_max(widest_detail,text_width(v,ui_font(v),c->items[i].detail));
    }
    int detail_room=widest_detail ? SDL_min(widest_detail,24*v->cell)+2*PAD : 0;
    int width=SDL_min(SDL_min(widest,MOST_COLUMNS*v->cell)+detail_room+2*PAD,w-2*MARGIN);
    Rect box={SDL_clamp(v->caret_x-typed_columns*v->cell-PAD,MARGIN,SDL_max(MARGIN,w-MARGIN-width)),
              v->caret_y+v->height+2,width,rows*v->height+PAD};
    if (box.y+box.h>h-v->bar-MARGIN) box.y=v->caret_y-box.h-4;
    card(v,box,veil(v,9),border_color(v));
    clip_to(v,inset(box,4));
    for (int i=c->top;i<c->top+rows;i++) {
        const Choice *item=&c->items[i];
        int y=box.y+PAD/2+(i-c->top)*v->height, x=box.x+PAD;
        if (i==c->selected) rounded(v,(Rect){box.x+4,y-2,box.w-8,v->height},6,veil(v,20));
        const char *word=item->label;
        size_t len=strlen(word), start=SDL_min(item->start,cursor), typed=cursor-start;
        // What is typed shows in the accent color where the label begins with it.
        if (typed>len || SDL_strncasecmp(word,d->bytes+start,typed)) typed=0;
        // A long label is cut where the details begin.
        clip_to(v,(Rect){box.x+4,box.y+4,box.w-8-detail_room,box.h-8});
        label(v,x,y,word,typed,tint(v,THEME_ROSE));
        label(v,x+span_width(v,v->font,word,typed),y,word+typed,len-typed,tint(v,item->server ? THEME_FOAM : THEME_TEXT));
        clip_to(v,inset(box,4));
        if (item->detail) {
            Rect row={box.x+box.w-detail_room,y-2,detail_room-PAD,v->height};
            ellipsized(v,row.x+PAD,row,row.w-PAD,item->detail,tint(v,THEME_SUBTLE));
        }
    }
    SDL_SetRenderClipRect(v->renderer,NULL);
}

// The explorer filter shares the search box, narrowing the explorer behind it as you type.
static void draw_filter(View *v, int w, const Explorer *x) {
    char status[64];
    if (x->total) SDL_snprintf(status,sizeof status,"%d of %d",x->count,x->total);
    else status[0]=0;
    query_card(v,w,0,0,"Filter",v->entry_name,v->entry_cursor,v->entry_anchor,status);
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
    Rect content=pane_content(v,box);
    int cols=SDL_max(2,content.w/v->cell);
    terminal_size(t,cols,visible_rows(v,box));
    VTermPos caret;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt),&caret);
    int top=terminal_top(t);
    for (int r=0;r<t->rows;r++) {
        int y=content.y+r*v->height, line=top+r;
        char run[1024];
        int first=0;
        unsigned color=tint(v,THEME_TEXT);
        size_t used=0;
        // Backgrounds go down cell by cell; the row's text follows in one call on top of them.
        text_cache_batch(v->text);
        for (int c=0;c<=cols;c++) {
            VTermScreenCell cell={0};
            if (c<cols) terminal_cell(t,line,c,&cell);
            unsigned fg=terminal_color(v,t,cell.fg),bg=terminal_color(v,t,cell.bg);
            if (cell.attrs.reverse) { unsigned tmp=fg; fg=bg; bg=tmp; }
            if (terminal_chosen(t,line,c)) bg=tint(v,THEME_SELECTION);
            // The search match, as files show theirs.
            if (t->found_len && line==t->found.line && c>=t->found.col && c<t->found.col+t->found_len)
                bg=tint(v,THEME_SELECTION);
            // The scrollback cursor is a full block, as in files: the cell takes the accent
            // and its character the background color.
            if (active && t->browsing && line==t->cursor.line && c==t->cursor.col) {
                bg=tint(v,THEME_ROSE);
                fg=tint(v,THEME_BASE);
            }
            bool blank=!cell.chars[0] || cell.chars[0]==UINT32_MAX;
            if (used && (blank || color!=fg || used+4*VTERM_MAX_CHARS_PER_CELL>=sizeof run)) {
                label(v,content.x+first*v->cell,y,run,used,color);
                used=0;
            }
            if (c==cols) break;
            int x=content.x+c*v->cell;
            if (bg!=tint(v,THEME_BASE)) fill(v,(Rect){x,y-2,v->cell,v->height},bg);
            // The shell's cursor is a bar, as while typing in a file.
            if (active && !t->browsing && line==t->kept+caret.row && c==caret.col)
                fill(v,(Rect){x,y,2,v->height-4},tint(v,THEME_ROSE));
            if (blank) continue;
            if (!used) { first=c; color=fg; }
            for (int j=0;j<VTERM_MAX_CHARS_PER_CELL && cell.chars[j];j++)
                used=(size_t)(SDL_UCS4ToUTF8(cell.chars[j],run+used)-run);
        }
        text_cache_flush(v->text,v->renderer);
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

void zoom_image(View *v, ImageView *image, Rect box, Command cmd) {
    if (cmd==ZOOM_RESET) {
        image->scale=image->pan_x=image->pan_y=0;
        return;
    }
    Rect content=pane_content(v,box);
    if (content.w<=0 || content.h<=0) return;
    float previous=image_scale(image,content);
    float step=cmd==ZOOM_IN ? 1.25f : 0.8f;
    float minimum=SDL_min(previous,1.0f/64);
    image->scale=SDL_clamp(previous*step,minimum,16.0f);
    image->pan_x*=image->scale/previous;
    image->pan_y*=image->scale/previous;
}

static void draw_image(View *v, ImageView *image, Rect box) {
    Rect content=pane_content(v,box);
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

// Explorer rows are a little taller than text.
static int explorer_height(const View *v) { return v->height+4; }

int explorer_rows(View *v, Rect box) {
    return SDL_max(1,pane_content(v,box).h/explorer_height(v));
}

static void ellipsized(View *v, int x, Rect row, int limit, const char *text, unsigned color) {
    TTF_Font *font=ui_font(v);
    if (limit<=0) return;
    if (text_width(v,font,text)<=limit) { ui_label(v,x,row,text,color); return; }
    int measured=0;
    size_t shown=0;
    TTF_MeasureString(font,text,strlen(text),SDL_max(1,limit-text_width(v,font,"…")),&measured,&shown);
    text_at(v,font,x,row.y+(row.h-TTF_GetFontHeight(font))/2,text,shown,color);
    ui_label(v,x+measured,row,"…",color);
}

static void right_label(View *v, int right, Rect row, const char *text, unsigned color) {
    ui_label(v,right-text_width(v,ui_font(v),text),row,text,color);
}

static ThemeRole file_role(const char *name) {
    static const struct { const char *extensions; ThemeRole role; } groups[]={
        {" c h cpp hpp cc py js ts lua rs go java cs sh bat ps1 html css gala m ",THEME_IRIS},
        {" png jpg jpeg bmp gif svg webp ico mp4 mov mp3 wav ",THEME_GOLD},
        {" zip 7z rar gz tar exe msi dll ",THEME_LOVE}
    };
    const char *dot=strrchr(name,'.');
    char word[16];
    if (!dot || SDL_snprintf(word,sizeof word," %s ",dot+1)>=(int)sizeof word) return THEME_SUBTLE;
    for (size_t i=0;i<SDL_arraysize(groups);i++)
        if (SDL_strcasestr(groups[i].extensions,word)) return groups[i].role;
    return THEME_SUBTLE;
}

static bool waiting_to_move(const View *v, const char *dir, const char *name) {
    size_t n=strlen(dir);
    for (int i=0;v->clip.cut && i<v->clip.count;i++)
        if (!strncmp(v->clip.paths[i],dir,n) && !strcmp(v->clip.paths[i]+n,name)) return true;
    return false;
}

static void draw_explorer(View *v, Explorer *dir, Rect box, bool active) {
    TTF_Font *font=ui_font(v);
    Rect content=pane_content(v,box);
    int height=explorer_height(v), rows=explorer_rows(v,box);
    int right=content.x+content.w, x=content.x;
    unsigned panel=tint(v,THEME_BASE);
    unsigned subtle=tint(v,THEME_SUBTLE), text=tint(v,THEME_TEXT);

    const char *query=active && v->file_action==ENTRY_FILTER ? v->entry_name : dir->filter;
    // Keep scroll_margin rows around the selection, by the same rule as files and terminals.
    dir->top=reveal_line(dir->top,dir->selected,rows,v->keys ? v->keys->scroll_margin : 0,
                         SDL_max(0,dir->count-rows));
    Rect row={box.x,content.y-4,box.w,height};
    if (!dir->count)
        ui_label(v,x,row,!dir->total ? "Empty folder" : *query ? "No matches" : "Only hidden files here",subtle);

    int size_width=text_width(v,font,"999 MB"), date_width=text_width(v,font,"30 Mmm 00:00");
    bool sizes=content.w>=22+size_width+14*v->cell;
    bool dates=content.w>=22+size_width+date_width+20*v->cell;
    int size_right=right-(dates ? date_width+2*PAD : 0);
    int name_right=sizes ? size_right-size_width-PAD : right;
    for (int i=dir->top;i<dir->count && i<dir->top+rows;i++,row.y+=height) {
        Entry item=visible_entry(dir,i);
        bool chosen=entry_chosen(dir,i), moving=waiting_to_move(v,dir->dir,item.name);
        unsigned back=panel;
        if (chosen) back=veil(v,i==dir->selected ? 32 : 22);
        else if (i==dir->selected) back=veil(v,active ? 15 : 6);
        if (back!=panel) rounded(v,(Rect){x-8,row.y+1,content.w+16,row.h-2},6,back);
        // Files that have been cut stay faded until they are pasted.
        int fade=moving ? 60 : 0;
        unsigned ink=mix(tint(v,item.directory ? THEME_FOAM : file_role(item.name)),back,fade);
        int iy=row.y+(row.h-12)/2;
        if (item.directory) {
            fill(v,(Rect){x,iy+1,6,3},ink);
            fill(v,(Rect){x,iy+4,13,7},ink);
        } else {
            fill(v,(Rect){x+2,iy,7,1},ink);
            fill(v,(Rect){x+8,iy+1,2,2},ink);
            fill(v,(Rect){x+2,iy,1,12},ink);
            fill(v,(Rect){x+10,iy+3,1,9},ink);
            fill(v,(Rect){x+4,iy+6,4,1},ink);
            fill(v,(Rect){x+2,iy+11,9,1},ink);
        }
        ellipsized(v,x+22,row,name_right-x-22,item.name,mix(text,back,fade));
        if (sizes && !item.directory) right_label(v,size_right,row,item.size_text,mix(subtle,back,fade));
        if (dates && *item.date_text) right_label(v,right,row,item.date_text,mix(subtle,back,fade));
    }
    if (dir->count>rows) {
        int track=rows*height, thumb=SDL_max(16,track*rows/dir->count);
        int y=content.y-4+(track-thumb)*dir->top/(dir->count-rows);
        rounded(v,(Rect){box.x+box.w-5,y,3,thumb},1,veil(v,30));
    }
}

static void draw_tool(View *v,Panel *p,Rect box,bool active) {
    Rect content=pane_content(v,box);
    clip_to(v,(Rect){box.x,content.y-4,box.w,content.h+4});
    if (p->kind==PANEL_EXPLORER) draw_explorer(v,&p->explorer,box,active);
    else draw_terminal(v,p->terminal,box,active);
    SDL_SetRenderClipRect(v->renderer,NULL);
}

int tab_at(const View *v, float x, float y) {
    for (int i=0;i<v->workspace->count;i++) {
        Rect tab=v->tabs[i];
        if (x>=tab.x && x<tab.x+tab.w && y>=tab.y && y<tab.y+tab.h) return i;
    }
    return -1;
}

static const char *panel_name(View *v,Panel *panel) {
    if (panel->kind==PANEL_CHAT) return v->keys->chat.title;
    if (panel->kind==PANEL_TERMINAL) return "Terminal";
    if (panel->kind==PANEL_EXPLORER) return base_name(panel->explorer.dir);
    const char *name=panel->path ? panel->path : "Untitled";
    for (const char *p=name;*p;p++)
        if (*p=='/' || *p=='\\') name=p+1;
    return name;
}

// Just the name, centred, with a dot while there are unsaved changes.
static void draw_title(View *v, Panel *panel, Rect row, bool active) {
    TTF_Font *font=ui_font(v);
    const char *name=panel_name(v,panel);
    bool dirty=panel->kind==PANEL_EDITOR && panel->editor.doc.dirty;
    int room=row.w-2*PANE_PAD-(dirty ? 14 : 0);
    int width=SDL_min(text_width(v,font,name),room);
    int x=row.x+(row.w-width+(dirty ? 14 : 0))/2;
    unsigned color=mix(tint(v,THEME_BASE),tint(v,THEME_TEXT),active ? 64 : 32);
    if (dirty) rounded(v,(Rect){x-14,row.y+(row.h-6)/2+1,6,6},3,veil(v,62));
    ellipsized(v,x,row,room,name,color);
}

static void draw_tabs(View *v, int w) {
    Workspace *ws=v->workspace;
    TTF_Font *font=ui_font(v);
    int left=6, available=w-2*left;
    int min_width=SDL_min(84,available/ws->count);
    int extra=available-ws->count*min_width;
    int preferred[MAX_TABS], total=0;
    const char *names[MAX_TABS];
    bool dirty[MAX_TABS]={0};
    for (int i=0;i<ws->count;i++) {
        Page *page=&ws->pages[i];
        for (int j=0;j<page->layout.count;j++)
            if (page->panels[j].kind==PANEL_EDITOR && page->panels[j].editor.doc.dirty) dirty[i]=true;
        names[i]=panel_name(v,&page->panels[page->layout.focus]);
        preferred[i]=SDL_clamp(text_width(v,font,names[i])+40+(dirty[i] ? 14 : 0),84,210)-min_width;
        total+=preferred[i];
    }
    int x=left;
    for (int i=0;i<ws->count;i++) {
        int width=min_width+(total>extra ? preferred[i]*extra/total : preferred[i]);
        Rect tab={x,0,width,v->bar};
        v->tabs[i]=tab;
        x+=width;
        bool active=i==ws->active;
        if (active) rounded(v,(Rect){tab.x+2,5,tab.w-4,tab.h-10},7,veil(v,8));
        // A short line sits only between two resting tabs.
        if (!active && i+1<ws->count && i+1!=ws->active)
            soft_line(v,(Rect){tab.x+tab.w-1,9,1,tab.h-18});
        unsigned color=mix(tint(v,THEME_BASE),tint(v,THEME_TEXT),active ? 76 : 38);
        int dot=dirty[i] ? 14 : 0, room=tab.w-24-dot;
        char number[4];
        SDL_snprintf(number,sizeof number,"%d",i+1);
        // Crowded tabs fall back to their number.
        const char *name=room<text_width(v,font,"M")*3 ? number : names[i];
        if (name==number) { dot=0; room=tab.w; }
        int shown=SDL_min(text_width(v,font,name),room);
        int start=tab.x+(tab.w-shown+dot)/2;
        if (dot) rounded(v,(Rect){start-14,(tab.h-6)/2+1,6,6},3,veil(v,62));
        ellipsized(v,start,tab,room,name,color);
    }
    soft_line(v,(Rect){0,v->bar-1,w,1});
}

// Every pane has the same modes. Files keep theirs in the shared Modal; other panes
// work it out from their own state, so there is no second copy to fall out of step.
Mode pane_mode(const View *v, const Panel *p) {
    switch (p->kind) {
    case PANEL_TERMINAL: {
        const Terminal *t=p->terminal;
        return !t->browsing ? INSERT : !t->selected ? NORMAL : t->whole ? LINES : VISUAL;
    }
    case PANEL_EXPLORER: return p->explorer.range ? VISUAL : NORMAL;
    case PANEL_CHAT: return p->transcript.browsing ? p->transcript.modal.mode : INSERT;
    case PANEL_IMAGE: return NORMAL;
    default: return v->modal.mode;
    }
}

static void draw_status(View *v, Panel *panel, int w, int h) {
    const char *modes[]={"Normal","Insert","Visual","Visual Line"};
    Modal *m=&v->modal;
    if (panel->kind==PANEL_CHAT && panel->transcript.browsing) m=&panel->transcript.modal;
    Mode shown=pane_mode(v,panel);
    const char *mode=modes[shown];
    if (m->seeking) mode=m->seeking==REPLACE_CHAR ? "Replace Char" : "Character";
    if (panel->kind==PANEL_EDITOR && m->overwrite) mode="Replace";
    if (v->moving) mode="Move";
    ThemeRole role=v->moving || m->seeking ? THEME_ROSE :
                   shown==INSERT ? THEME_FOAM : shown==NORMAL ? THEME_IRIS : THEME_GOLD;
    unsigned accent=tint(v,role);
    TTF_Font *font=ui_font(v);
    int height=SDL_min(v->bar-8,TTF_GetFontHeight(font)+8);
    Rect chip={PAD-4,h-v->bar+(v->bar-height)/2,text_width(v,font,mode)+18,height};
    ui_label(v,chip.x+4,chip,mode,mix(tint(v,THEME_BASE),accent,56));
    char count[16]="", pending[80];
    char recording[24]="";
    if (v->recording) SDL_snprintf(recording,sizeof recording,"Recording %c",v->recording);
    if (m->count) SDL_snprintf(count,sizeof count,"%u",m->count);
    const char *op=m->pending==YANK ? "Yank" : m->pending==DELETE_OP ? "Delete" :
                   m->pending==CHANGE_OP ? "Change" : "";
    SDL_snprintf(pending,sizeof pending,"%s%s%s%s%s",v->sequence,*v->sequence && *op ? "  " : "",
                 op,m->count && (*v->sequence || *op) ? "  " : "",count);
    // Left: pending keys, selection, then the last action. Right: position or view.
    unsigned subtle=mix(tint(v,THEME_BASE),tint(v,THEME_TEXT),40);
    char info[96]="";
    int left=chip.x+chip.w+12, right=w-PAD;
    const Diagnostic *here=NULL;
    if (panel->kind==PANEL_EDITOR) {
        const Document *d=&panel->editor.doc;
        size_t line=1, cursor=panel->editor.caret.cursor;
        // The pane has just been drawn and counted its lines; count here only if it was not.
        if (v->caret_line>=0) line+=(size_t)v->caret_line;
        else for (const char *p=d->bytes;(p=memchr(p,'\n',(size_t)(d->bytes+cursor-p)));p++) line++;
        SDL_snprintf(info,sizeof info,"%u:%u",(unsigned)line,(unsigned)column(d,cursor)+1);
        // The most serious problem on the cursor's line, for its message.
        const FileDiagnostics *f=panel->diagnostics;
        for (int i=0; f && i<f->count; i++) {
            const Diagnostic *item=&f->items[i];
            if (item->severity<=2 && (int)line-1>=item->line && (int)line-1<=item->end_line &&
                (!here || item->severity<here->severity)) here=item;
        }
    } else if (panel->kind==PANEL_IMAGE) {
        int wide=panel->image.texture->w, high=panel->image.texture->h;
        if (panel->image.scale>0) SDL_snprintf(info,sizeof info,"%d × %d   %.0f%%",wide,high,100*panel->image.scale);
        else SDL_snprintf(info,sizeof info,"%d × %d",wide,high);
    } else if (panel->kind==PANEL_TERMINAL && panel->terminal->scroll) {
        int up=panel->terminal->scroll;
        SDL_snprintf(info,sizeof info,"%d line%s up",up,up==1 ? "" : "s");
    } else if (panel->kind==PANEL_EXPLORER) {
        static const char *orders[]={"By name","By date","By size"};
        const Explorer *dir=&panel->explorer;
        if (*dir->filter) SDL_snprintf(info,sizeof info,"\"%.40s\"  %d of %d",dir->filter,dir->count,dir->total);
        else SDL_snprintf(info,sizeof info,"%d item%s   %s%s",dir->count,dir->count==1 ? "" : "s",
                          orders[dir->sort],dir->hide_dots ? ", dot files hidden" : "");
    }
    right_label(v,right,chip,info,subtle);
    right-=text_width(v,font,info)+2*PAD;
    // How many errors and warnings the language server found in this file.
    const FileDiagnostics *found=panel->kind==PANEL_EDITOR ? panel->diagnostics : NULL;
    if (found && found->warnings) {
        char text[32];
        SDL_snprintf(text,sizeof text,"%d warning%s",found->warnings,found->warnings==1 ? "" : "s");
        right_label(v,right,chip,text,tint(v,THEME_GOLD));
        right-=text_width(v,font,text)+2*PAD;
    }
    if (found && found->errors) {
        char text[32];
        SDL_snprintf(text,sizeof text,"%d error%s",found->errors,found->errors==1 ? "" : "s");
        right_label(v,right,chip,text,tint(v,THEME_LOVE));
        right-=text_width(v,font,text)+2*PAD;
    }
    if (*recording) {
        ui_label(v,left,chip,recording,mix(tint(v,THEME_BASE),tint(v,THEME_ROSE),70));
        left+=text_width(v,font,recording)+2*PAD;
    }
    if (*pending) {
        ellipsized(v,left,chip,right-left,pending,subtle);
        left+=text_width(v,font,pending)+2*PAD;
    }
    const Explorer *x=&panel->explorer;
    int chosen=panel->kind==PANEL_EXPLORER ? chosen_count(x) : 0;
    if (chosen) {
        Uint64 bytes=0;
        bool folders=false;
        for (int i=0;i<x->count;i++) {
            if (!entry_chosen(x,i)) continue;
            Entry item=visible_entry(x,i);
            folders=folders || item.directory;
            if (!item.directory) bytes+=item.size;
        }
        char size[32];
        format_size(size,sizeof size,bytes);
        SDL_snprintf(info,sizeof info,"%d selected%s%s",chosen,folders ? "" : ", ",folders ? "" : size);
        ellipsized(v,left,chip,right-left,info,tint(v,THEME_IRIS));
        left+=text_width(v,font,info)+2*PAD;
    }
    if (*v->hint) ellipsized(v,left,chip,right-left,v->hint,mix(tint(v,THEME_BASE),tint(v,THEME_TEXT),60));
    else if (here) {
        // The message takes the path's place while the cursor is on its line.
        ellipsized(v,left,chip,right-left,here->message,tint(v,here->severity==1 ? THEME_LOVE : THEME_GOLD));
        return;
    }
    else if (v->clip.count && panel->kind==PANEL_EXPLORER) {
        SDL_snprintf(info,sizeof info,"%d %s, ready to paste",v->clip.count,v->clip.cut ? "cut" : "copied");
        ellipsized(v,left,chip,right-left,info,subtle);
        left+=text_width(v,font,info)+2*PAD;
    }
    if (*v->hint) left+=text_width(v,font,v->hint)+2*PAD;
    // The full path fills whatever room is left. Its end matters most, so cut off its start.
    const char *path=panel->kind==PANEL_EXPLORER ? panel->explorer.dir : panel->path;
    if (!path || right-left<8*v->cell) return;
    int path_width=text_width(v,font,path);
    clip_to(v,(Rect){left,chip.y,right-left,chip.h});
    ui_label(v,right-path_width,chip,path,mix(tint(v,THEME_BASE),tint(v,THEME_TEXT),30));
    SDL_SetRenderClipRect(v->renderer,NULL);
}

static void wrapped_text(View *v,int x,int y,int width,const char *text,unsigned color) {
    if (!*text) return;
    text_cache_string(v->text,v->renderer,ui_font(v),x,y,text,strlen(text),width,rgb(color));
}

static void draw_notice(View *v,int w,int h) {
    int pad=PAD+4, limit=SDL_min(w-4*MARGIN,520)-2*pad;
    int text_w=0, text_h=0;
    TTF_GetStringSizeWrapped(ui_font(v),v->notice,0,limit,&text_w,&text_h);
    Rect box={w-text_w-2*pad-2*MARGIN,h-v->bar-text_h-2*pad-MARGIN,text_w+2*pad,text_h+2*pad};
    unsigned surface=veil(v,9);
    card(v,box,surface,mix(surface,tint(v,THEME_LOVE),30));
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

    card(v,box,veil(v,9),border_color(v));
    ui_label(v,box.x+pad,(Rect){box.x+pad,box.y+pad,inner,line},d->heading,tint(v,THEME_ROSE));
    wrapped_text(v,box.x+pad,box.y+pad+line+PAD,inner,d->detail,tint(v,THEME_TEXT));

    int right=box.x+width-pad, y=box.y+height-pad-button;
    for (int i=d->count-1;i>=0;i--) {
        const char *name=d->buttons[i];
        int button_width=text_width(v,font,name)+24;
        Rect r={right-button_width,y,button_width,button};
        bool on=i==d->selected;
        unsigned color=tint(v,on ? THEME_TEXT : THEME_SUBTLE);
        d->boxes[i]=r;
        right=r.x-PAD;
        if (on) {
            rounded(v,r,7,veil(v,30));
        } else {
            rounded(v,r,7,border_color(v));
            rounded(v,inset(r,1),6,veil(v,9));
        }
        ui_label(v,r.x+12,r,name,color);
        // Underline the shortcut letter.
        char first[2]={name[0],0};
        fill(v,(Rect){r.x+12,r.y+(r.h+line)/2-1,text_width(v,font,first),1},color);
    }
}

int entry_at(const View *v,float x,float y) {
    const Page *current=&v->workspace->pages[v->workspace->active];
    const Panel *item=&current->panels[current->layout.focus];
    if (item->kind!=PANEL_EXPLORER) return -1;
    const Explorer *dir=&item->explorer;
    Rect content=pane_content(v,current->layout.boxes[current->layout.focus]);
    if (x<content.x || x>=content.x+content.w || y<content.y || y>=content.y+content.h) return -1;
    int height=explorer_height(v), above=(int)y-(content.y-4);
    int index=dir->top+above/height;
    bool shown=above>=0 && above/height<SDL_max(1,content.h/height);
    return shown && index<dir->count ? index : -1;
}
// Count wrapped rows first, then paint only the rows in the viewport.
typedef struct {
    View *v;
    int x, y, cols, first, visible, row, caret_row;
    bool active;
} ChatRows;

static void chat_lines(ChatRows *r,const char *s,size_t cursor) {
    View *v=r->v;
    Document d={.bytes=(char *)s,.length=strlen(s)};
    size_t pos=0;
    for (;;) {
        int col=0, y=r->y+(r->row-r->first)*v->height;
        bool visible=r->row>=r->first && r->row<r->first+r->visible;
        size_t from=pos;
        int start=0;
        while (pos<d.length && s[pos]!='\r' && s[pos]!='\n' && col<r->cols) {
            if (pos==cursor) {
                r->caret_row=r->row;
                if (visible && r->active)
                    fill(v,(Rect){r->x+col*v->cell,y,2,v->height},tint(v,THEME_ROSE));
            }
            if (s[pos]=='\t') {
                if (visible) label(v,r->x+start*v->cell,y,s+from,pos-from,tint(v,THEME_TEXT));
                col=(int)tab_stop(col);
                start=col;
                from=++pos;
            } else {
                pos=next_char(&d,pos);
                col++;
            }
        }
        if (visible) label(v,r->x+start*v->cell,y,s+from,pos-from,tint(v,THEME_TEXT));
        bool end=pos==d.length || s[pos]=='\r' || s[pos]=='\n';
        if (end && pos==cursor) {
            r->caret_row=r->row;
            if (visible && r->active)
                fill(v,(Rect){r->x+SDL_min(col,r->cols)*v->cell,y,2,v->height},tint(v,THEME_ROSE));
        }
        r->row++;
        if (pos==d.length) break;
        if (end) pos=next_char(&d,pos);
    }
}

static void draw_transcript(View *v,Panel *p,int x,int y,int cols,int visible,bool active) {
    Transcript *t=&p->transcript;
    Editor *e=&p->editor;
    Document *d=&e->doc;
    if (!transcript_update(t,e,v->chat.messages,&v->keys->chat,v->chat_revision) ||
        !transcript_wrap(t,d,cols,v->keys->tab_width)) return;
    t->visible=visible;
    int bottom=SDL_max(0,t->rows-visible);
    bool browse=active && t->browsing;
    size_t lo=0,hi=0,cursor=e->caret.cursor;
    if (browse) {
        int row=transcript_row(t,cursor);
        t->first=reveal_line(t->first,row,visible,0,bottom);
        selection(&t->modal,e,&lo,&hi);
        const char *query=v->search.mode==FIND_TEXT ? v->search.query : e->query;
        if (lo==hi && *query && !strncmp(d->bytes+cursor,query,strlen(query))) {
            lo=cursor;
            hi=lo+strlen(query);
        }
        v->chat.scroll=bottom-t->first;
    } else {
        v->chat.scroll=SDL_clamp(v->chat.scroll,0,bottom);
        t->first=bottom-v->chat.scroll;
    }
    text_cache_batch(v->text);
    for (int row=t->first;row<t->rows && row<t->first+visible;row++,y+=v->height) {
        size_t at=t->starts[row],end=row+1<t->rows ? t->starts[row+1] : d->length;
        int col=0;
        while (at<end && d->bytes[at]!='\n' && d->bytes[at]!='\r') {
            int next=d->bytes[at]=='\t' ? (int)tab_stop(col) : col+1;
            int left=x+col*v->cell;
            bool caret=browse && cursor==at;
            if (caret || (at>=lo && at<hi))
                fill(v,(Rect){left,y,(next-col)*v->cell,v->height},tint(v,caret ? THEME_ROSE : THEME_SELECTION));
            size_t after=next_char(d,at);
            if (d->bytes[at]!='\t') label(v,left,y,d->bytes+at,after-at,tint(v,caret ? THEME_BASE : (ThemeRole)t->style[at]));
            at=after;
            col=next;
        }
        if (browse && cursor==at && (at==d->length || at<end))
            fill(v,(Rect){x+col*v->cell,y,v->cell,v->height},tint(v,THEME_ROSE));
    }
    text_cache_flush(v->text,v->renderer);
}

static void draw_chat(View *v,Panel *p,Rect b,bool active) {
    bool browse=active && p->transcript.browsing;
    Chat *c=&v->chat;
    const ChatSettings *settings=&v->keys->chat;
    int line=v->height, x=b.x+PAD, cols=SDL_max(1,(b.w-2*PAD-2)/v->cell);
    clip_to(v,b);
    const char *draft=c->draft.doc.bytes ? c->draft.doc.bytes : "";
    ChatRows prompt_rows={.v=v,.x=x,.cols=cols,.active=active && !browse};
    chat_lines(&prompt_rows,draft,c->draft.caret.cursor);
    int rows=SDL_clamp(prompt_rows.row,1,SDL_max(1,b.h/(3*line)));
    bool footer=(settings->hints || *c->error || c->thread) && b.h>=2*line+22;
    int top=b.y+b.h-(rows+footer)*line-22;
    fill(v,(Rect){b.x+6,top,b.w-12,rows*line+12},tint(v,THEME_OVERLAY));
    prompt_rows.y=top+6;
    prompt_rows.first=SDL_max(0,prompt_rows.caret_row-rows+1);
    prompt_rows.visible=rows;
    prompt_rows.row=0;
    chat_lines(&prompt_rows,draft,c->draft.caret.cursor);
    if (!*draft) label(v,x+4,top+6,settings->placeholder,strlen(settings->placeholder),tint(v,THEME_SUBTLE));
    const char *hint=*c->error ? c->error :
                     c->thread ? (c->op==CHAT_SEND ? "Waiting for reply..." : "Updating...") :
                     browse && p->transcript.revision!=v->chat_revision ? "Updated   i to return" :
                     browse ? "v select   y copy   i type" :
                     active ? "Enter send   Shift+Enter newline" : "Alt+' to focus";
    if (footer) label(v,x,b.y+b.h-line-5,hint,strlen(hint),tint(v,*c->error?THEME_LOVE:THEME_SUBTLE));
    int visible=SDL_max(0,(top-b.y-8)/line);
    if (visible) draw_transcript(v,p,x,b.y+8,cols,visible,active);
    SDL_SetRenderClipRect(v->renderer,NULL);
}

void draw(View *v) {
    int w,h;
    if (!SDL_GetCurrentRenderOutputSize(v->renderer,&w,&h) || w<100 || h<100) return;
    Workspace *ws=v->workspace;
    Page *current=&ws->pages[ws->active];
    Tab *t=&current->layout;
    v->caret_line=-1;
    layout(t,(Rect){0,v->bar,w,SDL_max(1,h-2*v->bar)});
    fill(v,(Rect){0,0,w,h},tint(v,THEME_BASE));
    backdrop_draw(&v->backdrop,v->renderer,w,h);
    draw_tabs(v,w);
    for (int i=0;i<t->count;i++) {
        Panel *item=&current->panels[i];
        Rect box=t->boxes[i];
        if (box.w<1 || box.h<1) continue;
        int heading=heading_height(v,box);
        if (heading) {
            Rect row={box.x,box.y,box.w,heading};
            draw_title(v,item,row,i==t->focus);
        }
        if (item->kind==PANEL_EDITOR) draw_pane(v,item,box,i==t->focus);
        else if (item->kind==PANEL_IMAGE) draw_image(v,&item->image,box);
        else if (item->kind==PANEL_CHAT) {
            box.y+=heading;
            box.h-=heading;
            draw_chat(v,item,box,i==t->focus);
        } else draw_tool(v,item,box,i==t->focus);
    }
    for (int i=0;i<t->count-1;i++) soft_line(v,t->branches[i].divider);
    if (v->moving && v->drop>0 && v->drop<=t->count) {
        Rect target=t->boxes[v->drop-1];
        unsigned accent=tint(v,THEME_ROSE);
        fill(v,(Rect){target.x,target.y,target.w,2},accent);
        fill(v,(Rect){target.x,target.y+target.h-2,target.w,2},accent);
        fill(v,(Rect){target.x,target.y,2,target.h},accent);
        fill(v,(Rect){target.x+target.w-2,target.y,2,target.h},accent);
    }
    soft_line(v,(Rect){0,h-v->bar,w,1});
    if (v->dragging>0 && v->dragging<t->count) {
        Rect divider=t->branches[v->dragging-1].divider;
        fill(v,divider,veil(v,60));
    }
    if (v->file_action && v->file_action!=ENTRY_FILTER) {
        static const char *captions[]={
            [ENTRY_FILE_IDLE]="",[ENTRY_FILE_CREATE]="New file",[ENTRY_FOLDER_CREATE]="New folder",
            [ENTRY_FILE_RENAME]="Rename to",[ENTRY_FILE_DELETE]="",[ENTRY_FILTER]="Filter",
            [ENTRY_CWD]="Working directory",[ENTRY_OPEN]="Open",[ENTRY_SAVE]="Save as",[ENTRY_MOVE]="Move to folder",
            [ENTRY_BOOKMARK_ADD]="Bookmark",[ENTRY_BOOKMARK_EDIT]="Change bookmark to", [ENTRY_LUA]="Lua", [ENTRY_COMMAND]=":"
        };
        const char *caption=captions[v->file_action];
        Rect row={PAD,h-v->bar,w-2*PAD,v->bar};
        ui_label(v,row.x,row,caption,tint(v,THEME_ROSE));
        int left=row.x+text_width(v,ui_font(v),caption)+PAD;
        int right=w-PAD-2;
        int width=text_width(v,v->font,v->entry_name);
        clip_to(v,(Rect){left,row.y,SDL_max(1,right-left+2),row.h});
        int line=TTF_GetFontHeight(v->font);
        int x=SDL_min(left,right-width), y=row.y+(row.h-line)/2;
        int caret=span_width(v,v->font,v->entry_name,v->entry_cursor);
        int anchor=span_width(v,v->font,v->entry_name,v->entry_anchor);
        // Long text stays right-aligned until the caret would leave the field.
        x=SDL_max(x,left-caret);
        fill(v,(Rect){x+SDL_min(caret,anchor),y,SDL_abs(caret-anchor),line},tint(v,THEME_SELECTION));
        label(v,x,y,v->entry_name,strlen(v->entry_name),tint(v,THEME_TEXT));
        fill(v,(Rect){x+caret,y,2,line},tint(v,THEME_ROSE));
        SDL_SetRenderClipRect(v->renderer,NULL);
    } else draw_status(v,&current->panels[t->focus],w,h);
    if (v->shell.editing || v->shell.visible) prompt(v,w,h);
    if (v->hover) draw_hover(v,w,h);
    if (v->completion.panel) draw_completion(v,w,h);
    if (v->search.mode) draw_search(v,w,h);
    if (v->popup.kind) draw_popup(v,w,h);
    if (v->file_action==ENTRY_FILTER) draw_filter(v,w,&current->panels[t->focus].explorer);
    if (v->dialog.count) draw_dialog(v,w,h);
    else if (*v->notice) draw_notice(v,w,h);
    SDL_RenderPresent(v->renderer);
    text_cache_frame(v->text);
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
            Rect content=pane_content(v,t->boxes[t->focus]);
            int row=(int)SDL_floorf((y-content.y)/v->height), col=(int)SDL_floorf((x-content.x)/v->cell);
            terminal_point(item->terminal,row,col,false);
        }
        return;
    }
    for (int i=0; i<t->count; i++) {
        Rect r = t->boxes[i];
        if (x<r.x || x>=r.x+r.w || y<r.y || y>=r.y+r.h) continue;
        t->focus = i;
        if (y<r.y+heading_height(v,r)) return;
        if (current->panels[i].kind==PANEL_TERMINAL) {
            Terminal *term=current->panels[i].terminal;
            Rect content=pane_content(v,r);
            int row=(int)SDL_floorf((y-content.y)/v->height), col=(int)SDL_floorf((x-content.x)/v->cell);
            term->dragging=true;
            terminal_point(term,row,col,true);
            return;
        }
        if (current->panels[i].kind!=PANEL_EDITOR) return;
        Editor *e=&current->panels[i].editor;
        Document *d=&e->doc;
        Pane *p = focused(e);
        size_t pos = p->top;
        Rect content=pane_content(v,r);
        int row=((int)y-content.y)/v->height;
        while (row-->0 && pos<d->length) pos = next_char(d,line_end(d,pos));
        int col=((int)x-content.x+v->cell/2)/v->cell;
        p->cursor = at_column(d,pos,p->left+SDL_max(col,0));
    }
}
