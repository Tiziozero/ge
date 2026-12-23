#include "terminal.h"
#include <ctype.h>
#include <limits.h>
#include <string.h>

static void enqueue(const char *data,size_t length,void *user) {
    Terminal *t=user;
    if (length>SIZE_MAX-t->queued) return;
    size_t need=t->queued+length;
    if (need>t->capacity) {
        size_t cap=need<4096 ? 4096 : need;
        if (cap<SIZE_MAX/2) cap*=2;
        char *next=SDL_realloc(t->queue,cap);
        if (!next) return;
        t->queue=next;
        t->capacity=cap;
    }
    memcpy(t->queue+t->queued,data,length);
    t->queued+=length;
}


// History: lines that scroll off the top of the screen are kept in a ring, oldest first.
static TermLine *history_line(const Terminal *t,int line) {
    return &t->history[(t->first+line)%t->limit];
}

static void blank(Terminal *t,VTermScreenCell *c) {
    SDL_zerop(c);
    c->width=1;
    vterm_state_get_default_colors(vterm_obtain_state(t->vt),&c->fg,&c->bg);
}

static bool empty_cell(const VTermScreenCell *c) {
    return (!c->chars[0] || c->chars[0]==' ') && VTERM_COLOR_IS_DEFAULT_BG(&c->bg) && !c->attrs.reverse;
}

// Lines are numbered from the oldest one kept, so dropping it moves every mark up one.
static void shift_marks(Terminal *t,int lines) {
    TermPos *marks[]={&t->cursor,&t->anchor,&t->end};
    for (size_t i=0;i<SDL_arraysize(marks);i++) marks[i]->line=SDL_max(0,marks[i]->line-lines);
}

static void drop_oldest(Terminal *t) {
    SDL_free(history_line(t,0)->cells);
    t->first=(t->first+1)%t->limit;
    t->kept--;
    shift_marks(t,1);
}

static int push_line(int cols,const VTermScreenCell *cells,void *user) {
    Terminal *t=user;
    if (t->limit<=0) return 0;
    int count=cols;
    while (count && empty_cell(&cells[count-1])) count--;
    TermCell *copy=count ? SDL_malloc((size_t)count*sizeof *copy) : NULL;
    if (count && !copy) return 0;
    for (int i=0;i<count;i++)
        copy[i]=(TermCell){cells[i].chars[0],cells[i].fg,cells[i].bg,cells[i].attrs.reverse,
                           (unsigned char)cells[i].width};
    if (t->kept==t->limit) drop_oldest(t);
    t->history[(t->first+t->kept)%t->limit]=(TermLine){copy,count};
    t->kept++;
    // While looking back, the view stays on the same text as new lines arrive.
    if (t->scroll>0 || t->browsing) t->scroll=SDL_min(t->scroll+1,t->kept);
    return 1;
}

// A taller screen takes back the newest history lines.
static int pop_line(int cols,VTermScreenCell *cells,void *user) {
    Terminal *t=user;
    if (!t->kept) return 0;
    TermLine *line=history_line(t,t->kept-1);
    for (int i=0;i<cols;i++) {
        blank(t,&cells[i]);
        if (i>=line->count) continue;
        cells[i].chars[0]=line->cells[i].ch;
        cells[i].width=(char)SDL_max(1,line->cells[i].width);
        cells[i].fg=line->cells[i].fg;
        cells[i].bg=line->cells[i].bg;
        cells[i].attrs.reverse=line->cells[i].reverse;
    }
    SDL_free(line->cells);
    t->kept--;
    if (t->scroll>0) t->scroll--;
    return 1;
}

static void free_history(Terminal *t) {
    for (int i=0;i<t->kept;i++) SDL_free(history_line(t,i)->cells);
    shift_marks(t,t->kept);
    t->kept=t->first=t->scroll=0;
}

// Programs clear the history with "clear" (it sends Escape [3J).
static int clear_history(void *user) {
    free_history(user);
    return 1;
}

