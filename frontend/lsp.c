#include "lsp.h"
#include "cJSON.h"
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

// Messages arrive on a reader thread and wait here for the main thread.
typedef struct Message { cJSON *json; struct Message *next; } Message;

// A file the server has open, and the edit count it last saw.
typedef struct {
    char *path;
    u64 changes;
    int version;
    Uint64 pending_since; /* when an unsent change was first noticed */
    bool seen;
    char *text;           /* the text last sent, kept only while columns need converting */
    size_t length;
} Synced;

Uint32 lsp_event;

struct Lsp {
#ifdef _WIN32
    HANDLE process, input, output;
#else
    SDL_Process *process;
#endif
    char name[64];
    SDL_Thread *reader;
    SDL_Mutex *lock;
    Message *first, *last;
    SDL_AtomicInt stopped;
    char failure[256];
    char cwd[1024];  /* the folder ge runs in, which relative paths start from */
    char root[1024]; /* the project the server works on; both absolute, forward slashes, ending in / */
    char message[512]; /* an error the server asked to show, until it is taken */
    int next_id, init_id, definition_id, hover_id, completion_id;
    bool completion_answered;
    LspCompletion *completions; /* the last answer, until it is taken */
    char completion_path[1024]; /* the file it was asked about */
    int completion_count;
    bool ready;
    // The server counts columns in UTF-16 units (most characters 1, emoji and some rare ones 2)
    // rather than in bytes as ge does. Servers that cannot choose always count this way.
    bool utf16;
    bool answered, found;
    char *found_path;
    int found_line, found_col;
    bool hover_answered;
    char *hover;   /* the last hover answer, or NULL when there was nothing */
    Synced *files;
    int file_count, file_capacity;
    FileDiagnostics *diagnostics;
    int diagnostic_count, diagnostic_capacity;
};

// Paths --------------------------------------------------------------------------------------

static bool same_path(const char *a, const char *b) {
#ifdef _WIN32
    return !SDL_strcasecmp(a,b);
#else
    return !strcmp(a,b);
#endif
}

static bool is_absolute(const char *path) {
    return path[0]=='/' || path[0]=='\\' || (path[0] && path[1]==':');
}

// Absolute, with forward slashes, so the same file always has the same name.
static void absolute(const Lsp *l, const char *path, char *out, size_t size) {
    if (path[0]=='.' && (path[1]=='/' || path[1]=='\\')) path+=2;
    SDL_snprintf(out,size,"%s%s",is_absolute(path) ? "" : l->cwd,path);
    for (char *p=out; *p; p++) if (*p=='\\') *p='/';
}

static char *uri_for(const char *path) {
    size_t n=strlen(path);
    char *uri=SDL_malloc(3*n+16), *out=uri;
    if (!uri) return NULL;
    out+=SDL_snprintf(out,16,"file://%s",path[0]=='/' ? "" : "/");
    for (const unsigned char *p=(const unsigned char *)path; *p; p++) {
        if (SDL_isalnum(*p) || strchr("-._~/:",*p)) *out++=(char)*p;
        else out+=SDL_snprintf(out,4,"%%%02X",*p);
    }
    *out=0;
    return uri;
}

static int hex(char c) {
    return c>='0' && c<='9' ? c-'0' : c>='a' && c<='f' ? c-'a'+10 : c>='A' && c<='F' ? c-'A'+10 : -1;
}

static void path_from_uri(const char *uri, char *out, size_t size) {
    if (!SDL_strncasecmp(uri,"file://",7)) uri+=7;
    size_t n=0;
    for (const char *p=uri; *p && n+1<size; p++) {
        if (*p=='%' && hex(p[1])>=0 && hex(p[2])>=0) {
            out[n++]=(char)(hex(p[1])*16+hex(p[2]));
            p+=2;
        } else out[n++]=*p;
    }
    out[n]=0;
    // file:///C:/x names C:/x on Windows.
    if (out[0]=='/' && out[1] && out[2]==':') memmove(out,out+1,strlen(out));
}

// Columns ----------------------------------------------------------------------------------------
// ge counts columns in bytes. A server that counts in UTF-16 units needs them converted, using the
// text of the line they are on.

// The start of 0-based line in text, and its length without the line break.
static const char *line_in(const char *text, size_t length, int line, size_t *n) {
    const char *at=text, *end=text+length;
    for (int i=0; i<line; i++) {
        const char *next=memchr(at,'\n',(size_t)(end-at));
        if (!next) { *n=0; return NULL; }
        at=next+1;
    }
    const char *stop=memchr(at,'\n',(size_t)(end-at));
    *n=(size_t)((stop ? stop : end)-at);
    if (*n && at[*n-1]=='\r') (*n)--;
    return at;
}

// Bytes in the UTF-8 character starting with lead, and the UTF-16 units it needs.
static size_t char_bytes(unsigned char lead, int *units) {
    *units=lead>=0xf0 ? 2 : 1;
    return lead>=0xf0 ? 4 : lead>=0xe0 ? 3 : lead>=0xc0 ? 2 : 1;
}

static int units_to_bytes(const char *line, size_t n, int units) {
    size_t at=0;
    while (at<n && units>0) {
        int used;
        size_t step=char_bytes((unsigned char)line[at],&used);
        at=SDL_min(at+step,n);
        units-=used;
    }
    return (int)at;
}

static int bytes_to_units(const char *line, size_t n, int bytes) {
    size_t at=0, stop=SDL_min((size_t)SDL_max(bytes,0),n);
    int units=0;
    while (at<stop) {
        int used;
        at+=char_bytes((unsigned char)line[at],&used);
        units+=used;
    }
    return units;
}

