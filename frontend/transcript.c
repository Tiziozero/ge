#include "transcript.h"
#include <stdlib.h>
#include <string.h>
#include <limits.h>

typedef struct {
    char *text;
    unsigned char *style;
    size_t size, capacity;
    bool failed;
} Builder;

static void emit(Builder *b,const char *s,size_t n,ThemeRole role) {
    if (!n || b->failed) return;
    if (n>INT_MAX-b->size) { b->failed=true; return; }
    if (b->size+n+1>b->capacity) {
        b->capacity=2*(b->size+n+1);
        char *bytes=realloc(b->text,b->capacity);
        if (!bytes) { b->failed=true; return; }
        b->text=bytes;
        unsigned char *colors=realloc(b->style,b->capacity);
        if (!colors) { b->failed=true; return; }
        b->style=colors;
    }
    memcpy(b->text+b->size,s,n);
    memset(b->style+b->size,role,n);
    b->size+=n;
    b->text[b->size]=0;
}

static void newline(Builder *b) { emit(b,"\n",1,THEME_TEXT); }

static void inline_text(Builder *b,const char *s,const char *end,ThemeRole base) {
    while (s<end) {
        char ch=*s;
        if (ch=='\\' && s+1<end && strchr("\\*`_[]#",s[1])) {
            emit(b,s+1,1,base);
            s+=2;
            continue;
        }
        if (ch=='[') {
            const char *q=s+1;
            while (q<end && *q!='[' && *q!=']') q++;
            if (end-q>=3 && q[0]==']' && q[1]=='(') {
                const char *url=q+2, *close=url;
                while (close<end && *close!=')' && *close!='[') close++;
                if (close<end && *close==')') {
                    emit(b,s+1,q-s-1,THEME_FOAM);
                    emit(b," ",1,base);
                    emit(b,url,close-url,THEME_SUBTLE);
                    s=close+1;
                    continue;
                }
            }
        }
        if (ch=='*' || ch=='`' || ch=='_') {
            int n=(s+1<end && s[1]==ch) ? 2 : 1;
            const char *p=s+n;
            if (p<end && (ch=='`' || *p!=' ')) {
                while (p<end && (*p!=ch || (n==2 && (p+1==end || p[1]!=ch)))) p++;
                if (p<end && p>s+n) {
                    emit(b,s+n,p-s-n,ch=='`' ? THEME_GOLD : n==2 ? THEME_ROSE : THEME_IRIS);
                    s=p+n;
                    continue;
                }
            }
        }
        emit(b,s++,1,base);
        // Underscores inside identifiers such as my_long_name are literal.
        const char *plain=s;
        while (s<end && !strchr("*`[\\",*s) && !(*s=='_' && s[-1]==' ')) s++;
        emit(b,plain,s-plain,base);
    }
}

static void markdown(Builder *b,const char *s) {
    char fence=0;
    size_t fence_len=0;
    while (*s) {
        const char *end=s+strcspn(s,"\r\n"), *p=s;
        while (p<end && *p==' ') p++;
        const char *after=p;
        if (p<end && (*p=='`' || *p=='~')) while (after<end && *after==*p) after++;
        size_t run=after-p;
        if (run>=3 && !fence) {
            fence=*p;
            fence_len=run;
            if (after<end) { emit(b,after,end-after,THEME_SUBTLE); newline(b); }
        } else if (fence && run>=fence_len && *p==fence && after+strspn(after," \t")==end) {
            fence=0;
        } else {
            if (fence || p-s>=4) emit(b,s,end-s,THEME_FOAM);
            else {
                emit(b,s,p-s,THEME_TEXT);
                ThemeRole role=THEME_TEXT;
                const char *q=p;
                while (q<end && *q=='#') q++;
                if (q>p && q-p<=6 && q<end && *q==' ') { role=THEME_ROSE; p=q+1; }
                else if (end-p>=2 && p[1]==' ' && strchr("-*+>",*p)) {
                    if (*p=='>') { emit(b,"│ ",4,THEME_PINE); role=THEME_SUBTLE; }
                    else emit(b,"• ",4,THEME_FOAM);
                    p+=2;
                }
                q=p;
                while (q<end && *q>='0' && *q<='9') q++;
                if (q>p && end-q>=2 && (*q=='.' || *q==')') && q[1]==' ') {
                    emit(b,p,q-p+2,THEME_FOAM);
                    p=q+2;
                }
                inline_text(b,p,end,role);
            }
            if (*end) newline(b);
        }
        s=end;
        if (*s=='\r') s++;
        if (*s=='\n') s++;
    }
}

