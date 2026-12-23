#include "modal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

int lookup_ref;

Command lookup(const Keymap *map, Scope scope, Mode mode, const char *key) {
    if (mode==LINES) mode=VISUAL;
    int best=-1, ref=0;
    Command command=NONE;
    for (int i=0;i<map->count;i++) {
        const Binding *b=&map->entries[i];
        if ((b->scope!=scope && b->scope!=S_GLOBAL) || (b->mode!=mode && b->mode!=ANY) ||
            strcmp(key,b->key)) continue;
        int rank=2*(b->scope==scope)+(b->mode==mode);
        if (rank>best) { best=rank; command=b->command; ref=b->ref; }
    }
    if (command==RUN_LUA) lookup_ref=ref;
    return command;
}

void normalize(Modal *m, Editor *e) {
    Pane *p = focused(e);
    Document *d = &e->doc;
    if (m->mode!=INSERT && p->cursor>line_start(d,p->cursor)
        && p->cursor==line_end(d,p->cursor)) p->cursor=previous(d,p->cursor);
}

void selection(const Modal *m, Editor *e, size_t *lo, size_t *hi) {
    size_t pos=focused(e)->cursor;
    *lo = *hi = pos;
    if (m->mode!=VISUAL && m->mode!=LINES) return;
    *lo = pos<m->anchor ? pos : m->anchor;
    *hi = pos>m->anchor ? pos : m->anchor;
    if (m->mode==LINES) {
        *lo=line_start(&e->doc,*lo);
        *hi=line_end(&e->doc,*hi);
    }
    *hi=next_char(&e->doc,*hi);
}

// Big words are split only by spaces.
static int kind(unsigned char c, bool big) {
    if (isspace(c)) return 0;
    if (big) return 1;
    return isalnum(c) || c=='_' || c>=128 ? 1 : 2;
}

static size_t word_motion(Document *d, size_t pos, bool back, bool big) {
    if (back) {
        while (pos && !kind(d->bytes[previous(d,pos)],big)) pos=previous(d,pos);
        if (!pos) return 0;
        int cls=kind(d->bytes[previous(d,pos)],big);
        while (pos && kind(d->bytes[previous(d,pos)],big)==cls) pos=previous(d,pos);
    } else {
        int cls=kind(d->bytes[pos],big);
        while (pos<d->length && kind(d->bytes[pos],big)==cls) pos=next_char(d,pos);
        while (pos<d->length && !kind(d->bytes[pos],big)) pos=next_char(d,pos);
    }
    return pos;
}

// From pos in a single line of text, the edge of the word before or after it, past any spaces first.
size_t word_edge(const char *s, size_t length, size_t pos, bool back) {
    if (back) {
        while (pos && !kind((unsigned char)s[pos-1],false)) pos--;
        if (!pos) return 0;
        int cls=kind((unsigned char)s[pos-1],false);
        while (pos && kind((unsigned char)s[pos-1],false)==cls) pos--;
    } else {
        while (pos<length && !kind((unsigned char)s[pos],false)) pos++;
        if (pos==length) return length;
        int cls=kind((unsigned char)s[pos],false);
        while (pos<length && kind((unsigned char)s[pos],false)==cls) pos++;
    }
    return pos;
}

// One-line text fields: the search, command, name and filter boxes all edit through this.
// A selection between anchor and cursor is replaced by typing and removed by deleting.
// Returns 1 when the text changed, 0 when only the cursor moved, -1 for keys it does not handle.
int edit_line(char *text, size_t capacity, size_t *cursor, size_t *anchor, const char *typed, Command cmd) {
    size_t len=strlen(text);
    size_t lo=*cursor<*anchor ? *cursor : *anchor, hi=*cursor<*anchor ? *anchor : *cursor;
    if (hi>len) lo=hi=len;
    size_t before=lo, after=hi;
    if (before) do { before--; } while (before && (text[before]&0xc0)==0x80);
    if (after<len) do { after++; } while ((text[after]&0xc0)==0x80);
    size_t from=lo, to=hi;
    const char *insert="";
    if (typed) {
        // Text that does not fit is left out rather than cut through a character.
        if (strlen(typed)>=capacity-(len-(hi-lo))) return -1;
        insert=typed;
    } else {
        switch (cmd) {
    // Moving off a selection first collapses it to that side.
    case MOVE_LEFT: *cursor=*anchor=lo<hi ? lo : before; return 0;
    case MOVE_RIGHT: *cursor=*anchor=lo<hi ? hi : after; return 0;
    case START: case SMART_HOME: case LINE_TEXT: *cursor=*anchor=0; return 0;
    case FINISH: *cursor=*anchor=len; return 0;
    case WORD_LEFT: *cursor=*anchor=word_edge(text,len,lo,true); return 0;
    case WORD_RIGHT: *cursor=*anchor=word_edge(text,len,hi,false); return 0;
    case ERASE: if (lo==hi) from=before; break;
    case REMOVE_NEXT: if (lo==hi) to=after; break;
    case ERASE_WORD: if (lo==hi) from=word_edge(text,len,lo,true); break;
    case REMOVE_WORD: if (lo==hi) to=word_edge(text,len,hi,false); break;
    case ERASE_LINE: from=0; break;
    default: return -1;
        }
    }
    size_t n=strlen(insert);
    if (from==to && !n) return 0;
    memmove(text+from+n,text+to,len-to+1);
    memcpy(text+from,insert,n);
    *cursor=*anchor=from+n;
    return 1;
}