// A server's column on a line of text, in bytes; or the other way when to_server is set.
static int convert_column(const char *text, size_t length, int line, int col, bool to_server) {
    size_t n;
    const char *start=text ? line_in(text,length,line,&n) : NULL;
    if (!start) return col;
    return to_server ? bytes_to_units(start,n,col) : units_to_bytes(start,n,col);
}

// The server process --------------------------------------------------------------------------

#ifdef _WIN32
// One argument for a Windows command line, quoted as the C runtime reads it back: backslashes
// count only before a quote.
static void append_argument(wchar_t *out, size_t *n, const wchar_t *arg) {
    bool quote=!*arg || wcspbrk(arg,L" \t\"")!=NULL;
    if (!quote) {
        size_t len=wcslen(arg);
        wmemcpy(out+*n,arg,len);
        *n+=len;
        return;
    }
    out[(*n)++]=L'"';
    for (const wchar_t *c=arg; ; c++) {
        size_t slashes=0;
        while (*c==L'\\') { slashes++; c++; }
        // Before a quote, or the closing quote, each backslash is doubled.
        size_t copies=!*c ? 2*slashes : *c==L'"' ? 2*slashes+1 : slashes;
        for (size_t i=0; i<copies; i++) out[(*n)++]=L'\\';
        if (!*c) break;
        out[(*n)++]=*c;
    }
    out[(*n)++]=L'"';
}

static bool spawn(Lsp *l, const LspServer *server) {
    // Room for the worst case: every character a backslash or quote doubled, plus quotes and spaces.
    size_t room=1;
    wchar_t **wide=SDL_calloc((size_t)server->arg_count,sizeof *wide);
    if (!wide) return false;
    bool converted=true;
    for (int i=0; i<server->arg_count && converted; i++) {
        wide[i]=(wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",server->args[i],strlen(server->args[i])+1);
        converted=wide[i]!=NULL;
        if (converted) room+=2*wcslen(wide[i])+3;
    }
    wchar_t *line=converted ? SDL_malloc(room*sizeof *line) : NULL;
    if (line) {
        size_t n=0;
        for (int i=0; i<server->arg_count; i++) {
            if (i) line[n++]=L' ';
            append_argument(line,&n,wide[i]);
        }
        line[n]=0;
    }
    for (int i=0; i<server->arg_count; i++) SDL_free(wide[i]);
    SDL_free(wide);
    if (!line) return SDL_SetError("Out of memory");
    SECURITY_ATTRIBUTES security={sizeof security,NULL,TRUE};
    HANDLE in_read=NULL, in_write=NULL, out_read=NULL, out_write=NULL;
    if (!CreatePipe(&in_read,&in_write,&security,0) || !CreatePipe(&out_read,&out_write,&security,0)) {
        if (in_read) { CloseHandle(in_read); CloseHandle(in_write); }
        SDL_free(line);
        return SDL_SetError("Windows error %" PRIu32,(u32)GetLastError());
    }
    SetHandleInformation(in_write,HANDLE_FLAG_INHERIT,0);
    SetHandleInformation(out_read,HANDLE_FLAG_INHERIT,0);
    // The server's own log goes nowhere.
    HANDLE nothing=CreateFileW(L"NUL",GENERIC_WRITE,FILE_SHARE_READ|FILE_SHARE_WRITE,&security,OPEN_EXISTING,0,NULL);
    STARTUPINFOW start={0};
    PROCESS_INFORMATION proc={0};
    start.cb=sizeof start;
    start.dwFlags=STARTF_USESTDHANDLES;
    start.hStdInput=in_read;
    start.hStdOutput=out_write;
    start.hStdError=nothing;
    // The server runs in its project's folder, where it looks for its settings and packages.
    wchar_t *folder=(wchar_t *)SDL_iconv_string("UTF-16LE","UTF-8",l->root,strlen(l->root)+1);
    bool ok=CreateProcessW(NULL,line,NULL,NULL,TRUE,CREATE_NO_WINDOW,NULL,folder,&start,&proc);
    SDL_free(folder);
    SDL_free(line);
    CloseHandle(in_read);
    CloseHandle(out_write);
    if (nothing!=INVALID_HANDLE_VALUE) CloseHandle(nothing);
    if (!ok) {
        CloseHandle(in_write);
        CloseHandle(out_read);
        SDL_SetError("Windows error %" PRIu32,(u32)GetLastError());
        return false;
    }
    CloseHandle(proc.hThread);
    l->process=proc.hProcess;
    l->input=in_write;
    l->output=out_read;
    return true;
}

static int read_some(Lsp *l, char *buf, int size) {
    DWORD n=0;
    return ReadFile(l->output,buf,(DWORD)size,&n,NULL) && n ? (int)n : -1;
}

static bool write_all(Lsp *l, const char *data, size_t size) {
    while (size) {
        DWORD n=0;
        if (!WriteFile(l->input,data,(DWORD)SDL_min(size,65536),&n,NULL) || !n) return false;
        data+=n;
        size-=n;
    }
    return true;
}

static void kill_server(Lsp *l) {
    if (!l->process) return;
    TerminateProcess(l->process,0);
    WaitForSingleObject(l->process,2000);
}

static void close_server(Lsp *l) {
    if (l->input) CloseHandle(l->input);
    if (l->output) CloseHandle(l->output);
    if (l->process) CloseHandle(l->process);
}
#else
static bool spawn(Lsp *l, const LspServer *server) {
    // server->args already ends in NULL, as the list SDL wants does.
    SDL_PropertiesID props=SDL_CreateProperties();
    SDL_SetPointerProperty(props,SDL_PROP_PROCESS_CREATE_ARGS_POINTER,(void *)server->args);
    SDL_SetStringProperty(props,SDL_PROP_PROCESS_CREATE_WORKING_DIRECTORY_STRING,l->root);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDIN_NUMBER,SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDOUT_NUMBER,SDL_PROCESS_STDIO_APP);
    SDL_SetNumberProperty(props,SDL_PROP_PROCESS_CREATE_STDERR_NUMBER,SDL_PROCESS_STDIO_NULL);
    l->process=SDL_CreateProcessWithProperties(props);
    SDL_DestroyProperties(props);
    return l->process!=NULL;
}

