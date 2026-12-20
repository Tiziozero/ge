#include "editor.h"
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

bool init_editor(Editor *e, const char *bytes, size_t length) {
    *e = (Editor){0};
    Document *d = &e->doc;
    if (length == SIZE_MAX || memchr(bytes, 0, length)) return false;
    d->capacity = length + 1;
    d->bytes = malloc(d->capacity);
    if (!d->bytes) return false;
    memcpy(d->bytes, bytes, length);
    d->bytes[length] = 0;
    d->length = length;
    d->crlf = strstr(d->bytes, "\r\n") != NULL;
    return true;
}

Pane *focused(Editor *e) {
    return &e->caret;
}

static bool continuation(char c) { return (c & 0xc0) == 0x80; }

size_t next_char(const Document *d, size_t pos) {
    if (pos == d->length) return pos;
    if (d->bytes[pos] == '\r' && d->bytes[pos+1] == '\n') return pos+2;
    do { pos++; } while (pos < d->length && continuation(d->bytes[pos]));
    return pos;
}

size_t previous(const Document *d, size_t pos) {
    if (!pos) return 0;
    do { pos--; } while (pos && continuation(d->bytes[pos]));
    if (pos && d->bytes[pos] == '\n' && d->bytes[pos-1] == '\r') pos--;
    return pos;
}

size_t line_start(const Document *d, size_t pos) {
    while (pos && d->bytes[pos-1] != '\n') pos--;
    return pos;
}

size_t line_end(const Document *d, size_t pos) {
    while (pos < d->length && d->bytes[pos] != '\n') pos++;
    if (pos < d->length && pos && d->bytes[pos-1] == '\r') pos--;
    return pos;
}

static int tab_width = 4;

void set_tab_width(int width) {
    tab_width = width < 1 ? 1 : width;
}

size_t tab_stop(size_t col) {
    return col + tab_width - col%tab_width;
}

int line_of(const Document *d, size_t pos) {
    int line = 0;
    for (const char *c = d->bytes; (c = memchr(c,'\n',(size_t)(d->bytes+pos-c))); c++) line++;
    return line;
}

size_t column(const Document *d, size_t pos) {
    size_t col = 0;
    for (size_t i = line_start(d,pos); i < pos; i = next_char(d,i))
        col = d->bytes[i] == '\t' ? tab_stop(col) : col+1;
    return col;
}

size_t at_column(const Document *d, size_t start, size_t col) {
    size_t end = line_end(d,start), x = 0;
    while (start < end && x < col) {
        x = d->bytes[start] == '\t' ? tab_stop(x) : x+1;
        if (x > col) break;
        start = next_char(d,start);
    }
    return start;
}

static bool apply(Editor *e, size_t first, size_t last, const char *text) {
    Document *d = &e->doc;
    size_t n = strlen(text);
    if (first == last && !n) return true;
    if (n >= SIZE_MAX - d->length) return false;
    size_t length = d->length - (last-first) + n;
    if (length >= d->capacity) {
        size_t capacity = length < SIZE_MAX/2 ? 2*length+1 : length+1;
        char *grown = realloc(d->bytes, capacity);
        if (!grown) return false;
        d->bytes = grown;
        d->capacity = capacity;
    }
    memmove(d->bytes+first+n, d->bytes+last, d->length-last+1);
    memcpy(d->bytes+first, text, n);
    d->length = length;
    d->dirty = true;
    d->changes++;
    if (first < d->edited_from) d->edited_from = first;
    Pane *p=focused(e);
    if (p->cursor > last) p->cursor = p->cursor - (last-first) + n;
    else if (p->cursor >= first) p->cursor = first+n;
    if (p->top > last) p->top = p->top - (last-first) + n;
    else if (p->top >= first) p->top = line_start(d,first);
    return true;
}

bool insert(Editor *e, const char *text) {
    size_t pos = focused(e)->cursor;
    return replace(e,pos,pos,text);
}