// The same within the document. At either end of a line, the step is to the neighbouring line.
static size_t line_word_edge(const Document *d, size_t pos, bool back) {
    size_t start=line_start(d,pos), end=line_end(d,pos);
    if (back && pos==start) return previous(d,pos);
    if (!back && pos>=end) return next_char(d,end);
    return start+word_edge(d->bytes+start,end-start,pos-start,back);
}

// Spaces and tabs at the start of the line, up to pos.
static size_t indent_end(const Document *d, size_t pos) {
    size_t at=line_start(d,pos);
    while (at<pos && (d->bytes[at]==' ' || d->bytes[at]=='\t')) at++;
    return at;
}

static void move(Editor *e, Command cmd, bool inserting) {
    Pane *p=focused(e);
    Document *d=&e->doc;
    switch (cmd) {
    case MOVE_LEFT:
        if (inserting || p->cursor>line_start(d,p->cursor)) action(e,LEFT);
        break;
    case MOVE_RIGHT:
        if (inserting || p->cursor<line_end(d,p->cursor)) action(e,RIGHT);
        break;
    case MOVE_UP: action(e,UP); break;
    case MOVE_DOWN: {
        // The empty line after a final newline is only for typing.
        size_t next=next_char(d,line_end(d,p->cursor));
        if (inserting || next<d->length || !d->length || d->bytes[d->length-1]!='\n') action(e,DOWN);
        break;
    }
    case START: action(e,HOME); break;
    case FINISH: action(e,END); break;
    case WORD_F: case BACK_WORD: p->cursor=word_motion(d,p->cursor,cmd==BACK_WORD,false); break;
    case BIG_WORD: case BIG_BACK: p->cursor=word_motion(d,p->cursor,cmd==BIG_BACK,true); break;
    default: break;
    }
}

static bool remember(Editor *e, size_t lo, size_t hi, bool lines) {
    if (lo==hi && !lines) return true;
    char *copy=malloc(hi-lo+1);
    if (!copy) return false;
    memcpy(copy,e->doc.bytes+lo,hi-lo);
    copy[hi-lo]=0;
    free(e->reg);
    e->reg=copy;
    e->linewise=lines;
    return true;
}

static bool put(Modal *m, Editor *e, bool after, unsigned count) {
    if (!e->reg) return true;
    Document *d=&e->doc;
    Pane *p=focused(e);
    size_t lo,hi;
    selection(m,e,&lo,&hi);
    bool visual=m->mode==VISUAL || m->mode==LINES;
    const char *nl=d->crlf ? "\r\n" : "\n";
    size_t sep=strlen(nl), n=strlen(e->reg);
    bool prefix=false, suffix=false;
    if (!visual && e->linewise) {
        lo=hi=after ? line_end(d,lo) : line_start(d,lo);
        prefix=after;
        suffix=!after;
    } else if (!visual && after && lo<line_end(d,lo)) {
        lo=hi=next_char(d,lo);
    } else if (m->mode==LINES) {
        suffix=hi>lo && d->bytes[hi-1]=='\n';
    } else if (visual && e->linewise) {
        prefix=lo>line_start(d,lo);
        suffix=hi<d->length && d->bytes[hi]!='\n' && d->bytes[hi]!='\r';
    }
    if (n>(SIZE_MAX-2*sep-1)/count-sep) return false;
    char *text=malloc((n+sep)*count+2*sep+1);
    if (!text) return false;
    char *out=text;
    if (prefix) { memcpy(out,nl,sep); out+=sep; }
    for (unsigned i=0; i<count; i++) {
        if (i && e->linewise) { memcpy(out,nl,sep); out+=sep; }
        memcpy(out,e->reg,n);
        out+=n;
    }
    if (suffix) { memcpy(out,nl,sep); out+=sep; }
    *out=0;
    bool ok=replace(e,lo,hi,text);
    if (ok) {
        p->cursor=lo+(prefix ? sep : 0);
        if (!e->linewise && out>text) p->cursor=previous(d,lo+(size_t)(out-text));
        m->mode=NORMAL;
        normalize(m,e);
    }
    free(text);
    return ok;
}

static size_t word_end(Document *d, size_t pos, bool big) {
    size_t at=next_char(d,pos);
    while (at<d->length && !kind(d->bytes[at],big)) at=next_char(d,at);
    if (at==d->length) return d->length ? previous(d,at) : 0;
    int cls=kind(d->bytes[at],big);
    while (next_char(d,at)<d->length && kind(d->bytes[next_char(d,at)],big)==cls)
        at=next_char(d,at);
    return at;
}

// The word under the cursor, or the next one on its line. Returns its start, with end equal if none.
size_t word_at(const Document *d, size_t pos, size_t *end) {
    size_t limit=line_end(d,pos);
    while (pos<limit && kind(d->bytes[pos],false)!=1) pos++;
    while (pos && pos<limit && kind(d->bytes[pos-1],false)==1) pos--;
    *end=pos;
    while (*end<limit && kind(d->bytes[*end],false)==1) (*end)++;
    return pos;
}