static int read_some(Lsp *l, char *buf, int size) {
    SDL_IOStream *stream=SDL_GetProcessOutput(l->process);
    size_t n=SDL_ReadIO(stream,buf,(size_t)size);
    if (n) return (int)n;
    return SDL_GetIOStatus(stream)==SDL_IO_STATUS_NOT_READY ? 0 : -1;
}

static bool write_all(Lsp *l, const char *data, size_t size) {
    SDL_IOStream *stream=SDL_GetProcessInput(l->process);
    return stream && SDL_WriteIO(stream,data,size)==size && SDL_FlushIO(stream);
}

static void kill_server(Lsp *l) {
    if (l->process) SDL_KillProcess(l->process,true);
}

static void close_server(Lsp *l) {
    if (l->process) SDL_DestroyProcess(l->process);
}
#endif

// Messages: a header giving the length, a blank line, then JSON. ----------------------------------

static int SDLCALL read_messages(void *user) {
    Lsp *l=user;
    size_t used=0, capacity=65536;
    char *buf=SDL_malloc(capacity);
    while (buf) {
        char *header_end=used ? SDL_strstr(buf,"\r\n\r\n") : NULL;
        if (header_end) {
            const char *field=SDL_strcasestr(buf,"Content-Length:");
            i64 length=field && field<header_end ? (i64)SDL_strtoll(field+15,NULL,10) : -1;
            size_t body=(size_t)(header_end-buf)+4;
            if (length<0) break;
            if (used>=body+(size_t)length) {
                cJSON *json=cJSON_ParseWithLength(buf+body,(size_t)length);
                Message *m=json ? SDL_calloc(1,sizeof *m) : NULL;
                if (m) {
                    m->json=json;
                    SDL_LockMutex(l->lock);
                    if (l->last) l->last->next=m;
                    else l->first=m;
                    l->last=m;
                    SDL_UnlockMutex(l->lock);
                    // Wake the main loop, which sleeps until something happens.
                    SDL_Event wake;
                    SDL_zero(wake);
                    wake.type=lsp_event;
                    SDL_PushEvent(&wake);
                } else cJSON_Delete(json);
                used-=body+(size_t)length;
                memmove(buf,buf+body+(size_t)length,used);
                buf[used]=0;
                continue;
            }
        }
        if (used+4096+1>capacity) {
            char *grown=SDL_realloc(buf,capacity*2);
            if (!grown) break;
            buf=grown;
            capacity*=2;
        }
        int n=read_some(l,buf+used,(int)(capacity-used-1));
        if (n<0) break;
        if (!n) { SDL_Delay(5); continue; }
        used+=(size_t)n;
        buf[used]=0;
    }
    SDL_free(buf);
    SDL_SetAtomicInt(&l->stopped,1);
    return 0;
}

static void send(Lsp *l, cJSON *message) {
    cJSON_AddStringToObject(message,"jsonrpc","2.0");
    char *body=cJSON_PrintUnformatted(message);
    cJSON_Delete(message);
    if (!body) return;
    char header[64];
    size_t n=strlen(body);
    int h=SDL_snprintf(header,sizeof header,"Content-Length: %u\r\n\r\n",(unsigned)n);
    if (!write_all(l,header,(size_t)h) || !write_all(l,body,n))
        SDL_snprintf(l->failure,sizeof l->failure,"%s stopped answering",l->name);
    cJSON_free(body);
}

// A request carries an id for its answer; a notification (id 0) gets none.
static void call(Lsp *l, int id, const char *method, cJSON *params) {
    cJSON *message=cJSON_CreateObject();
    if (id) cJSON_AddNumberToObject(message,"id",id);
    cJSON_AddStringToObject(message,"method",method);
    cJSON_AddItemToObject(message,"params",params ? params : cJSON_CreateObject());
    send(l,message);
}

static cJSON *document(const char *path) {
    cJSON *doc=cJSON_CreateObject();
    char *uri=uri_for(path);
    cJSON_AddStringToObject(doc,"uri",uri ? uri : "");
    SDL_free(uri);
    return doc;
}

// Starting and stopping -------------------------------------------------------------------------

// A folder as the server is told it: forward slashes, ending in one.
static void folder_name(char *out, size_t size, const char *dir) {
    SDL_strlcpy(out,dir ? dir : "",size);
    for (char *p=out; *p; p++) if (*p=='\\') *p='/';
    size_t n=strlen(out);
    if (n && out[n-1]!='/' && n+1<size) { out[n]='/'; out[n+1]=0; }
}