void action(Editor *e, Action key) {
    Pane *p = focused(e);
    Document *d = &e->doc;
    size_t pos = p->cursor, start, end;
    switch (key) {
    case LEFT: p->cursor = previous(d,pos); break;
    case RIGHT: p->cursor = next_char(d,pos); break;
    case HOME: p->cursor = line_start(d,pos); break;
    case END: p->cursor = line_end(d,pos); break;
    case UP:
        start = line_start(d,pos);
        if (start) p->cursor = at_column(d,line_start(d,start-1),column(d,pos));
        break;
    case DOWN:
        end = line_end(d,pos);
        if (end < d->length) p->cursor = at_column(d,next_char(d,end),column(d,pos));
        break;
    case BACKSPACE: replace(e,previous(d,pos),pos,""); break;
    case DELETE_NEXT: replace(e,pos,next_char(d,pos),""); break;
    }
}

// Leaves index panes. Internal nodes start at MAX_PANES.
static int *parent_slot(Tab *t, int node) {
    if (t->root==node) return &t->root;
    for (int i=0; i<t->count-1; i++) {
        if (t->branches[i].first==node) return &t->branches[i].first;
        if (t->branches[i].second==node) return &t->branches[i].second;
    }
    return NULL;
}

bool split(Tab *t, bool stacked) {
    if (t->count==MAX_PANES) return false;
    int index=t->count-1;
    *parent_slot(t,t->focus)=MAX_PANES+index;
    t->branches[index]=(Branch){.first=t->focus,.second=t->count,.stacked=stacked,.ratio=0.5f};
    t->focus=t->count++;
    return true;
}

void close_pane(Tab *t) {
    if (t->count<2) return;
    int removed=t->focus;
    int parent=0;
    while (t->branches[parent].first!=removed && t->branches[parent].second!=removed) parent++;
    Branch b=t->branches[parent];
    int sibling=b.first==removed ? b.second : b.first;
    *parent_slot(t,MAX_PANES+parent)=sibling;
    while (sibling>=MAX_PANES) sibling=t->branches[sibling-MAX_PANES].first;
    t->branches[parent]=(Branch){.first=-1,.second=-1};
    int last=t->count-2;
    if (parent!=last) {
        *parent_slot(t,MAX_PANES+last)=MAX_PANES+parent;
        t->branches[parent]=t->branches[last];
    }
    t->count--;
    if (removed!=t->count) {
        *parent_slot(t,t->count)=removed;
    }
    t->focus=sibling==t->count ? removed : sibling;
}

static int min_span(const Tab *t,int id,bool vertical) {
    if (id<MAX_PANES) return vertical ? 58 : 74;
    const Branch *b=&t->branches[id-MAX_PANES];
    int a=min_span(t,b->first,vertical);
    int c=min_span(t,b->second,vertical);
    if (vertical==b->stacked) return a+c+1;
    return a>c ? a : c;
}

static int split_at(const Tab *t,const Branch *b,int span,int wanted) {
    if (span<=0) return 0;
    int low=min_span(t,b->first,b->stacked);
    int high=min_span(t,b->second,b->stacked);
    if (span<low+high) return span*low/(low+high);
    if (wanted<low) return low;
    if (wanted>span-high) return span-high;
    return wanted;
}

void drag_divider(Tab *t,int index,int position) {
    Branch *b=&t->branches[index];
    int span=(b->stacked ? b->area.h : b->area.w)-1;
    if (span>0) b->ratio=(float)split_at(t,b,span,position)/span;
}

static void place(Tab *t, int id, Rect area) {
    if (id<MAX_PANES) {
        t->boxes[id]=area;
        return;
    }
    Branch *b=&t->branches[id-MAX_PANES];
    b->area=b->divider=area;
    int span=(b->stacked ? area.h : area.w)-1;
    int offset=split_at(t,b,span,(int)(span*b->ratio+0.5f));
    Rect first=area, second=area;
    if (b->stacked) {
        first.h=offset;
        b->divider.y+=first.h;
        b->divider.h=1;
        second.y+=first.h+1;
        second.h-=first.h+1;
    } else {
        first.w=offset;
        b->divider.x+=first.w;
        b->divider.w=1;
        second.x+=first.w+1;
        second.w-=first.w+1;
    }
    place(t,b->first,first);
    place(t,b->second,second);
}

void layout(Tab *t, Rect area) {
    place(t,t->root,area);
}