// Go to the first or next place the word under the cursor appears, and search for it from there.
static bool find_word(Editor *e, size_t *pos, bool next) {
    const Document *d=&e->doc;
    size_t end, start=word_at(d,*pos,&end), n=end-start;
    if (!n) return false;
    size_t at=next ? end : 0;
    for (size_t seen=0; seen<=d->length; seen++, at=at<d->length ? at+1 : 0) {
        if (at+n>d->length || memcmp(d->bytes+at,d->bytes+start,n) || (at && kind(d->bytes[at-1],false)==1) ||
            kind(d->bytes[at+n],false)==1) continue;
        if (n<sizeof e->query) {
            memcpy(e->query,d->bytes+start,n);
            e->query[n]=0;
            e->backward=false;
        }
        *pos=at;
        return true;
    }
    return false;
}

static size_t paragraph(const Document *d, size_t pos, bool up) {
    bool text=line_end(d,pos)>line_start(d,pos);
    pos=line_start(d,pos);
    while (up ? pos>0 : pos<d->length) {
        pos=up ? line_start(d,pos-1) : next_char(d,line_end(d,pos));
        bool blank=line_end(d,pos)==pos;
        if (blank && text) return pos;
        text=text || !blank;
    }
    return pos;
}

// The lines touched by the selection, or count lines from the cursor. End excludes the last line break.
static void line_range(const Document *d, size_t lo, size_t last, unsigned count, size_t *start, size_t *end) {
    *start=line_start(d,lo);
    *end=line_end(d,last);
    while (--count && next_char(d,*end)<d->length) *end=line_end(d,next_char(d,*end));
}

static bool swap_case(Modal *m, Editor *e, size_t lo, size_t hi) {
    char *text=malloc(hi-lo+1);
    if (!text) return false;
    for (size_t i=0;i<hi-lo;i++) {
        unsigned char c=(unsigned char)e->doc.bytes[lo+i];
        text[i]=(char)(c>=128 ? c : isupper(c) ? tolower(c) : toupper(c));
    }
    text[hi-lo]=0;
    bool ok=replace(e,lo,hi,text);
    free(text);
    focused(e)->cursor=m->mode==NORMAL ? hi : lo;
    m->mode=NORMAL;
    normalize(m,e);
    return ok;
}

static const char indent_unit[]="    ";
enum { INDENT_WIDTH=sizeof indent_unit-1 };

static bool opener(char c) { return c=='{' || c=='(' || c=='['; }
static bool closer(char c) { return c=='}' || c==')' || c==']'; }

static bool starts_with(const Document *d, size_t at, size_t end, const char *text) {
    size_t n=strlen(text);
    return n && end-at>=n && !memcmp(d->bytes+at,text,n);
}

// Find text at or after at, before end. Returns end when it is not there.
static size_t find_text(const Document *d, size_t at, size_t end, const char *text) {
    size_t n=strlen(text);
    if (!n || at>end) return end;
    while (end-at>=n) {
        const char *hit=memchr(d->bytes+at,text[0],end-at-n+1);
        if (!hit) break;
        at=(size_t)(hit-d->bytes);
        if (!memcmp(hit,text,n)) return at;
        at++;
    }
    return end;
}

// The indent is a count: one level for each ( [ { opened and not yet closed before pos, never below
// zero. Brackets inside strings and comments do not count, going by the file's highlighting rules.
// HTML only treats quotes as strings inside tags, so there quotes are left alone and only
// comments are skipped. Without rules every bracket counts.
size_t bracket_depth(const Document *d, const Syntax *s, size_t pos) {
    const char *b=d->bytes;
    size_t depth=0, at=0;
    if (pos>d->length) pos=d->length;
    // The bytes that can start a bracket, string or comment. Every other byte is stepped over.
    bool special[256]={0};
    special['(']=special['[']=special['{']=special[')']=special[']']=special['}']=true;
    if (s) {
        special[(unsigned char)s->block_open[0]]=special[(unsigned char)s->line_comment[0]]=true;
        for (int i=0;i<s->long_count;i++) special[(unsigned char)s->long_open[i][0]]=true;
        for (const char *q=s->quotes; !s->markup && *q; q++) special[(unsigned char)*q]=true;
        special[0]=false;
    }
    while (at<pos) {
        while (at<pos && !special[(unsigned char)b[at]]) at++;
        if (at==pos) break;
        char c=b[at];
        // Comments and strings come first: Lua's [[ opens a string, not two brackets.
        if (s) {
            if (*s->block_open && starts_with(d,at,pos,s->block_open)) {
                size_t close=find_text(d,at+strlen(s->block_open),d->length,s->block_close);
                if (close==d->length) return depth; /* the comment is still open at pos */
                at=close+strlen(s->block_close);
                continue;
            }
            if (*s->line_comment && starts_with(d,at,pos,s->line_comment)) {
                const char *nl=memchr(b+at,'\n',pos-at);
                if (!nl) return depth;
                at=(size_t)(nl-b)+1;
                continue;
            }
            bool long_string=false;
            for (int i=0;i<s->long_count && !long_string;i++) {
                if (!starts_with(d,at,pos,s->long_open[i])) continue;
                size_t close=find_text(d,at+strlen(s->long_open[i]),d->length,s->long_close[i]);
                if (close==d->length) return depth;
                at=close+strlen(s->long_close[i]);
                long_string=true;
            }
            if (long_string) continue;
            if (!s->markup && c && strchr(s->quotes,c)) {
                // Ordinary strings end at their quote or, left unfinished, at the end of the line.
                at++;
                while (at<pos && b[at]!=c && b[at]!='\n') at+=s->escape && b[at]==s->escape && at+1<pos ? 2 : 1;
                if (at<pos && b[at]==c) at++;
                continue;
            }
        }
        if (opener(c)) depth++;
        else if (closer(c) && depth) depth--;
        at++;
    }
    return depth;
}