Lsp *lsp_start(const LspServer *server, const char *root) {
    Lsp *l=SDL_calloc(1,sizeof *l);
    if (!l) return NULL;
    SDL_strlcpy(l->name,server->name,sizeof l->name);
    char *dir=SDL_GetCurrentDirectory();
    folder_name(l->cwd,sizeof l->cwd,dir);
    SDL_free(dir);
    folder_name(l->root,sizeof l->root,root ? root : l->cwd);
    if (!lsp_event) lsp_event=SDL_RegisterEvents(1);
    if (!(l->lock=SDL_CreateMutex()) || !spawn(l,server)) {
        SDL_snprintf(l->failure,sizeof l->failure,"%s did not start: %s",server->name,SDL_GetError());
        return l;
    }
    if (!(l->reader=SDL_CreateThread(read_messages,"ge-lsp",l))) {
        SDL_snprintf(l->failure,sizeof l->failure,"%s: %s",server->name,SDL_GetError());
        return l;
    }
    cJSON *params=cJSON_CreateObject();
    cJSON_AddNullToObject(params,"processId");
    char top[1024];
    SDL_strlcpy(top,l->root,sizeof top);
    size_t n=strlen(top);
    if (n>1 && top[n-1]=='/') top[n-1]=0;
    char *uri=uri_for(top);
    cJSON_AddStringToObject(params,"rootUri",uri ? uri : "");
    // The same folder as the one workspace folder; some servers, such as tailwindcss, need these.
    cJSON *folder=cJSON_CreateObject();
    cJSON_AddStringToObject(folder,"uri",uri ? uri : "");
    const char *base=strrchr(top,'/');
    cJSON_AddStringToObject(folder,"name",base && base[1] ? base+1 : top);
    cJSON_AddItemToArray(cJSON_AddArrayToObject(params,"workspaceFolders"),folder);
    SDL_free(uri);
    cJSON *info=cJSON_AddObjectToObject(params,"clientInfo");
    cJSON_AddStringToObject(info,"name","ge");
    // Columns are counted in bytes, as ge counts them, where the server allows it.
    cJSON *caps=cJSON_AddObjectToObject(params,"capabilities");
    const char *encodings[]={"utf-8","utf-16"};
    cJSON_AddItemToObject(cJSON_AddObjectToObject(caps,"general"),"positionEncodings",cJSON_CreateStringArray(encodings,2));
    cJSON_AddItemToObject(caps,"offsetEncoding",cJSON_CreateStringArray(encodings,2));
    cJSON *workspace=cJSON_AddObjectToObject(caps,"workspace");
    cJSON_AddBoolToObject(workspace,"configuration",true);
    cJSON_AddBoolToObject(workspace,"workspaceFolders",true);
    cJSON_AddObjectToObject(cJSON_AddObjectToObject(caps,"window"),"showMessage");
    cJSON *text=cJSON_AddObjectToObject(caps,"textDocument");
    cJSON_AddObjectToObject(text,"publishDiagnostics");
    // Completions as plain text: ge has no snippet placeholders to jump between.
    cJSON *completion=cJSON_AddObjectToObject(text,"completion");
    cJSON *item=cJSON_AddObjectToObject(completion,"completionItem");
    cJSON_AddBoolToObject(item,"snippetSupport",false);
    cJSON_AddBoolToObject(item,"labelDetailsSupport",true);
    cJSON_AddBoolToObject(completion,"contextSupport",true);
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(text,"definition"),"linkSupport",true);
    const char *formats[]={"plaintext"};
    cJSON_AddItemToObject(cJSON_AddObjectToObject(text,"hover"),"contentFormat",cJSON_CreateStringArray(formats,1));
    // Some servers, such as ols, check a file properly only when told it was saved.
    cJSON_AddBoolToObject(cJSON_AddObjectToObject(text,"synchronization"),"didSave",true);
    l->init_id=++l->next_id;
    call(l,l->init_id,"initialize",params);
    return l;
}

// Every change to any list of diagnostics gets a new number.
static u64 last_stamp;

void lsp_free_diagnostics(FileDiagnostics *f) {
    for (int i=0; i<f->count; i++) SDL_free(f->items[i].message);
    SDL_free(f->items);
    f->items=NULL;
    f->count=f->errors=f->warnings=0;
    f->stamp=++last_stamp;
}

void lsp_stop(Lsp *l) {
    if (!l) return;
    if (l->reader) {
        if (!SDL_GetAtomicInt(&l->stopped)) {
            call(l,++l->next_id,"shutdown",NULL);
            call(l,0,"exit",NULL);
        }
        kill_server(l);
        SDL_WaitThread(l->reader,NULL);
    }
    close_server(l);
    for (Message *m=l->first, *next; m; m=next) {
        next=m->next;
        cJSON_Delete(m->json);
        SDL_free(m);
    }
    for (int i=0; i<l->file_count; i++) {
        SDL_free(l->files[i].path);
        SDL_free(l->files[i].text);
    }
    for (int i=0; i<l->diagnostic_count; i++) {
        lsp_free_diagnostics(&l->diagnostics[i]);
        SDL_free(l->diagnostics[i].path);
    }
    SDL_free(l->files);
    SDL_free(l->diagnostics);
    SDL_free(l->found_path);
    SDL_free(l->hover);
    lsp_free_completions(l->completions,l->completion_count);
    if (l->lock) SDL_DestroyMutex(l->lock);
    SDL_free(l);
}

const char *lsp_failure(Lsp *l) {
    if (!*l->failure && SDL_GetAtomicInt(&l->stopped))
        SDL_snprintf(l->failure,sizeof l->failure,"%s stopped",l->name);
    return *l->failure ? l->failure : NULL;
}

// What the server sends --------------------------------------------------------------------------

static int number(const cJSON *object, const char *name) {
    const cJSON *item=cJSON_GetObjectItemCaseSensitive(object,name);
    return cJSON_IsNumber(item) ? item->valueint : 0;
}

static void read_position(const cJSON *range, const char *edge, int *line, int *col) {
    const cJSON *at=cJSON_GetObjectItemCaseSensitive(range,edge);
    *line=number(at,"line");
    *col=number(at,"character");
}

static FileDiagnostics *diagnostics_for(Lsp *l, const char *path, bool create) {
    for (int i=0; i<l->diagnostic_count; i++)
        if (same_path(l->diagnostics[i].path,path)) return &l->diagnostics[i];
    if (!create) return NULL;
    if (l->diagnostic_count==l->diagnostic_capacity) {
        int capacity=l->diagnostic_capacity ? 2*l->diagnostic_capacity : 8;
        FileDiagnostics *grown=SDL_realloc(l->diagnostics,(size_t)capacity*sizeof *grown);
        if (!grown) return NULL;
        l->diagnostics=grown;
        l->diagnostic_capacity=capacity;
    }
    FileDiagnostics *f=&l->diagnostics[l->diagnostic_count];
    memset(f,0,sizeof *f);
    if (!(f->path=SDL_strdup(path))) return NULL;
    l->diagnostic_count++;
    return f;
}