// Keep up to this many lines, dropping the oldest when there are more.
void terminal_limit(Terminal *t,int lines) {
    if (lines==t->limit) return;
    TermLine *ring=lines>0 ? SDL_calloc((size_t)lines,sizeof *ring) : NULL;
    if (lines>0 && !ring) return;
    int keep=SDL_min(t->kept,SDL_max(lines,0)), dropped=t->kept-keep;
    for (int i=0;i<t->kept;i++) {
        TermLine *line=history_line(t,i);
        if (i<dropped) SDL_free(line->cells);
        else ring[i-dropped]=*line;
    }
    shift_marks(t,dropped);
    SDL_free(t->history);
    t->history=ring;
    t->limit=SDL_max(lines,0);
    t->first=0;
    t->kept=keep;
    t->scroll=SDL_min(t->scroll,keep);
}

Terminal *terminal_open(int cols,int rows,const char *dir) {
    Terminal *t=SDL_calloc(1,sizeof *t);
    if (!t) return NULL;
    t->start_dir=dir ? SDL_strdup(dir) : NULL;
    if (dir && !t->start_dir) { SDL_free(t); return NULL; }
    t->pty=pty_open(cols,rows,dir);
    if (!t->pty) { SDL_free(t->start_dir); SDL_free(t); return NULL; }
    t->cols=cols;
    t->rows=rows;
    t->vt=vterm_new(rows,cols);
    vterm_set_utf8(t->vt,1);
    vterm_output_set_callback(t->vt,enqueue,t);
    t->screen=vterm_obtain_screen(t->vt);
    static const VTermScreenCallbacks keep={.sb_pushline=push_line,.sb_popline=pop_line,.sb_clear=clear_history};
    vterm_screen_set_callbacks(t->screen,&keep,t);
    vterm_screen_enable_altscreen(t->screen,1);
    vterm_screen_reset(t->screen,1);
    return t;
}

void terminal_close(Terminal *t) {
    if (!t) return;
    pty_close(t->pty);
    SDL_free(t->start_dir);
    free_history(t);
    SDL_free(t->history);
    vterm_free(t->vt);
    SDL_free(t->queue);
    SDL_free(t);
}

void terminal_size(Terminal *t,int cols,int rows) {
    if (cols==t->cols && rows==t->rows) return;
    t->cols=cols;
    t->rows=rows;
    t->selected=false;
    t->dragging=false;
    vterm_set_size(t->vt,rows,cols);
    if (t->pty) pty_resize(t->pty,cols,rows);
}

bool terminal_poll(Terminal *t) {
    if (!t->pty) return false;
    if (t->offset<t->queued) {
        t->offset+=pty_send(t->pty,t->queue+t->offset,t->queued-t->offset);
        if (t->offset==t->queued) t->offset=t->queued=0;
    }
    bool changed=false;
    for (int i=0;i<16;i++) {
        char bytes[8192];
        int n=pty_receive(t->pty,bytes,sizeof bytes);
        if (!n) break;
        if (n<0) {
            pty_close(t->pty);
            t->pty=NULL;
            return true;
        }
        vterm_input_write(t->vt,bytes,(size_t)n);
        changed=true;
    }
    if (changed) vterm_screen_flush_damage(t->screen);
    return changed;
}