static size_t skip_spaces(const Document *d, size_t at, size_t end) {
    while (at<end && (d->bytes[at]==' ' || d->bytes[at]=='\t')) at++;
    return at;
}

static char *spaces(size_t n) {
    char *text=malloc(n+1);
    if (!text) return NULL;
    memset(text,' ',n);
    text[n]=0;
    return text;
}

bool type_insert_text(Editor *e,const char *text,const Syntax *syntax,bool auto_indent,bool overwrite) {
    Document *d=&e->doc;
    size_t pos=focused(e)->cursor;
    size_t end=overwrite && pos<line_end(d,pos) ? next_char(d,pos) : pos;
    if (auto_indent && closer(*text)) {
        // Only closers so far on this line: the line moves to the depth it will close to.
        size_t start=line_start(d,pos), at=skip_spaces(d,start,pos), first=at, closers=0;
        while (at<pos && closer(d->bytes[at])) { at++; closers++; }
        for (size_t i=0; closer(text[i]); i++) closers++;
        if (at==pos) {
            size_t depth=bracket_depth(d,syntax,start);
            size_t n=(depth>closers ? depth-closers : 0)*INDENT_WIDTH;
            size_t prefix=pos-first, len=strlen(text);
            char *line=malloc(n+prefix+len+1);
            if (!line) return false;
            memset(line,' ',n);
            memcpy(line+n,d->bytes+first,prefix);
            memcpy(line+n+prefix,text,len+1);
            bool ok=replace(e,start,end,line);
            free(line);
            return ok;
        }
    }
    return replace(e,pos,end,text);
}

// Return, o and O. The new line is indented one level for every bracket open where it starts.
// Return between a bracket pair, as in {|}, puts the closer on a line of its own below.
static bool open_line(Modal *m, Editor *e, Command cmd, size_t pos) {
    Document *d=&e->doc;
    Pane *p=focused(e);
    bool above=cmd==ABOVE;
    size_t start=line_start(d,pos), end=line_end(d,pos);
    size_t at=above ? start : cmd==BELOW ? end : pos;
    size_t from=at, to=at, n=0, outer=0;
    bool pair=false;
    if (m->auto_indent) {
        size_t depth=bracket_depth(d,m->syntax,at);
        if (cmd==NEWLINE) {
            // A line of nothing but indent is left empty rather than keeping trailing spaces.
            if (skip_spaces(d,start,pos)==pos && pos==end) from=start;
            // The text carried down loses the spaces in front of it, and starts at its own depth.
            to=skip_spaces(d,pos,end);
            size_t closers=0;
            for (size_t i=to; i<end && closer(d->bytes[i]); i++) closers++;
            if (closers && pos>start && opener(d->bytes[pos-1])) {
                pair=true;
                outer=(depth>closers ? depth-closers : 0)*INDENT_WIDTH;
            }
            depth=depth>closers && !pair ? depth-closers : pair ? depth : 0;
        }
        n=depth*INDENT_WIDTH;
    }
    const char *nl=d->crlf ? "\r\n" : "\n";
    size_t sep=strlen(nl);
    char *indent=spaces(n), *rest=spaces(outer), *text=NULL;
    if (indent && rest) {
        size_t total=n+sep+(pair ? sep+outer : 0);
        text=malloc(total+1);
        if (text) {
            char *out=text;
            if (above) { memcpy(out,indent,n); out+=n; memcpy(out,nl,sep); out+=sep; }
            else {
                memcpy(out,nl,sep); out+=sep;
                memcpy(out,indent,n); out+=n;
                if (pair) { memcpy(out,nl,sep); out+=sep; memcpy(out,rest,outer); out+=outer; }
            }
            *out=0;
        }
    }
    free(indent);
    free(rest);
    if (!text) return false;
    bool ok=replace(e,from,to,text);
    free(text);
    if (!ok) return false;
    if (cmd!=NEWLINE) m->mode=INSERT;
    // The cursor goes to the end of the new line's indent.
    p->cursor=from+(above ? n : sep+n);
    return true;
}