// The text the server last saw for a file ge has open, or NULL.
static const Synced *synced(const Lsp *l, const char *path) {
    for (int i=0; i<l->file_count; i++) if (same_path(l->files[i].path,path)) return &l->files[i];
    return NULL;
}

static void take_diagnostics(Lsp *l, const cJSON *params) {
    const cJSON *uri=cJSON_GetObjectItemCaseSensitive(params,"uri");
    const cJSON *list=cJSON_GetObjectItemCaseSensitive(params,"diagnostics");
    if (!cJSON_IsString(uri) || !cJSON_IsArray(list)) return;
    char path[1024];
    path_from_uri(uri->valuestring,path,sizeof path);
    FileDiagnostics *f=diagnostics_for(l,path,true);
    if (!f) return;
    lsp_free_diagnostics(f);
    const Synced *file=l->utf16 ? synced(l,path) : NULL;
    int n=cJSON_GetArraySize(list);
    if (!n || !(f->items=SDL_calloc((size_t)n,sizeof *f->items))) return;
    const cJSON *item;
    cJSON_ArrayForEach(item,list) {
        Diagnostic *d=&f->items[f->count];
        const cJSON *range=cJSON_GetObjectItemCaseSensitive(item,"range");
        const cJSON *message=cJSON_GetObjectItemCaseSensitive(item,"message");
        read_position(range,"start",&d->line,&d->col);
        read_position(range,"end",&d->end_line,&d->end_col);
        if (file) {
            d->col=convert_column(file->text,file->length,d->line,d->col,false);
            d->end_col=convert_column(file->text,file->length,d->end_line,d->end_col,false);
        }
        d->severity=number(item,"severity");
        if (!d->severity) d->severity=1;
        d->message=SDL_strdup(cJSON_IsString(message) ? message->valuestring : "");
        if (!d->message) continue;
        // Only the first line of a message fits the status bar.
        d->message[strcspn(d->message,"\r\n")]=0;
        f->errors+=d->severity==1;
        f->warnings+=d->severity==2;
        f->count++;
    }
}

// A definition comes as a Location, a list of them, or a list of LocationLinks.
static void take_definition(Lsp *l, const cJSON *result) {
    l->answered=true;
    l->found=false;
    if (cJSON_IsArray(result)) result=cJSON_GetArrayItem(result,0);
    if (!cJSON_IsObject(result)) return;
    const cJSON *uri=cJSON_GetObjectItemCaseSensitive(result,"uri");
    const cJSON *range=cJSON_GetObjectItemCaseSensitive(result,"range");
    if (!uri) {
        uri=cJSON_GetObjectItemCaseSensitive(result,"targetUri");
        range=cJSON_GetObjectItemCaseSensitive(result,"targetSelectionRange");
    }
    if (!cJSON_IsString(uri) || !range) return;
    char path[1024];
    path_from_uri(uri->valuestring,path,sizeof path);
    // Inside ge's folder, use the short name, as the explorer and search do.
    size_t cwd=strlen(l->cwd);
    const char *shown=path;
#ifdef _WIN32
    if (!SDL_strncasecmp(path,l->cwd,cwd)) shown=path+cwd;
#else
    if (!strncmp(path,l->cwd,cwd)) shown=path+cwd;
#endif
    SDL_free(l->found_path);
    if (!(l->found_path=SDL_strdup(shown))) return;
    read_position(range,"start",&l->found_line,&l->found_col);
    if (l->utf16) {
        // The definition may be in a file ge does not have open, so read it from disk then.
        const Synced *file=synced(l,path);
        size_t length=0;
        char *disk=file ? NULL : SDL_LoadFile(path,&length);
        if (file) l->found_col=convert_column(file->text,file->length,l->found_line,l->found_col,false);
        else if (disk) l->found_col=convert_column(disk,length,l->found_line,l->found_col,false);
        SDL_free(disk);
    }
    l->found=true;
}

// Some servers answer in markdown even when asked for plain text. Keep the words and drop the
// marks: code fences, rules, headings, ** bold and backticks. Code inside fences stays as sent.
static void strip_markdown(char *text) {
    char *out=text;
    bool code=false;
    for (char *line=text; *line; ) {
        size_t n=strcspn(line,"\n");
        char *next=line+n+(line[n]=='\n');
        char *start=line;
        while (*start==' ' || *start=='\t') start++;
        size_t marks=0;
        while (start[marks]=='-' || start[marks]=='*' || start[marks]=='_') marks++;
        bool rule=marks>=3 && (start[marks]=='\n' || start[marks]=='\r' || !start[marks]);
        if (!strncmp(start,"```",3)) code=!code;
        else if (code) {
            memmove(out,line,(size_t)(next-line));
            out+=next-line;
        } else if (!rule) {
            if (*start=='#') {
                while (*start=='#') start++;
                while (*start==' ') start++;
                n-=(size_t)(start-line);
                line=start;
            }
            for (char *c=line; c<line+n; c++) {
                if (*c=='`') continue;
                // Bold only as **: double underscores are common in names.
                if (c[0]=='*' && c[1]=='*') { c++; continue; }
                if (c[0]=='\\' && c+1<line+n && SDL_ispunct((unsigned char)c[1])) c++;
                *out++=*c;
            }
            if (line[n]=='\n' || next>line+n) *out++='\n';
        }
        line=next;
    }
    *out=0;
}