// Keys come as ge names them, such as "ctrl+shift+Left", and go to the shell as the bytes a
// terminal sends for them, so word jumps and deletes work the way the shell expects.
void terminal_input(Terminal *t,const char *key,bool text) {
    if (!t->pty) return;
    t->selected=false;
    t->scroll=0;
    if (text) {
        while (*key) vterm_keyboard_unichar(t->vt,SDL_StepUTF8(&key,NULL),VTERM_MOD_NONE);
        return;
    }
    static const struct { const char *prefix; VTermModifier mod; } mods[]={
        {"ctrl+",VTERM_MOD_CTRL},{"alt+",VTERM_MOD_ALT},{"shift+",VTERM_MOD_SHIFT}
    };
    VTermModifier mod=VTERM_MOD_NONE;
    for (size_t i=0;i<SDL_arraysize(mods);i++) {
        size_t n=strlen(mods[i].prefix);
        if (!strncmp(key,mods[i].prefix,n)) { mod|=mods[i].mod; key+=n; }
    }
    // Shells have no standard key for deleting a word. PowerShell reads ctrl+H, through
    // ConPTY, as ctrl+Backspace and ctrl+Delete as itself; bash, zsh and fish use alt+Backspace and alt+D.
    if (mod==VTERM_MOD_CTRL && (!strcmp(key,"Backspace") || !strcmp(key,"Delete"))) {
        bool back=key[0]=='B';
        if (t->readline) { enqueue(back ? "\x1b\x7f" : "\x1b" "d",2,t); return; }
        if (back) { enqueue("\x08",1,t); return; }
    }
    static const struct { const char *name; uint32_t c; } chars[]={
        {"Comma",','},{"Backslash",'\\'},{"Plus",'+'},{"Minus",'-'},{"Space",' '}
    };
    uint32_t c=0;
    for (size_t i=0;i<SDL_arraysize(chars);i++) if (!strcmp(key,chars[i].name)) c=chars[i].c;
    if (!c && key[0] && !key[1]) c=(unsigned char)key[0];
    if (c) {
        // ctrl works with letters and a few signs; anything else has no standard bytes.
        bool letter=c>='a' && c<='z';
        if ((mod & VTERM_MOD_CTRL) && !letter && !strchr("\\]^_ ",(int)c)) return;
        // Without ctrl, a held shift makes a letter capital: alt+shift+b sends Escape and B.
        if ((mod & VTERM_MOD_SHIFT) && !(mod & VTERM_MOD_CTRL) && letter) c-='a'-'A';
        vterm_keyboard_unichar(t->vt,c,mod);
        return;
    }
    static const struct { const char *name; VTermKey code; } keys[]={
        {"Return",VTERM_KEY_ENTER},{"Escape",VTERM_KEY_ESCAPE},{"Tab",VTERM_KEY_TAB},
        {"Backspace",VTERM_KEY_BACKSPACE},{"Delete",VTERM_KEY_DEL},
        {"Left",VTERM_KEY_LEFT},{"Right",VTERM_KEY_RIGHT},{"Up",VTERM_KEY_UP},
        {"Down",VTERM_KEY_DOWN},{"Home",VTERM_KEY_HOME},{"End",VTERM_KEY_END},
        {"PageUp",VTERM_KEY_PAGEUP},{"PageDown",VTERM_KEY_PAGEDOWN}
    };
    for (size_t i=0;i<SDL_arraysize(keys);i++)
        if (!strcmp(key,keys[i].name)) vterm_keyboard_key(t->vt,keys[i].code,mod);
}

// Cleans text in place before sending it.
void terminal_paste(Terminal *t,char *raw) {
    if (!t->pty) return;
    t->selected=false;
    t->scroll=0;
    vterm_keyboard_start_paste(t->vt);
    char *out=raw;
    for (char *p=raw;*p;p++) {
        if (*p=='\r' && p[1]=='\n') continue;
        if (*p==27) continue;
        *out++=*p=='\n' ? '\r' : *p;
    }
    enqueue(raw,(size_t)(out-raw),t);
    vterm_keyboard_end_paste(t->vt);
}


int terminal_top(const Terminal *t) {
    return t->kept-t->scroll;
}

// A cell anywhere in the history or on the screen. Past the end of a line it is blank.
void terminal_cell(Terminal *t,int line,int col,VTermScreenCell *out) {
    blank(t,out);
    if (line<0 || col<0) return;
    if (line<t->kept) {
        TermLine *l=history_line(t,line);
        if (col>=l->count) return;
        out->chars[0]=l->cells[col].ch;
        out->width=(char)SDL_max(1,l->cells[col].width);
        out->fg=l->cells[col].fg;
        out->bg=l->cells[col].bg;
        out->attrs.reverse=l->cells[col].reverse;
    } else if (line-t->kept<t->rows && col<t->cols)
        vterm_screen_get_cell(t->screen,(VTermPos){line-t->kept,col},out);
}

static uint32_t char_at(Terminal *t,int line,int col) {
    VTermScreenCell cell;
    terminal_cell(t,line,col,&cell);
    return cell.chars[0];
}

// Columns up to the last character that is not a space.
static int line_length(Terminal *t,int line) {
    int width=line<t->kept ? history_line(t,line)->count : t->cols;
    while (width>0) {
        uint32_t c=char_at(t,line,width-1);
        if (c && c!=' ') break;
        width--;
    }
    return width;
}