static bool shift_indent(Modal *m, Editor *e, size_t start, size_t end, bool outward) {
    Document *d=&e->doc;
    size_t at=start, last=start, old=d->length;
    for (;;) {
        last=at;
        if (outward) {
            size_t n=0;
            if (d->bytes[at]=='\t') n=1;
            else while (n<INDENT_WIDTH && d->bytes[at+n]==' ') n++;
            if (n && !replace(e,at,at+n,"")) return false;
            end-=n;
        } else if (line_end(d,at)>at) {
            if (!replace(e,at,at,indent_unit)) return false;
            end+=INDENT_WIDTH;
        }
        if (line_end(d,at)>=end) break;
        at=next_char(d,line_end(d,at));
    }
    m->failed=old==d->length;
    Pane *p=focused(e);
    if (m->mode==VISUAL || m->mode==LINES) {
        m->mode=LINES;
        m->anchor=start;
        p->cursor=last;
    } else if (m->mode!=INSERT) {
        p->cursor=start;
        while (d->bytes[p->cursor]==' ' || d->bytes[p->cursor]=='\t') p->cursor++;
        normalize(m,e);
    }
    return true;
}

// Trade places with the line above or below, keeping the cursor on the same text.
static bool move_lines(Modal *m, Editor *e, size_t start, size_t end, bool up) {
    Document *d=&e->doc;
    size_t cursor=focused(e)->cursor;
    if (up ? !start : next_char(d,end)>=d->length) { m->failed=true; return true; }
    size_t first=up ? line_start(d,start-1) : start;
    size_t last=up ? end : line_end(d,next_char(d,end));
    size_t a=up ? line_end(d,first) : end;          // end of the upper part
    size_t b=up ? start : next_char(d,end);         // start of the lower part
    size_t upper=a-first, gap=b-a, lower=last-b;
    char *text=malloc(last-first+1);
    if (!text) return false;
    memcpy(text,d->bytes+b,lower);
    memcpy(text+lower,d->bytes+a,gap);
    memcpy(text+lower+gap,d->bytes+first,upper);
    text[last-first]=0;
    bool ok=replace(e,first,last,text);
    free(text);
    if (!ok) return false;
    focused(e)->cursor=up ? cursor-upper-gap : cursor+lower+gap;
    m->anchor=up ? m->anchor-upper-gap : m->anchor+lower+gap;
    return true;
}

// From the first bracket at or after the cursor on its line, find its partner.
static bool match_pair(const Document *d, size_t *pos) {
    static const char pairs[]="()[]{}";
    size_t at=*pos, limit=line_end(d,at);
    const char *found=NULL;
    while (at<limit && !(found=strchr(pairs,d->bytes[at]))) at++;
    if (!found) return false;
    int side=(int)(found-pairs), depth=0;
    char open=pairs[side], close=pairs[side^1];
    while (at<d->length) {
        if (d->bytes[at]==open) depth++;
        if (d->bytes[at]==close && !--depth) { *pos=at; return true; }
        if (side&1) { if (!at--) return false; }
        else at++;
    }
    return false;
}

// Join lines with one space between them, as J does in Vim.
static bool join_lines(Modal *m, Editor *e, size_t pos, unsigned joins) {
    Document *d=&e->doc;
    while (joins--) {
        size_t end=line_end(d,pos);
        if (end==d->length) { m->failed=true; break; }
        size_t next=next_char(d,end);
        while (d->bytes[next]==' ' || d->bytes[next]=='\t') next++;
        bool space=end>line_start(d,end) && !strchr(" \t",d->bytes[end-1]) &&
                   next<line_end(d,next) && d->bytes[next]!=')';
        if (!replace(e,end,next,space ? " " : "")) return false;
        focused(e)->cursor=pos=end;
    }
    m->mode=NORMAL;
    normalize(m,e);
    return true;
}

static bool seek_char(Document *d, size_t *pos, Command cmd, const char *target, unsigned count) {
    bool back=cmd==CHAR_BACK || cmd==TILL_BACK;
    size_t start=line_start(d,*pos), end=line_end(d,*pos), at=*pos;
    while (count) {
        if (back && at==start) return false;
        at=back ? previous(d,at) : next_char(d,at);
        if (at>=end) return false;
        if (strlen(target)==next_char(d,at)-at && !memcmp(d->bytes+at,target,strlen(target)))
            count--;
    }
    if (cmd==TILL_F) at=previous(d,at);
    if (cmd==TILL_BACK) at=next_char(d,at);
    *pos=at;
    return true;
}

static size_t goto_line(const Document *doc, unsigned number) {
    size_t start=0;
    if (!number && doc->length) {
        start=line_start(doc,doc->bytes[doc->length-1]=='\n' ? previous(doc,doc->length) : doc->length);
    } else {
        while (number>1) {
            size_t end=line_end(doc,start);
            size_t next=next_char(doc,end);
            if (next>=doc->length) break;
            start=next;
            number--;
        }
    }
    size_t at=start;
    while (doc->bytes[at]==' ' || doc->bytes[at]=='\t') at++;
    return at==line_end(doc,start) ? start : at;
}