// Hover text comes as a string, a {kind, value} or {language, value} object, or a list of them.
// Plain strings and kind "markdown" are markdown; language blocks are code.
static void add_hover(char **text, const cJSON *part) {
    const cJSON *value=cJSON_IsObject(part) ? cJSON_GetObjectItemCaseSensitive(part,"value") : part;
    const cJSON *kind=cJSON_IsObject(part) ? cJSON_GetObjectItemCaseSensitive(part,"kind") : NULL;
    if (!cJSON_IsString(value) || !*value->valuestring) return;
    bool markdown=cJSON_IsString(part) || (cJSON_IsString(kind) && !strcmp(kind->valuestring,"markdown"));
    char *joined=NULL;
    if (SDL_asprintf(&joined,"%s%s%s",*text ? *text : "",*text ? "\n\n" : "",value->valuestring)<0) return;
    if (markdown) strip_markdown(joined+(*text ? strlen(*text)+2 : 0));
    SDL_free(*text);
    *text=joined;
}

static void take_hover(Lsp *l, const cJSON *result) {
    l->hover_answered=true;
    SDL_free(l->hover);
    l->hover=NULL;
    const cJSON *contents=cJSON_GetObjectItemCaseSensitive(result,"contents");
    if (cJSON_IsArray(contents)) {
        const cJSON *part;
        cJSON_ArrayForEach(part,contents) add_hover(&l->hover,part);
    } else add_hover(&l->hover,contents);
}

void lsp_free_completions(LspCompletion *items, int count) {
    for (int i=0; i<count; i++) {
        SDL_free(items[i].label);
        SDL_free(items[i].insert);
        SDL_free(items[i].filter);
        SDL_free(items[i].detail);
        SDL_free(items[i].sort);
    }
    SDL_free(items);
}

static const char *string_field(const cJSON *object, const char *name) {
    const cJSON *item=cJSON_GetObjectItemCaseSensitive(object,name);
    return cJSON_IsString(item) ? item->valuestring : NULL;
}

// Servers may send snippets even when told not to: $1, ${2:name} and $0 become plain text.
static void strip_snippet(char *text) {
    char *out=text;
    for (char *c=text; *c; c++) {
        if (*c=='\\' && c[1]) { *out++=*++c; continue; }
        if (*c=='$' && SDL_isdigit((unsigned char)c[1])) { while (SDL_isdigit((unsigned char)c[1])) c++; continue; }
        if (*c=='$' && c[1]=='{') {
            c+=2;
            while (SDL_isdigit((unsigned char)*c)) c++;
            if (*c==':') c++;
            else if (*c=='|') { /* a choice: keep the first one */
                c++;
                while (*c && *c!=',' && *c!='|') *out++=*c++;
                while (*c && *c!='}') c++;
            }
            c--;
            continue;
        }
        if (*c=='}') continue;
        *out++=*c;
    }
    *out=0;
}

static int by_sort(const void *a, const void *b) {
    const LspCompletion *x=a, *y=b;
    int order=strcmp(x->sort,y->sort);
    return order ? order : strcmp(x->label,y->label);
}

// The answer is a list of items, or {isIncomplete, items}.
static void take_completion(Lsp *l, const cJSON *result) {
    l->completion_answered=true;
    lsp_free_completions(l->completions,l->completion_count);
    l->completions=NULL;
    l->completion_count=0;
    const cJSON *items=cJSON_IsArray(result) ? result : cJSON_GetObjectItemCaseSensitive(result,"items");
    int n=cJSON_IsArray(items) ? cJSON_GetArraySize(items) : 0;
    if (!n || !(l->completions=SDL_calloc((size_t)n,sizeof *l->completions))) return;
    const cJSON *item;
    cJSON_ArrayForEach(item,items) {
        const char *label=string_field(item,"label");
        if (!label || !*label) continue;
        LspCompletion *c=&l->completions[l->completion_count];
        c->line=-1;
        // What goes in: the edit's text, else insertText, else the label.
        const cJSON *edit=cJSON_GetObjectItemCaseSensitive(item,"textEdit");
        const char *insert=string_field(edit,"newText");
        const cJSON *range=cJSON_GetObjectItemCaseSensitive(edit,"range");
        if (!range) range=cJSON_GetObjectItemCaseSensitive(edit,"insert"); /* an InsertReplaceEdit */
        if (range) {
            read_position(range,"start",&c->line,&c->col);
            const Synced *file=l->utf16 ? synced(l,l->completion_path) : NULL;
            if (file) c->col=convert_column(file->text,file->length,c->line,c->col,false);
        }
        if (!insert) insert=string_field(item,"insertText");
        if (!insert) insert=label;
        const char *filter=string_field(item,"filterText");
        const char *sort=string_field(item,"sortText");
        const cJSON *details=cJSON_GetObjectItemCaseSensitive(item,"labelDetails");
        const char *detail=string_field(item,"detail");
        if (!detail) detail=string_field(details,"description");
        if (!detail) detail=string_field(details,"detail");
        c->label=SDL_strdup(label);
        c->insert=SDL_strdup(insert);
        c->filter=SDL_strdup(filter ? filter : label);
        c->sort=SDL_strdup(sort ? sort : label);
        c->detail=detail && *detail ? SDL_strdup(detail) : NULL;
        if (!c->label || !c->insert || !c->filter || !c->sort) {
            lsp_free_completions(c,1);
            memset(c,0,sizeof *c);
            continue;
        }
        if (number(item,"insertTextFormat")==2) strip_snippet(c->insert);
        if (c->detail) c->detail[strcspn(c->detail,"\r\n")]=0;
        l->completion_count++;
    }
    SDL_qsort(l->completions,(size_t)l->completion_count,sizeof *l->completions,by_sort);
}