void focus_direction(Tab *t, Action dir) {
    Rect a=t->boxes[t->focus];
    int best=-1, distance=0;
    for (int i=0; i<t->count; i++) {
        Rect b=t->boxes[i];
        bool horizontal=dir==LEFT || dir==RIGHT;
        if (dir==LEFT && b.x+b.w+1!=a.x) continue;
        if (dir==RIGHT && a.x+a.w+1!=b.x) continue;
        if (dir==UP && b.y+b.h+1!=a.y) continue;
        if (dir==DOWN && a.y+a.h+1!=b.y) continue;
        int x=horizontal ? a.y : a.x, y=horizontal ? b.y : b.x;
        int w=horizontal ? a.h : a.w, h=horizontal ? b.h : b.w;
        if (x+w<=y || y+h<=x) continue;
        int delta=abs((2*x+w)-(2*y+h));
        if (best<0 || delta<distance) { best=i; distance=delta; }
    }
    if (best>=0) t->focus=best;
}

static size_t shift_lines(Document *d, size_t pos, int amount) {
    while (amount<0 && pos) { pos=line_start(d,pos-1); amount++; }
    while (amount>0) {
        size_t end=line_end(d,pos);
        if (end==d->length) break;
        pos=next_char(d,end);
        amount--;
    }
    return pos;
}

void half_page(Editor *e, int rows, bool down) {
    Pane *p=focused(e);
    Document *d=&e->doc;
    int step=rows>1 ? rows/2 : 1;
    if (!down) step=-step;
    size_t target=shift_lines(d,line_start(d,p->cursor),step);
    p->cursor=at_column(d,target,column(d,p->cursor));
    p->top=shift_lines(d,p->top,step);
}

// Scroll so the cursor shows, with margin lines kept above and below it where the file has them.
void reveal_cursor(const Document *d, Pane *p, int rows, size_t cols, int margin) {
    size_t col = column(d,p->cursor);
    if (col < p->left) p->left = col;
    if (col >= p->left+cols) p->left = col-cols+1;
    if (margin > (rows-1)/2) margin = (rows-1)/2;
    if (margin < 0) margin = 0;
    size_t line = line_start(d,p->cursor), highest = line;
    for (int i=0; i<margin && highest; i++) highest = line_start(d,highest-1);
    if (highest < p->top) p->top = highest;
    // Near the end of the file there are fewer lines to keep below the cursor.
    int below = 0;
    for (size_t at=line; below<margin; below++) {
        size_t end = line_end(d,at);
        if (end >= d->length) break;
        at = next_char(d,end);
    }
    size_t lowest = line;
    for (int i=0; i<rows-1-below && lowest>p->top; i++) lowest = line_start(d,lowest-1);
    if (lowest > p->top) p->top = lowest;
}

// Put the cursor's line in the middle of the pane.
void center_cursor(const Document *d, Pane *p, int rows) {
    size_t top = line_start(d,p->cursor);
    for (int i=rows/2; i>0 && top; i--) top = line_start(d,top-1);
    p->top = top;
}

// Each edit stores just its changed bytes. An Insert session shares one group.
struct Edit {
    Edit *parent, *child, *sibling, *allocated;
    size_t offset, removed, added, cursor;
    bool joined;
    char bytes[];
};

void destroy_editor(Editor *e) {
    while (e->allocated) {
        Edit *edit=e->allocated;
        e->allocated=edit->allocated;
        free(edit);
    }
    free(e->reg);
    free(e->doc.bytes);
    *e=(Editor){0};
}

bool replace(Editor *e, size_t first, size_t last, const char *text) {
    size_t removed=last-first, added=strlen(text);
    if (!removed && !added) return true;
    if (removed>SIZE_MAX-sizeof(Edit)-2 || added>SIZE_MAX-sizeof(Edit)-2-removed) return false;
    Edit *edit=malloc(sizeof(Edit)+removed+added+2);
    if (!edit) return false;
    edit->parent=e->current;
    edit->child=NULL;
    edit->joined=e->joining && e->current;
    edit->offset=first;
    edit->cursor=focused(e)->cursor;
    edit->removed=removed;
    edit->added=added;
    memcpy(edit->bytes,e->doc.bytes+first,removed);
    edit->bytes[removed]=0;
    memcpy(edit->bytes+removed+1,text,added+1);
    if (!apply(e,first,last,text)) {
        free(edit);
        return false;
    }
    Edit **children=e->current ? &e->current->child : &e->roots;
    edit->sibling=*children;
    *children=edit;
    edit->allocated=e->allocated;
    e->allocated=e->current=edit;
    e->joining=true;
    return true;
}