static bool replace_chars(Editor *e, unsigned count, const char *character) {
    Document *doc=&e->doc;
    Pane *pane=focused(e);
    size_t start=pane->cursor, end=start;
    size_t limit=line_end(doc,start), width=strlen(character);
    if (!width) return true;
    for (unsigned i=0; i<count; i++) {
        if (end>=limit) return true;
        end=next_char(doc,end);
    }

    size_t length=count*width;
    char *text=malloc(length+1);
    if (!text) return false;
    for (size_t i=0; i<length; i+=width) memcpy(text+i,character,width);
    text[length]=0;
    bool ok=replace(e,start,end,text);
    free(text);
    if (ok) pane->cursor=start+length-width;
    return ok;
}

// The empty line after a final newline is only for typing.
static bool past_last_line(const Document *d, size_t pos) {
    return pos==d->length && d->length && d->bytes[d->length-1]=='\n';
}

// Keys that edit and move the way they do in most text boxes.
static bool typing_key(Modal *m, Editor *e, Command cmd, unsigned count) {
    Document *d=&e->doc;
    Pane *p=focused(e);
    bool inserting=m->mode==INSERT, visual=m->mode==VISUAL || m->mode==LINES;
    size_t pos=p->cursor;
    if (cmd==ERASE_WORD || cmd==REMOVE_WORD || cmd==ERASE_LINE) {
        if (visual) return true;
        size_t at=pos;
        for (unsigned i=0; i<count; i++) {
            if (cmd==REMOVE_WORD) at=line_word_edge(d,at,false);
            else if (cmd==ERASE_WORD || at==line_start(d,at)) at=line_word_edge(d,at,true);
            else {
                // Back to the indent, then on a second press back to the start of the line.
                size_t indent=indent_end(d,line_end(d,at));
                at=at>indent ? indent : line_start(d,at);
            }
        }
        if (m->overwrite && cmd!=REMOVE_WORD) { p->cursor=at; return true; }
        bool ok=cmd==REMOVE_WORD ? replace(e,pos,at,"") : replace(e,at,pos,"");
        if (ok && !inserting) normalize(m,e);
        return ok;
    }
    if (cmd==WORD_LEFT || cmd==WORD_RIGHT) {
        bool back=cmd==WORD_LEFT;
        for (unsigned i=0; i<count; i++) {
            size_t at=p->cursor;
            // Outside Insert the cursor sits on the last character, not past it.
            if (!inserting && !back && at<line_end(d,at) && next_char(d,at)==line_end(d,at)) at=line_end(d,at);
            size_t to=line_word_edge(d,at,back);
            if (!inserting && past_last_line(d,to)) break;
            p->cursor=to;
        }
        normalize(m,e);
        m->failed=p->cursor==pos;
        return true;
    }
    if (cmd==TOP_OF_FILE) p->cursor=0;
    else if (cmd==END_OF_FILE) {
        p->cursor=d->length;
        if (!inserting && past_last_line(d,p->cursor)) p->cursor=line_end(d,previous(d,d->length));
    } else if (cmd==SMART_HOME) {
        // The first character that is not indent, or the very start if already there.
        size_t start=line_start(d,pos), indent=indent_end(d,line_end(d,pos));
        p->cursor=pos==indent ? start : indent;
    }
    normalize(m,e);
    return true;
}