// A server's request. Those ge cannot answer get an empty result; the settings ones get what
// the protocol expects, since some servers fail on anything else.
static void answer(Lsp *l, const cJSON *id, const char *method, const cJSON *params) {
    cJSON *reply=cJSON_CreateObject();
    cJSON_AddItemToObject(reply,"id",cJSON_Duplicate(id,true));
    if (!strcmp(method,"workspace/configuration")) {
        // One setting for each item asked about; ge has none, so each is null.
        cJSON *list=cJSON_AddArrayToObject(reply,"result");
        int n=cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(params,"items"));
        for (int i=0; i<n; i++) cJSON_AddItemToArray(list,cJSON_CreateNull());
    } else if (!strcmp(method,"workspace/workspaceFolders")) {
        char top[1024];
        SDL_strlcpy(top,l->root,sizeof top);
        size_t n=strlen(top);
        if (n>1 && top[n-1]=='/') top[n-1]=0;
        char *uri=uri_for(top);
        cJSON *folder=cJSON_CreateObject();
        cJSON_AddStringToObject(folder,"uri",uri ? uri : "");
        const char *base=strrchr(top,'/');
        cJSON_AddStringToObject(folder,"name",base && base[1] ? base+1 : top);
        cJSON_AddItemToArray(cJSON_AddArrayToObject(reply,"result"),folder);
        SDL_free(uri);
    } else cJSON_AddNullToObject(reply,"result");
    send(l,reply);
}

char *lsp_take_message(Lsp *l) {
    if (!*l->message) return NULL;
    char *text=SDL_strdup(l->message);
    *l->message=0;
    return text;
}

bool lsp_poll(Lsp *l) {
    if (!l->lock) return false;
    SDL_LockMutex(l->lock);
    Message *m=l->first;
    l->first=l->last=NULL;
    SDL_UnlockMutex(l->lock);
    bool changed=false;
    while (m) {
        const cJSON *json=m->json;
        const cJSON *id=cJSON_GetObjectItemCaseSensitive(json,"id");
        const cJSON *method=cJSON_GetObjectItemCaseSensitive(json,"method");
        const cJSON *params=cJSON_GetObjectItemCaseSensitive(json,"params");
        if (cJSON_IsString(method) && id) answer(l,id,method->valuestring,params);
        else if (cJSON_IsString(method)) {
            if (!strcmp(method->valuestring,"textDocument/publishDiagnostics")) {
                take_diagnostics(l,params);
                changed=true;
            } else if (!strcmp(method->valuestring,"window/showMessage") && number(params,"type")==1) {
                // Errors only: servers send information and warnings this way too.
                const char *text=string_field(params,"message");
                SDL_snprintf(l->message,sizeof l->message,"%s: %s",l->name,text ? text : "error");
                l->message[strcspn(l->message,"\r\n")]=0;
                changed=true;
            }
        } else if (cJSON_IsNumber(id)) {
            const cJSON *result=cJSON_GetObjectItemCaseSensitive(json,"result");
            const cJSON *error=cJSON_GetObjectItemCaseSensitive(json,"error");
            if (id->valueint==l->init_id && error) {
                // The server is running but refused to start work, such as when it cannot find
                // something it needs. It is no use after that, so it counts as stopped.
                const char *why=string_field(error,"message");
                SDL_snprintf(l->failure,sizeof l->failure,"%s could not start: %s",l->name,why ? why : "unknown error");
                l->failure[strcspn(l->failure,"\r\n")]=0;
                changed=true;
            } else if (id->valueint==l->completion_id) {
                take_completion(l,result);
                changed=true;
            } else if (id->valueint==l->init_id) {
                // The server says how it counts columns: positionEncoding is the standard answer,
                // offsetEncoding is clangd's older one. Without either it counts UTF-16 units.
                const cJSON *caps=cJSON_GetObjectItemCaseSensitive(result,"capabilities");
                const cJSON *encoding=cJSON_GetObjectItemCaseSensitive(caps,"positionEncoding");
                if (!cJSON_IsString(encoding)) encoding=cJSON_GetObjectItemCaseSensitive(result,"offsetEncoding");
                l->utf16=!cJSON_IsString(encoding) || SDL_strcasecmp(encoding->valuestring,"utf-8")!=0;
                l->ready=true;
                call(l,0,"initialized",NULL);
            } else if (id->valueint==l->definition_id) {
                take_definition(l,result);
                changed=true;
            } else if (id->valueint==l->hover_id) {
                take_hover(l,result);
                changed=true;
            }
        }
        Message *next=m->next;
        cJSON_Delete(m->json);
        SDL_free(m);
        m=next;
    }
    return changed;
}

// Open files ----------------------------------------------------------------------------------

// Keep a copy of what was sent, for converting columns, when the server needs that.
static void remember_text(Lsp *l, Synced *f, const Document *d) {
    if (!l->utf16) return;
    char *copy=SDL_malloc(d->length+1);
    if (!copy) return;
    memcpy(copy,d->bytes ? d->bytes : "",d->length);
    copy[d->length]=0;
    SDL_free(f->text);
    f->text=copy;
    f->length=d->length;
}