void history_step(Editor *e, bool redo, bool alternate) {
    Edit **children=e->current ? &e->current->child : &e->roots;
    Edit *edit=redo ? *children : e->current;
    if (!edit) return;
    if (alternate && redo && edit->sibling) {
        // Rotate siblings so the chosen branch becomes the default.
        Edit *tail=edit;
        while (tail->sibling) tail=tail->sibling;
        *children=edit->sibling;
        tail->sibling=edit;
        edit->sibling=NULL;
        edit=*children;
    }
    // The buffer never shrinks, so replay needs no allocation.
    do {
        size_t pos=edit->offset;
        if (redo) {
            apply(e,pos,pos+edit->removed,edit->bytes+edit->removed+1);
            focused(e)->cursor=pos+edit->added;
            e->current=edit;
            edit=edit->child;
            if (!edit || !edit->joined) break;
        } else {
            apply(e,pos,pos+edit->added,edit->bytes);
            focused(e)->cursor=edit->cursor;
            e->current=edit->parent;
            if (!edit->joined) break;
            edit=edit->parent;
        }
    } while (edit);
    e->joining=false;
    e->doc.dirty=e->current!=e->saved;
}

// Whether a character starts at pos, as next_char and previous step: not inside a UTF-8 sequence,
// nor on the \n of a \r\n pair.
static bool char_start(const Document *d, size_t pos) {
    unsigned char c=(unsigned char)d->bytes[pos];
    return !continuation((char)c) && !(c=='\n' && pos && d->bytes[pos-1]=='\r');
}

// The first match at or after from and at or before last, or SIZE_MAX. memchr finds each
// candidate first byte, which is far quicker than comparing at every position.
static size_t match_forward(const Document *d, const char *query, size_t len, size_t from, size_t last) {
    if (last>d->length-len) last=d->length-len;
    while (from<=last) {
        const char *hit=memchr(d->bytes+from,query[0],last-from+1);
        if (!hit) return SIZE_MAX;
        size_t pos=(size_t)(hit-d->bytes);
        if (!memcmp(hit,query,len) && char_start(d,pos)) return pos;
        from=pos+1;
    }
    return SIZE_MAX;
}

// The last match at or before from and at or after first, or SIZE_MAX.
static size_t match_backward(const Document *d, const char *query, size_t len, size_t from, size_t first) {
    if (from>d->length-len) from=d->length-len;
    for (size_t pos=from; pos>=first && pos!=SIZE_MAX; pos--) {
        if (d->bytes[pos]==query[0] && !memcmp(d->bytes+pos,query,len) && char_start(d,pos)) return pos;
        if (!pos) break;
    }
    return SIZE_MAX;
}

// Search from the cursor, going round the end of the file and back to the cursor itself.
// inclusive lets a match at the cursor count first.
bool find_match(Editor *e, const char *query, bool reverse, bool inclusive) {
    size_t len=strlen(query);
    Document *d=&e->doc;
    if (!len || len>d->length) return false;
    size_t cursor=e->caret.cursor, found;
    if (!reverse) {
        size_t start=inclusive ? cursor : cursor==d->length ? 0 : next_char(d,cursor);
        found=match_forward(d,query,len,start,d->length);
        if (found==SIZE_MAX && start>0) found=match_forward(d,query,len,0,cursor<start-1 ? cursor : start-1);
    } else {
        size_t start=inclusive ? cursor : cursor ? previous(d,cursor) : d->length;
        found=match_backward(d,query,len,start,0);
        if (found==SIZE_MAX) found=match_backward(d,query,len,d->length,start<d->length ? start+1 : d->length);
    }
    if (found==SIZE_MAX) return false;
    e->caret.cursor=found;
    return true;
}