// The last line worth moving to: the shell's cursor, or text written below it.
static int last_line(Terminal *t) {
    VTermPos caret;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt),&caret);
    for (int row=t->rows-1;row>caret.row;row--)
        if (line_length(t,t->kept+row)) return t->kept+row;
    return t->kept+SDL_clamp(caret.row,0,t->rows-1);
}

static bool before(TermPos a,TermPos b) {
    return a.line<b.line || (a.line==b.line && a.col<b.col);
}

bool terminal_chosen(const Terminal *t,int line,int col) {
    if (!t->selected) return false;
    TermPos lo=before(t->end,t->anchor) ? t->end : t->anchor;
    TermPos hi=before(t->end,t->anchor) ? t->anchor : t->end;
    if (line<lo.line || line>hi.line) return false;
    if (t->whole) return true;
    return (line>lo.line || col>=lo.col) && (line<hi.line || col<=hi.col);
}

bool terminal_copy(Terminal *t) {
    if (!t->selected) return false;
    TermPos lo=before(t->end,t->anchor) ? t->end : t->anchor;
    TermPos hi=before(t->end,t->anchor) ? t->anchor : t->end;
    size_t capacity=1;
    for (int line=lo.line;line<=hi.line;line++) capacity+=4*(size_t)line_length(t,line)+1;
    char *buf=SDL_malloc(capacity), *out=buf;
    if (!buf) return false;
    for (int line=lo.line;line<=hi.line;line++) {
        if (line>lo.line) *out++='\n';
        int length=line_length(t,line);
        int from=t->whole || line>lo.line ? 0 : lo.col;
        int to=t->whole || line<hi.line ? length-1 : SDL_min(hi.col,length-1);
        for (int col=from;col<=to;col++) {
            uint32_t c=char_at(t,line,col);
            if (c==UINT32_MAX) continue; /* the right half of a wide character */
            out=SDL_UCS4ToUTF8(c ? c : ' ',out);
        }
    }
    *out=0;
    bool ok=SDL_SetClipboardText(buf);
    SDL_free(buf);
    return ok;
}

// Scrollback: move a cursor over the history and the screen with editing keys.

static void clamp_cursor(Terminal *t) {
    t->cursor.line=SDL_clamp(t->cursor.line,0,last_line(t));
    int length=SDL_min(line_length(t,t->cursor.line),t->cols);
    t->cursor.col=SDL_clamp(t->cursor.col,0,SDL_max(0,length-1));
}

static void set_top(Terminal *t,int top) {
    t->scroll=t->kept-SDL_clamp(top,0,t->kept);
}

// Scroll so the cursor shows, with margin lines around it, by the same rule as files and lists.
static void reveal(Terminal *t,int margin) {
    set_top(t,reveal_line(terminal_top(t),t->cursor.line,t->rows,margin,t->kept));
}

void terminal_browse(Terminal *t,bool on) {
    t->browsing=on;
    t->selected=false;
    t->found_len=0;
    if (!on) {
        t->scroll=0;
        return;
    }
    // Start at the shell's cursor, or in the middle of the view when scrolled back.
    VTermPos caret;
    vterm_state_get_cursorpos(vterm_obtain_state(t->vt),&caret);
    if (t->scroll) t->cursor=(TermPos){terminal_top(t)+t->rows/2,0};
    else t->cursor=(TermPos){t->kept+caret.row,caret.col};
    clamp_cursor(t);
    t->want=t->cursor.col;
}

// Words are letters, digits and underscores, or runs of other signs. Big words are split by spaces only.
static int kind(Terminal *t,TermPos p,bool big) {
    uint32_t c=char_at(t,p.line,p.col);
    if (!c || c==' ') return 0;
    if (big || c>=128) return 1;
    return isalnum((int)c) || c=='_' ? 1 : 2;
}

// Lines continue into the next one, the way text wraps on screen.
static bool step(Terminal *t,TermPos *p,bool forward) {
    if (forward) {
        if (p->col+1<t->cols) p->col++;
        else if (p->line<last_line(t)) *p=(TermPos){p->line+1,0};
        else return false;
    } else {
        if (p->col>0) p->col--;
        else if (p->line>0) *p=(TermPos){p->line-1,t->cols-1};
        else return false;
    }
    return true;
}