void lsp_sync(Lsp *l, const char *path, const char *language, const Document *d, bool now) {
    if (!l->ready || *l->failure) return;
    char full[1024];
    absolute(l,path,full,sizeof full);
    Synced *f=NULL;
    for (int i=0; i<l->file_count; i++) if (same_path(l->files[i].path,full)) f=&l->files[i];
    if (!f) {
        if (l->file_count==l->file_capacity) {
            int capacity=l->file_capacity ? 2*l->file_capacity : 8;
            Synced *grown=SDL_realloc(l->files,(size_t)capacity*sizeof *grown);
            if (!grown) return;
            l->files=grown;
            l->file_capacity=capacity;
        }
        f=&l->files[l->file_count];
        memset(f,0,sizeof *f);
        if (!(f->path=SDL_strdup(full))) return;
        l->file_count++;
        f->changes=d->changes;
        f->version=1;
        cJSON *params=cJSON_CreateObject();
        cJSON *doc=document(full);
        cJSON_AddStringToObject(doc,"languageId",language);
        cJSON_AddNumberToObject(doc,"version",1);
        cJSON_AddStringToObject(doc,"text",d->bytes ? d->bytes : "");
        cJSON_AddItemToObject(params,"textDocument",doc);
        call(l,0,"textDocument/didOpen",params);
        remember_text(l,f,d);
    } else if (f->changes!=d->changes) {
        // Wait for a pause in typing, unless the answer is needed now.
        Uint64 tick=SDL_GetTicks();
        if (!f->pending_since) f->pending_since=tick;
        if (now || tick-f->pending_since>=300) {
            f->changes=d->changes;
            f->pending_since=0;
            cJSON *params=cJSON_CreateObject();
            cJSON *doc=document(full);
            cJSON_AddNumberToObject(doc,"version",++f->version);
            cJSON_AddItemToObject(params,"textDocument",doc);
            cJSON *change=cJSON_CreateObject();
            cJSON_AddStringToObject(change,"text",d->bytes ? d->bytes : "");
            cJSON *changes=cJSON_AddArrayToObject(params,"contentChanges");
            cJSON_AddItemToArray(changes,change);
            call(l,0,"textDocument/didChange",params);
            remember_text(l,f,d);
        }
    }
    f->seen=true;
}

void lsp_forget_unseen(Lsp *l) {
    int kept=0;
    for (int i=0; i<l->file_count; i++) {
        Synced *f=&l->files[i];
        if (f->seen) {
            f->seen=false;
            l->files[kept++]=*f;
            continue;
        }
        if (!*l->failure) {
            cJSON *params=cJSON_CreateObject();
            cJSON_AddItemToObject(params,"textDocument",document(f->path));
            call(l,0,"textDocument/didClose",params);
        }
        FileDiagnostics *gone=diagnostics_for(l,f->path,false);
        if (gone) lsp_free_diagnostics(gone);
        SDL_free(f->path);
        SDL_free(f->text);
    }
    l->file_count=kept;
}

const FileDiagnostics *lsp_diagnostics(const Lsp *l, const char *path) {
    char full[1024];
    absolute(l,path,full,sizeof full);
    return diagnostics_for((Lsp *)l,full,false);
}

// Questions about one place in a file: where is this defined, and what is it.
static int ask_at(Lsp *l, const char *method, const char *path, int line, int col) {
    if (!l->ready || *l->failure) return 0;
    char full[1024];
    absolute(l,path,full,sizeof full);
    const Synced *file=l->utf16 ? synced(l,full) : NULL;
    if (file) col=convert_column(file->text,file->length,line,col,true);
    cJSON *params=cJSON_CreateObject();
    cJSON_AddItemToObject(params,"textDocument",document(full));
    cJSON *position=cJSON_AddObjectToObject(params,"position");
    cJSON_AddNumberToObject(position,"line",line);
    cJSON_AddNumberToObject(position,"character",col);
    int id=++l->next_id;
    call(l,id,method,params);
    return id;
}

bool lsp_definition(Lsp *l, const char *path, int line, int col) {
    int id=ask_at(l,"textDocument/definition",path,line,col);
    if (!id) return false;
    l->answered=false;
    l->definition_id=id;
    return true;
}

bool lsp_hover(Lsp *l, const char *path, int line, int col) {
    int id=ask_at(l,"textDocument/hover",path,line,col);
    if (!id) return false;
    l->hover_answered=false;
    l->hover_id=id;
    return true;
}

bool lsp_completion(Lsp *l, const char *path, int line, int col) {
    int id=ask_at(l,"textDocument/completion",path,line,col);
    if (!id) return false;
    l->completion_answered=false;
    l->completion_id=id;
    absolute(l,path,l->completion_path,sizeof l->completion_path);
    return true;
}

// Completions come with UTF-16 columns from some servers; ge wants bytes.
LspCompletion *lsp_take_completion(Lsp *l, bool *answered, int *count) {
    *answered=l->completion_answered;
    *count=0;
    if (!l->completion_answered) return NULL;
    l->completion_answered=false;
    LspCompletion *items=l->completions;
    *count=l->completion_count;
    l->completions=NULL;
    l->completion_count=0;
    return items;
}

char *lsp_take_hover(Lsp *l, bool *answered) {
    *answered=l->hover_answered;
    if (!l->hover_answered) return NULL;
    l->hover_answered=false;
    char *text=l->hover;
    l->hover=NULL;
    return text;
}

bool lsp_take_definition(Lsp *l, bool *found, char *path, size_t size, int *line, int *col) {
    if (!l->answered) return false;
    l->answered=false;
    *found=l->found && l->found_path;
    if (*found) {
        SDL_strlcpy(path,l->found_path,size);
        *line=l->found_line;
        *col=l->found_col;
    }
    return true;
}

// Changes waiting for a pause in typing need the main loop to keep ticking.
bool lsp_busy(const Lsp *l) {
    for (int i=0; i<l->file_count; i++) if (l->files[i].pending_since) return true;
    return false;
}

bool lsp_same_file(const Lsp *l, const char *a, const char *b) {
    char x[1024], y[1024];
    absolute(l,a,x,sizeof x);
    absolute(l,b,y,sizeof y);
    return same_path(x,y);
}

// The file was written to disk. Servers that run a compiler's checker do so now.
void lsp_saved(Lsp *l, const char *path) {
    if (!l->ready || *l->failure) return;
    char full[1024];
    absolute(l,path,full,sizeof full);
    cJSON *params=cJSON_CreateObject();
    cJSON_AddItemToObject(params,"textDocument",document(full));
    call(l,0,"textDocument/didSave",params);
}