void resize_pane(Tab *t, bool vertical, int pixels) {
    int node=t->focus;
    while (node!=t->root) {
        int parent=0;
        while (t->branches[parent].first!=node && t->branches[parent].second!=node) parent++;
        Branch *b=&t->branches[parent];
        if (b->stacked==vertical) {
            int offset=vertical ? b->divider.y-b->area.y : b->divider.x-b->area.x;
            drag_divider(t,parent,offset+(b->first==node ? pixels : -pixels));
            return;
        }
        node=MAX_PANES+parent;
    }
}

int pane_at(const Tab *tab,int x,int y) {
    for (int i=0;i<tab->count;i++) {
        Rect r=tab->boxes[i];
        if (x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h) return i;
    }
    return -1;
}

// Exchange the leaves so focus, registers and live processes stay with their panels.
void swap_panes(Tab *tab,int first,int second) {
    if (first==second || first<0 || second<0 || first>=tab->count || second>=tab->count) return;
    int *a=parent_slot(tab,first);
    int *b=parent_slot(tab,second);
    *a=second;
    *b=first;
    Rect old=tab->boxes[first];
    tab->boxes[first]=tab->boxes[second];
    tab->boxes[second]=old;
}

void move_pane(Tab *tab,Action direction) {
    int first=tab->focus;
    focus_direction(tab,direction);
    swap_panes(tab,first,tab->focus);
    tab->focus=first;
}

// Views over numbered lines, such as lists and the terminal, share these rules with files.
// The top line that shows line with margin rows around it, where there are rows to keep.
int reveal_line(int top, int line, int rows, int margin, int max_top) {
    margin = margin < 0 ? 0 : margin > (rows-1)/2 ? (rows-1)/2 : margin;
    if (line-margin < top) top = line-margin;
    if (line+margin > top+rows-1) top = line+margin-rows+1;
    return top < 0 ? 0 : top > max_top ? max_top : top;
}

// After the view moves on its own, as with the mouse wheel, the line nearest to line that
// sits margin rows inside it. Edges of the whole text need no margin.
int line_in_view(int line, int top, int rows, int margin, int max_top) {
    margin = margin < 0 ? 0 : margin > (rows-1)/2 ? (rows-1)/2 : margin;
    int highest = top + (top > 0 ? margin : 0);
    int lowest = top + rows-1 - (top < max_top ? margin : 0);
    if (lowest < highest) lowest = highest;
    return line < highest ? highest : line > lowest ? lowest : line;
}

// Scroll a file by lines (down when positive), keeping the cursor margin rows inside the view.
void scroll_view(Editor *e, int lines, int rows, int margin) {
    Pane *p=focused(e);
    Document *d=&e->doc;
    p->top=shift_lines(d,p->top,lines);
    margin = margin < 0 ? 0 : margin > (rows-1)/2 ? (rows-1)/2 : margin;
    size_t first=shift_lines(d,p->top,p->top ? margin : 0);
    size_t bottom=shift_lines(d,p->top,rows-1);
    bool more=line_end(d,bottom)<d->length;
    size_t last=shift_lines(d,p->top,rows-1-(more ? margin : 0));
    if (last<first) last=first;
    size_t line=line_start(d,p->cursor), col=column(d,p->cursor);
    if (line<first) p->cursor=at_column(d,first,col);
    else if (line>last) p->cursor=at_column(d,last,col);
}

// Fill the register that y and p use, as copying from a terminal does.
bool set_register(Editor *e, const char *text, bool linewise) {
    size_t n=strlen(text);
    char *copy=malloc(n+1);
    if (!copy) return false;
    memcpy(copy,text,n+1);
    free(e->reg);
    e->reg=copy;
    e->linewise=linewise;
    return true;
}

// The byte at a 0-based line and byte column, kept within the line.
size_t offset_at(const Document *d, int line, int col) {
    size_t at=0;
    for (int i=0; i<line; i++) {
        const char *next=memchr(d->bytes+at,'\n',d->length-at);
        if (!next) break;
        at=(size_t)(next-d->bytes)+1;
    }
    size_t end=line_end(d,at);
    return col<0 ? at : at+(size_t)col<end ? at+(size_t)col : end;
}