static void word_motion(Terminal *t,TermPos *p,Command cmd) {
    bool big=cmd==BIG_WORD || cmd==BIG_BACK || cmd==BIG_END;
    TermPos q;
    if (cmd==WORD_F || cmd==BIG_WORD || cmd==WORD_RIGHT) {
        int c=kind(t,*p,big);
        if (c) while (kind(t,*p,big)==c) if (!step(t,p,true)) return;
        while (!kind(t,*p,big)) if (!step(t,p,true)) return;
    } else if (cmd==WORD_END || cmd==BIG_END) {
        if (!step(t,p,true)) return;
        while (!kind(t,*p,big)) if (!step(t,p,true)) return;
        int c=kind(t,*p,big);
        for (q=*p; step(t,&q,true) && kind(t,q,big)==c; ) *p=q;
    } else {
        if (!step(t,p,false)) return;
        while (!kind(t,*p,big)) if (!step(t,p,false)) return;
        int c=kind(t,*p,big);
        for (q=*p; step(t,&q,false) && kind(t,q,big)==c; ) *p=q;
    }
}

static int first_text(Terminal *t,int line) {
    int length=line_length(t,line), col=0;
    while (col<length && char_at(t,line,col)==' ') col++;
    return col<length ? col : 0;
}

// Search everything the shell printed for query, starting just past the cursor and going round
// at the ends. A lower-case query ignores case. A match moves the cursor there and shows it.
bool terminal_find(Terminal *t,const char *query,bool back,int margin) {
    uint32_t want[256];
    int n=0;
    bool fold=true;
    for (const char *q=query; *q && n<256; ) {
        uint32_t c=SDL_StepUTF8(&q,NULL);
        if (c>='A' && c<='Z') fold=false;
        want[n++]=c;
    }
    t->found_len=0;
    if (!n) return false;
    if (fold) for (int k=0;k<n;k++) if (want[k]<128) want[k]=(uint32_t)tolower((int)want[k]);
    int lines=last_line(t)+1;
    TermPos from=t->cursor;
    for (int i=0;i<=lines;i++) {
        int line=back ? ((from.line-i)%lines+lines)%lines : (from.line+i)%lines;
        int length=line_length(t,line);
        // On the cursor's own line, only what lies past the cursor counts, until the search comes round.
        int lo=0, hi=length-n;
        if (i==0) { if (back) hi=SDL_min(hi,from.col-1); else lo=from.col+1; }
        if (i==lines) { if (back) lo=from.col; else hi=SDL_min(hi,from.col); }
        for (int k=0;k<=hi-lo;k++) {
            int col=back ? hi-k : lo+k, j=0;
            while (j<n) {
                uint32_t c=char_at(t,line,col+j);
                if (fold && c<128) c=(uint32_t)tolower((int)c);
                if (c!=want[j]) break;
                j++;
            }
            if (j<n) continue;
            t->cursor=t->found=(TermPos){line,col};
            t->want=col;
            t->found_len=n;
            if (t->selected) t->end=t->cursor;
            reveal(t,margin);
            return true;
        }
    }
    return false;
}