bool transcript_update(Transcript *t,Editor *e,const cJSON *messages,
                       const ChatSettings *settings,unsigned revision) {
    // Keep a stable snapshot while browsing, even if the bridge trims older turns.
    if (t->style && (t->browsing || (t->revision==revision &&
        !memcmp(&t->settings,settings,sizeof *settings)))) return true;
    Builder b={0};
    const cJSON *msg;
    cJSON_ArrayForEach(msg,messages) {
        const char *role=cJSON_GetStringValue(cJSON_GetObjectItem(msg,"role"));
        const char *text=cJSON_GetStringValue(cJSON_GetObjectItem(msg,"content"));
        if (!role || !text) continue;
        if (b.size) { if (b.text[b.size-1]!='\n') newline(&b); newline(&b); }
        bool user=!strcmp(role,"user");
        const char *name=user ? settings->user : settings->name;
        emit(&b,name,strlen(name),user ? settings->user_color : settings->name_color);
        newline(&b);
        if (user) emit(&b,text,strlen(text),THEME_TEXT);
        else markdown(&b,text);
    }
    if (!b.size) { newline(&b); b.size=0; }
    if (b.failed) { free(b.text); free(b.style); return false; }
    if (b.size && b.text[b.size-1]=='\n') b.size--;
    b.text[b.size]=0;
    free(e->doc.bytes);
    e->doc=(Document){.bytes=b.text,.length=b.size,.capacity=b.capacity};
    e->caret=(Pane){0};
    free(t->style);
    t->style=b.style;
    t->settings=*settings;
    t->revision=revision;
    t->cols=0;
    t->rows=0;
    return true;
}

bool transcript_wrap(Transcript *t,const Document *d,int cols,int tab_width) {
    if (cols<1) return false;
    if (t->cols==cols && t->tab_width==tab_width && t->rows) return true;
    size_t cap=256, *starts=malloc(cap*sizeof *starts);
    if (!starts) return false;
    int rows=0;
    size_t pos=0;
    for (;;) {
        if ((size_t)rows==cap) {
            size_t *more=realloc(starts,(cap*=2)*sizeof *starts);
            if (!more) { free(starts); return false; }
            starts=more;
        }
        starts[rows++]=pos;
        int col=0;
        while (pos<d->length && col<cols && d->bytes[pos]!='\n' && d->bytes[pos]!='\r') {
            col=d->bytes[pos]=='\t' ? (int)tab_stop(col) : col+1;
            pos=next_char(d,pos);
        }
        if (pos==d->length) break;
        if (d->bytes[pos]=='\r' || d->bytes[pos]=='\n') pos=next_char(d,pos);
    }
    free(t->starts);
    t->starts=starts;
    t->rows=rows;
    t->cols=cols;
    t->tab_width=tab_width;
    return true;
}

int transcript_row(const Transcript *t,size_t pos) {
    int lo=0,hi=t->rows;
    while (lo+1<hi) {
        int mid=lo+(hi-lo)/2;
        if (t->starts[mid]<=pos) lo=mid;
        else hi=mid;
    }
    return lo;
}

void transcript_move(Transcript *t,Editor *e,Command cmd) {
    if (!t->rows && (cmd==MOVE_UP || cmd==MOVE_DOWN || cmd==HALF_UP || cmd==HALF_DOWN ||
                     cmd==CENTER_VIEW || cmd==SCREEN_TOP || cmd==SCREEN_BOTTOM)) return;
    Modal *m=&t->modal;
    Document *d=&e->doc;
    int row=transcript_row(t,e->caret.cursor);
    int count=m->count ? (int)m->count : 1;
    int delta=count;
    if (cmd==HALF_UP || cmd==HALF_DOWN) delta*=t->visible>1 ? t->visible/2 : 1;
    int target=row;
    if (cmd==SCREEN_TOP) target=t->first;
    else if (cmd==SCREEN_BOTTOM) target=t->first+t->visible-1;
    else if (cmd==MOVE_UP || cmd==HALF_UP) target-=delta;
    else if (cmd==MOVE_DOWN || cmd==HALF_DOWN) target+=delta;
    else if (cmd==CENTER_VIEW) { t->first=row-t->visible/2; if (t->first<0) t->first=0; }
    else {
        execute(m,e,cmd);
        normalize(m,e);
        return;
    }
    m->count=0;
    if (target<0) target=0;
    if (target>=t->rows) target=t->rows-1;
    int col=0,goal=0;
    for (size_t i=t->starts[row];i<e->caret.cursor;i=next_char(d,i))
        goal=d->bytes[i]=='\t' ? (int)tab_stop(goal) : goal+1;
    size_t at=t->starts[target];
    size_t stop=target+1<t->rows ? t->starts[target+1] : d->length;
    while (at<stop && col<goal && d->bytes[at]!='\n' && d->bytes[at]!='\r') {
        size_t next=next_char(d,at);
        if (next>=stop || d->bytes[next]=='\n' || d->bytes[next]=='\r') break;
        col=d->bytes[at]=='\t' ? (int)tab_stop(col) : col+1;
        at=next;
    }
    e->caret.cursor=at;
}
void transcript_free(Transcript *t) {
    free(t->style);
    free(t->starts);
}
