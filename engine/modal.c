#include "modal.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

Command lookup(const Keymap *map, Scope scope, Mode mode, const char *key) {
    if (mode==LINES) mode=VISUAL;
    int best=-1;
    Command command=NONE;
    for (int i=0;i<map->count;i++) {
        const Binding *b=&map->entries[i];
        if ((b->scope!=scope && b->scope!=S_GLOBAL) || (b->mode!=mode && b->mode!=ANY) ||
            strcmp(key,b->key)) continue;
        int rank=2*(b->scope==scope)+(b->mode==mode);
        if (rank>best) { best=rank; command=b->command; }
    }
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

static int kind(unsigned char c) {
    if (isspace(c)) return 0;
    return isalnum(c) || c=='_' || c>=128 ? 1 : 2;
}

static size_t word_motion(Document *d, size_t pos, bool back) {
    if (back) {
        while (pos && !kind(d->bytes[previous(d,pos)])) pos=previous(d,pos);
        if (!pos) return 0;
        int cls=kind(d->bytes[previous(d,pos)]);
        while (pos && kind(d->bytes[previous(d,pos)])==cls) pos=previous(d,pos);
    } else {
        int cls=kind(d->bytes[pos]);
        while (pos<d->length && kind(d->bytes[pos])==cls) pos=next_char(d,pos);
        while (pos<d->length && !kind(d->bytes[pos])) pos=next_char(d,pos);
    }
    return pos;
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
    case MOVE_DOWN: action(e,DOWN); break;
    case START: action(e,HOME); break;
    case FINISH: action(e,END); break;
    case WORD_F: case BACK_WORD: p->cursor=word_motion(d,p->cursor,cmd==BACK_WORD); break;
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

static size_t word_end(Document *d, size_t pos) {
    size_t at=next_char(d,pos);
    while (at<d->length && !kind(d->bytes[at])) at=next_char(d,at);
    if (at==d->length) return d->length ? previous(d,at) : 0;
    int cls=kind(d->bytes[at]);
    while (next_char(d,at)<d->length && kind(d->bytes[next_char(d,at)])==cls)
        at=next_char(d,at);
    return at;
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

bool execute(Modal *m, Editor *e, Command cmd) {
    bool seeking=cmd>=CHAR_F && cmd<=TILL_BACK;
    if ((seeking || (cmd==REPLACE_CHAR && !m->pending)) && !m->seeking) {
        m->seeking=cmd;
        return true;
    }
    m->seeking=NONE;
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
    bool motion=cmd>=MOVE_LEFT && cmd<=LAST_LINE;
    if (op && !motion && cmd!=op) return true;
    if (cmd==REPLACE_CHAR) return replace_chars(e,count,m->target);
    if (cmd==UNDO_EDIT || cmd==REDO_EDIT || cmd==OTHER_BRANCH) {
        while (count--) history_step(e,cmd!=UNDO_EDIT,cmd==OTHER_BRANCH);
        m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    if (cmd==BELOW || cmd==ABOVE) {
        size_t at=cmd==BELOW ? line_end(d,pos) : line_start(d,pos);
        if (!replace(e,at,at,d->crlf ? "\r\n" : "\n")) return false;
        p->cursor=cmd==ABOVE ? at : next_char(d,at);
        m->mode=INSERT;
        return true;
    }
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
        if (cmd==TAB_CHAR) text="\t";
        if (!replace(e,lo,hi,text)) return false;
        m->mode=NORMAL;
        normalize(m,e);
        return true;
    }
    if (cmd==NEWLINE || cmd==TAB_CHAR)
        return insert(e,cmd==TAB_CHAR ? "\t" : (d->crlf ? "\r\n" : "\n"));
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
            if (!seek_char(d,&p->cursor,cmd,m->target,count)) return true;
        } else if (cmd==WORD_END) {
            for (unsigned i=0; i<count; i++) {
                size_t dest=word_end(d,p->cursor);
                if (dest<=p->cursor) break;
                p->cursor=dest;
            }
        } else for (unsigned i=0; i<count; i++) move(e,cmd,m->mode==INSERT);
        if (!op) { normalize(m,e); return true; }
        lo=p->cursor<pos ? p->cursor : pos;
        hi=p->cursor>pos ? p->cursor : pos;
        if ((seeking || cmd==WORD_END) && hi<d->length) hi=next_char(d,hi);
        whole=jump || cmd==MOVE_UP || cmd==MOVE_DOWN;
        if (change && cmd==WORD_F && kind(d->bytes[pos]))
            while (hi>lo && !kind(d->bytes[previous(d,hi)])) hi=previous(d,hi);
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