TermResult terminal_command(Terminal *t,Command cmd,unsigned count,int margin,bool center) {
    if (!t->browsing) return TERM_IGNORED;
    int times=count ? (int)SDL_min(count,100000u) : 1;
    int top=terminal_top(t), edge=SDL_clamp(margin,0,(t->rows-1)/2);
    TermPos at=t->cursor;
    bool vertical=false, half=false;
    switch (cmd) {
    case MOVE_LEFT: at.col-=times; break;
    case MOVE_RIGHT: at.col+=times; break;
    case MOVE_UP: case MOVE_DOWN:
        at.line+=cmd==MOVE_DOWN ? times : -times;
        at.col=t->want;
        vertical=true;
        break;
    case START: at.col=0; break;
    case LINE_TEXT: at.col=first_text(t,at.line); break;
    case SMART_HOME: at.col=at.col==first_text(t,at.line) ? 0 : first_text(t,at.line); break;
    case FINISH:
        at.col=INT_MAX;
        t->want=INT_MAX;
        vertical=true;
        break;
    case WORD_F: case BACK_WORD: case WORD_END: case BIG_WORD: case BIG_BACK: case BIG_END:
    case WORD_LEFT: case WORD_RIGHT:
        while (times--) word_motion(t,&at,cmd);
        break;
    case FIRST_LINE: case TOP_OF_FILE:
        at=(TermPos){cmd==FIRST_LINE && count ? times-1 : 0,0};
        break;
    case LAST_LINE: case END_OF_FILE:
        at=(TermPos){cmd==LAST_LINE && count ? times-1 : last_line(t),0};
        break;
    case SCREEN_TOP: at=(TermPos){top+(top>0 ? edge : 0),0}; break;
    case SCREEN_BOTTOM: at=(TermPos){top+t->rows-1-(top<t->kept ? edge : 0),0}; break;
    case HALF_DOWN: case HALF_UP:
        at.line+=SDL_max(t->rows/2,1)*times*(cmd==HALF_DOWN ? 1 : -1);
        at.col=t->want;
        vertical=half=true;
        break;
    case CENTER_VIEW:
        set_top(t,t->cursor.line-t->rows/2);
        return TERM_DONE;
    case SELECT_CHAR: case SELECT_LINE: {
        bool whole=cmd==SELECT_LINE;
        if (t->selected && t->whole==whole) t->selected=false;
        else {
            if (!t->selected) t->anchor=t->cursor;
            t->selected=true;
            t->whole=whole;
            t->end=t->cursor;
        }
        return TERM_DONE;
    }
    case YANK: case YANK_LINE: case COPY_OS: case CUT_OS: {
        // Without a selection, copy the line the cursor is on.
        if (!t->selected || cmd==YANK_LINE) {
            t->anchor=t->end=t->cursor;
            t->end.line+=times-1;
            t->whole=t->selected=true;
        }
        bool ok=terminal_copy(t);
        t->selected=false;
        return ok ? TERM_COPIED : TERM_COPY_FAILED;
    }
    case ESCAPE:
        if (t->selected) t->selected=false;
        else terminal_browse(t,false);
        return TERM_DONE;
    case ENTER_INSERT: case APPEND: case INDENT_INSERT: case END_INSERT:
        terminal_browse(t,false);
        return TERM_DONE;
    // n repeats the last search in its direction; N goes the other way.
    case FIND_NEXT: case FIND_PREV:
        if (!*t->query) return TERM_NOT_FOUND;
        for (int i=0;i<times;i++)
            if (!terminal_find(t,t->query,(cmd==FIND_PREV)!=t->backward,margin)) return TERM_NOT_FOUND;
        return TERM_DONE;
    default: return TERM_IGNORED;
    }
    int old=t->cursor.line;
    t->cursor=at;
    clamp_cursor(t);
    if (!vertical) t->want=t->cursor.col;
    if (t->selected) t->end=t->cursor;
    // Half pages put the cursor in the middle, or move the view as far as the cursor went.
    if (half && center) set_top(t,t->cursor.line-t->rows/2);
    else if (half) set_top(t,top+t->cursor.line-old);
    reveal(t,margin);
    return TERM_DONE;
}

// Positive lines scroll back. While browsing, the cursor stays margin lines inside the view.
void terminal_wheel(Terminal *t,int lines,int margin) {
    t->scroll=SDL_clamp(t->scroll+lines,0,t->kept);
    if (!t->browsing) return;
    t->cursor.line=line_in_view(t->cursor.line,terminal_top(t),t->rows,margin,t->kept);
    t->cursor.col=t->want;
    clamp_cursor(t);
    if (t->selected) t->end=t->cursor;
}

// A press starts a selection at a cell on screen; dragging extends it. While browsing it also moves the cursor.
void terminal_point(Terminal *t,int row,int col,bool press) {
    TermPos at={terminal_top(t)+SDL_clamp(row,0,t->rows-1),SDL_clamp(col,0,t->cols-1)};
    if (press) {
        t->anchor=at;
        t->selected=t->whole=false;
    } else t->selected=at.line!=t->anchor.line || at.col!=t->anchor.col;
    t->end=at;
    if (!t->browsing) return;
    t->cursor=at;
    clamp_cursor(t);
    t->want=t->cursor.col;
}