bool execute(Modal *m, Editor *e, Command cmd) {
    bool again=cmd==REPEAT_SEEK || cmd==REVERSE_SEEK;
    if (again) {
        static const Command opposite[]={CHAR_BACK,CHAR_F,TILL_BACK,TILL_F};
        bool known=m->last_seek!=NONE;
        if (known) {
            cmd=cmd==REPEAT_SEEK ? m->last_seek : opposite[m->last_seek-CHAR_F];
            memcpy(m->target,m->seek_target,sizeof m->target);
            m->seeking=cmd;
        } else cmd=NONE;
    }
    bool seeking=cmd>=CHAR_F && cmd<=TILL_BACK;
    if ((seeking || (cmd==REPLACE_CHAR && !m->pending)) && !m->seeking) {
        m->seeking=cmd;
        return true;
    }
    m->seeking=NONE;
    m->failed=false;
    if (seeking && !again) {
        m->last_seek=cmd;
        memcpy(m->seek_target,m->target,sizeof m->target);
    }
    bool inner=m->inner;
    m->inner=false;
    if (m->mode!=INSERT || cmd==ESCAPE) m->overwrite=false;
    Document *d=&e->doc;
    Pane *p=focused(e);
    size_t pos=p->cursor, lo, hi;
    selection(m,e,&lo,&hi);
    bool visual=m->mode==VISUAL || m->mode==LINES;
    Command op=m->pending;
    bool explicit_count=m->count || m->prefix;
    unsigned count=(m->count ? m->count : 1)*(m->prefix ? m->prefix : 1);
    if (count>9999) count=9999;
    m->pending=NONE;
    m->prefix=m->count=0;
    if (m->mode!=INSERT || cmd==ESCAPE) e->joining=false;
    if (cmd==ESCAPE) {
        if (m->mode==INSERT && pos>line_start(d,pos)) action(e,LEFT);
        m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    bool jump=cmd==FIRST_LINE || cmd==LAST_LINE;
    bool motion=cmd>=MOVE_LEFT && cmd<=REVERSE_SEEK;
    bool screen=cmd==SCREEN_TOP || cmd==SCREEN_BOTTOM;
    if (cmd==ENTER_INSERT && (op==CHANGE_OP || op==YANK) && !inner) {
        m->pending=op;
        m->inner=true;
        return true;
    }
    if (inner) {
        // Change or yank the whole word the cursor is in.
        if (cmd!=WORD_F && cmd!=BIG_WORD) return true;
        bool big=cmd==BIG_WORD;
        size_t start=line_start(d,pos), end=line_end(d,pos);
        int cls=kind(d->bytes[pos],big);
        while (lo>start && kind(d->bytes[previous(d,lo)],big)==cls) lo=previous(d,lo);
        while (hi<end && kind(d->bytes[hi],big)==cls) hi=next_char(d,hi);
        if (!remember(e,lo,hi,false)) return false;
        if (op==CHANGE_OP) {
            if (!replace(e,lo,hi,"")) return false;
            m->mode=INSERT;
        }
        p->cursor=lo;
        return true;
    }
    if (op && !motion && cmd!=op) return true;
    if (cmd>=ERASE_WORD && cmd<=SMART_HOME) return typing_key(m,e,cmd,count);
    if (cmd==REPLACE_CHAR) return replace_chars(e,count,m->target);
    if (cmd==REPLACE_MODE) {
        m->mode=INSERT;
        m->overwrite=true;
        return true;
    }
    if (cmd==JOIN_LINES) {
        unsigned joins=count>1 ? count-1 : 1;
        if (visual) {
            size_t last=pos>m->anchor ? pos : m->anchor;
            joins=0;
            for (size_t i=lo;i<last;i++) joins+=d->bytes[i]=='\n';
            if (!joins) joins=1;
        }
        return join_lines(m,e,visual ? lo : pos,joins);
    }
    size_t last=visual && m->anchor>pos ? m->anchor : pos;
    if (cmd==SWAP_CASE) {
        size_t limit=line_end(d,pos);
        while (!visual && count-- && hi<limit) hi=next_char(d,hi);
        return swap_case(m,e,lo,hi);
    }
    if (cmd==INDENT || cmd==OUTDENT || cmd==LINES_UP || cmd==LINES_DOWN) {
        bool shifting=cmd==INDENT || cmd==OUTDENT;
        size_t start, end;
        line_range(d,visual ? lo : pos,last,visual || !shifting ? 1 : count,&start,&end);
        if (shifting) return shift_indent(m,e,start,end,cmd==OUTDENT);
        return move_lines(m,e,start,end,cmd==LINES_UP);
    }
    if (cmd==CENTER_VIEW) {
        center_cursor(d,p,m->rows);
        return true;
    }
    if (cmd==UNDO_EDIT || cmd==REDO_EDIT || cmd==OTHER_BRANCH) {
        // Undo while typing stays in Insert, and what is typed next starts a new step.
        e->joining=false;
        while (count--) history_step(e,cmd!=UNDO_EDIT,cmd==OTHER_BRANCH);
        if (m->mode!=INSERT) m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    if (cmd==BELOW || cmd==ABOVE || (cmd==NEWLINE && !visual)) return open_line(m,e,cmd,pos);
    if (cmd==PUT_AFTER || cmd==PUT_BEFORE) return put(m,e,cmd==PUT_AFTER,count);
    if (cmd==SELECT_CHAR || cmd==SELECT_LINE) {
        Mode target=cmd==SELECT_CHAR ? VISUAL : LINES;
        if (!visual) m->anchor=pos;
        m->mode=m->mode==target ? NORMAL : target;
        return true;
    }
    if (cmd>=ENTER_INSERT && cmd<=END_INSERT) {
        if (cmd==APPEND && pos<line_end(d,pos)) action(e,RIGHT);
        if (cmd==END_INSERT) action(e,END);
        if (cmd==INDENT_INSERT) {
            action(e,HOME);
            while (d->bytes[p->cursor]==' ' || d->bytes[p->cursor]=='\t') action(e,RIGHT);
        }
        m->mode=INSERT;
        return true;
    }
    if (cmd>=ERASE && cmd<=TAB_CHAR && visual) {
        const char *text="";
        if (cmd==NEWLINE) text=d->crlf ? "\r\n" : "\n";
        if (cmd==TAB_CHAR) text=indent_unit;
        if (!replace(e,lo,hi,text)) return false;
        m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    if (cmd==LITERAL_TAB) return insert(e,"\t");
    if (cmd==TAB_CHAR) return insert(e,indent_unit);
    // Replacing text steps back over it instead of deleting more.
    if (cmd==ERASE && m->overwrite) { move(e,MOVE_LEFT,false); return true; }
    if (cmd==ERASE || cmd==REMOVE_NEXT) {
        action(e,cmd==ERASE ? BACKSPACE : DELETE_NEXT);
        return true;
    }
    if (!visual && !op && (cmd==DELETE_OP || cmd==CHANGE_OP || cmd==YANK)) {
        m->pending=cmd;
        m->prefix=explicit_count ? count : 0;
        return true;
    }
    bool change=op==CHANGE_OP || cmd==CHANGE_OP || cmd==CHANGE_END ||
                cmd==CHANGE_LINE || cmd==SUBSTITUTE;
    bool whole=cmd==YANK_LINE || m->mode==LINES || cmd==CHANGE_LINE || (op && cmd==op);
    if (motion) {
        if (jump) p->cursor=goto_line(d,cmd==LAST_LINE && !explicit_count ? 0 : count);
        else if (seeking) {
            // Repeating "t" starts past the character it already stopped beside.
            size_t from=pos;
            if (again && cmd==TILL_F && from<line_end(d,from)) from=next_char(d,from);
            if (again && cmd==TILL_BACK && from>line_start(d,from)) from=previous(d,from);
            bool found=seek_char(d,&from,cmd,m->target,count);
            if (found) p->cursor=from;
            else { m->failed=true; return true; }
        } else if (cmd==MATCH_PAIR || cmd==FIRST_MATCH || cmd==NEXT_USE) {
            if (!(cmd==MATCH_PAIR ? match_pair(d,&p->cursor) : find_word(e,&p->cursor,cmd==NEXT_USE))) {
                m->failed=true;
                return true;
            }
        } else if (cmd==PARAGRAPH_UP || cmd==PARAGRAPH_DOWN) {
            while (count--) p->cursor=paragraph(d,p->cursor,cmd==PARAGRAPH_UP);
        } else if (cmd==LINE_TEXT) {
            p->cursor=line_start(d,pos);
            while (d->bytes[p->cursor]==' ' || d->bytes[p->cursor]=='\t') p->cursor++;
        } else if (screen) {
            // A count moves that many lines in from the edge.
            unsigned steps=cmd==SCREEN_TOP ? count-1 : m->rows>(int)count ? (unsigned)m->rows-count : 0;
            size_t at=p->top;
            while (steps-- && next_char(d,line_end(d,at))<d->length) at=next_char(d,line_end(d,at));
            while (d->bytes[at]==' ' || d->bytes[at]=='\t') at++;
            p->cursor=at;
        } else if (cmd==WORD_END || cmd==BIG_END) {
            for (unsigned i=0; i<count; i++) {
                size_t dest=word_end(d,p->cursor,cmd==BIG_END);
                if (dest<=p->cursor) break;
                p->cursor=dest;
            }
        } else for (unsigned i=0; i<count; i++) move(e,cmd,m->mode==INSERT);
        bool still=cmd!=START && cmd!=FINISH && !jump && !screen && cmd!=FIRST_MATCH && cmd!=MATCH_PAIR &&
                   cmd!=NEXT_USE && cmd!=LINE_TEXT;
        if (!op) {
            normalize(m,e);
            m->failed=still && p->cursor==pos;
            return true;
        }
        lo=p->cursor<pos ? p->cursor : pos;
        hi=p->cursor>pos ? p->cursor : pos;
        if ((seeking || cmd==WORD_END || cmd==BIG_END || cmd==MATCH_PAIR) && hi<d->length) hi=next_char(d,hi);
        whole=jump || screen || cmd==MOVE_UP || cmd==MOVE_DOWN;
        bool forward=cmd==WORD_F || cmd==BIG_WORD;
        if (change && forward && kind(d->bytes[pos],false))
            while (hi>lo && !kind(d->bytes[previous(d,hi)],false)) hi=previous(d,hi);
        // Deleting the last word on a line leaves the next line where it is.
        while (forward && pos<line_end(d,pos) && line_start(d,hi)>pos) {
            size_t start=line_start(d,hi), first=start;
            while (first<hi && !kind(d->bytes[first],false)) first++;
            if (first<hi) break;
            hi=previous(d,start);
        }
    } else if (cmd==NONE) return true;
    else if (visual) {
        whole=whole || cmd==DELETE_END || cmd==CHANGE_END;
    } else if (whole || cmd==DELETE_END || cmd==CHANGE_END) {
        hi=line_end(d,pos);
        for (unsigned i=1; i<count && hi<d->length; i++) hi=line_end(d,next_char(d,hi));
    } else if (cmd==CUT_BACK) {
        size_t start=line_start(d,pos);
        while (count-- && lo>start) lo=previous(d,lo);
    } else if (cmd==CUT || cmd==SUBSTITUTE) {
        size_t end=line_end(d,pos);
        while (count-- && hi<end) hi=next_char(d,hi);
    } else return true;

    if (whole) {
        lo=line_start(d,lo);
        if (visual) hi=pos>m->anchor ? pos : m->anchor;
        hi=line_end(d,hi);
    }
    if (op==YANK || cmd==YANK || cmd==YANK_LINE) {
        if (!remember(e,lo,hi,whole)) return false;
        p->cursor=visual ? lo : pos;
        m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    if (!remember(e,lo,hi,whole)) return false;
    if (whole) {
        if (!change) {
            if (hi<d->length) hi=next_char(d,hi);
            else if (lo) lo=previous(d,lo);
        }
    }
    p->cursor=pos;
    if (!replace(e,lo,hi,"")) return false;
    p->cursor=lo;
    m->mode=change ? INSERT : NORMAL;
    normalize(m,e);
    return true;
}
