#include "config.h"
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Each name is written beside its command, so adding a command anywhere in the enum cannot
// shift the names of the ones after it. load_config checks that none was left out.
static const char *const names[COMMAND_COUNT] = {
    [NONE]="none", [ESCAPE]="normal", [ENTER_INSERT]="insert", [APPEND]="append",
    [INDENT_INSERT]="insert_indent", [END_INSERT]="append_end", [SELECT_CHAR]="visual",
    [SELECT_LINE]="visual_line", [CUT]="cut", [CUT_BACK]="cut_back", [SUBSTITUTE]="substitute",
    [CHANGE_LINE]="change_line", [DELETE_OP]="delete", [CHANGE_OP]="change", [DELETE_END]="delete_end",
    [CHANGE_END]="change_end", [MOVE_LEFT]="left", [MOVE_RIGHT]="right", [MOVE_UP]="up",
    [MOVE_DOWN]="down", [START]="line_start", [FINISH]="line_end", [WORD_F]="word",
    [BACK_WORD]="back_word", [WORD_END]="word_end", [CHAR_F]="find_char", [CHAR_BACK]="find_back",
    [TILL_F]="till", [TILL_BACK]="till_back", [FIRST_LINE]="first_line", [LAST_LINE]="last_line",
    [BIG_WORD]="big_word", [BIG_BACK]="big_back_word", [BIG_END]="big_word_end",
    [MATCH_PAIR]="match_pair", [SCREEN_TOP]="screen_top", [SCREEN_BOTTOM]="screen_bottom",
    [FIRST_MATCH]="first_match", [NEXT_USE]="next_use", [PARAGRAPH_UP]="paragraph_up",
    [PARAGRAPH_DOWN]="paragraph_down", [LINE_TEXT]="line_text", [REPEAT_SEEK]="repeat_find",
    [REVERSE_SEEK]="reverse_find", [ERASE]="backspace", [REMOVE_NEXT]="delete_next",
    [NEWLINE]="newline", [TAB_CHAR]="tab", [LITERAL_TAB]="literal_tab", [BELOW]="open_below", [ABOVE]="open_above", [YANK]="yank",
    [YANK_LINE]="yank_line", [PUT_AFTER]="put_after", [PUT_BEFORE]="put_before", [UNDO_EDIT]="undo",
    [REDO_EDIT]="redo", [OTHER_BRANCH]="other_branch", [REPLACE_CHAR]="replace_char",
    [JOIN_LINES]="join_lines", [REPLACE_MODE]="replace_mode", [SWAP_CASE]="swap_case",
    [INDENT]="indent", [OUTDENT]="outdent", [LINES_UP]="lines_up", [LINES_DOWN]="lines_down",
    [CENTER_VIEW]="center_view", [ERASE_WORD]="delete_word_back", [REMOVE_WORD]="delete_word",
    [ERASE_LINE]="delete_to_line_start", [WORD_LEFT]="word_left", [WORD_RIGHT]="word_right",
    [TOP_OF_FILE]="file_start", [END_OF_FILE]="file_end", [SMART_HOME]="smart_home",
    [COMMAND_LINE]="shell", [OPEN_FILE]="open", [SAVE_FILE]="save", [SAVE_AS]="save_as",
    [PASTE]="paste", [SPLIT_RIGHT]="split_right", [SPLIT_DOWN]="split_down", [CYCLE]="cycle",
    [CLOSE_VIEW]="close_view", [FOCUS_LEFT]="focus_left", [FOCUS_RIGHT]="focus_right",
    [FOCUS_UP]="focus_up", [FOCUS_DOWN]="focus_down", [NEW_TAB]="new_tab", [CLOSE_TAB]="close_tab",
    [TAB_1]="tab_1", [TAB_2]="tab_2", [TAB_3]="tab_3", [TAB_4]="tab_4", [TAB_5]="tab_5",
    [TAB_6]="tab_6", [TAB_7]="tab_7", [TAB_8]="tab_8", [TAB_9]="tab_9", [EXPLORER]="explorer",
    [TERMINAL]="terminal", [SIZE_LEFT]="size_left", [SIZE_RIGHT]="size_right", [SIZE_UP]="size_up",
    [SIZE_DOWN]="size_down", [HALF_DOWN]="half_down", [HALF_UP]="half_up", [FIND_TEXT]="find",
    [FIND_NEXT]="find_next", [FIND_PREV]="find_prev", [FIND_FILE]="find_file", [GREP_FILES]="grep",
    [COPY_OS]="copy_os", [ZOOM_IN]="zoom_in", [ZOOM_OUT]="zoom_out", [ZOOM_RESET]="zoom_reset",
    [SWAP_LEFT]="swap_left", [SWAP_RIGHT]="swap_right", [SWAP_UP]="swap_up", [SWAP_DOWN]="swap_down",
    [RELOAD]="reload", [ACCEPT]="accept", [ACCEPT_RIGHT]="open_right", [ACCEPT_TAB]="open_tab",
    [PARENT_DIR]="parent", [REFRESH_DIR]="refresh", [FILTER_DIR]="filter",
    [CLEAR_FILTER]="clear_filter", [CREATE_ENTRY]="create_file", [CREATE_FOLDER]="create_folder",
    [RENAME_ENTRY]="rename", [DELETE_ENTRY]="delete_file", [TERM_ENTER]="terminal_enter",
    [POINTER_SELECT]="pointer_select", [POINTER_MOVE]="pointer_move", [COPY_FILES]="copy",
    [PUT_FILES]="put", [CUT_OS]="cut_os", [COPY_PATH]="copy_path", [MOVE_TO]="move_to",
    [MARK_ENTRY]="mark", [MARK_ALL]="mark_all", [EXTEND_UP]="extend_up", [EXTEND_DOWN]="extend_down",
    [SORT_DIR]="sort", [TOGGLE_HIDDEN]="toggle_hidden", [POINTER_TOGGLE]="pointer_toggle",
    [POINTER_RANGE]="pointer_range", [JUMP_BACK]="jump_back", [JUMP_FORWARD]="jump_forward",
    [RECORD_MACRO]="record_macro", [PLAY_MACRO]="play_macro", [REPLAY_MACRO]="replay_macro",
    [GREP_WORD]="grep_word", [SEARCH_BACK]="search_back", [REPEAT_CHANGE]="repeat_change",
    [NEXT_TAB]="next_tab", [PREVIOUS_TAB]="previous_tab", [NEW_WINDOW]="open_folder_window",
    [MAXIMIZE_WINDOW]="maximize", [SET_CWD]="set_cwd", [FULLSCREEN]="fullscreen", [DEFINITION]="definition", [HOVER]="hover", [NEXT_ERROR]="next_error",
    [PREVIOUS_ERROR]="previous_error", [BOOKMARKS]="bookmarks", [BOOKMARK_ADD]="bookmark_add",
    [BOOKMARK_1]="bookmark_1", [BOOKMARK_2]="bookmark_2", [BOOKMARK_3]="bookmark_3",
    [BOOKMARK_4]="bookmark_4", [BOOKMARK_5]="bookmark_5", [BOOKMARK_6]="bookmark_6",
    [BOOKMARK_7]="bookmark_7", [BOOKMARK_8]="bookmark_8", [BOOKMARK_9]="bookmark_9",
    [LUA_EXECUTOR]="lua_executor", [COMMAND_PROMPT]="command_line", [NEW_TERMINAL]="new_terminal", [NEW_EXPLORER]="new_explorer",
    [REVEAL_IN_EXPLORER]="reveal_in_explorer", [COMMAND_PALETTE]="command_palette", [COMPLETE]="complete", [RUN_LUA]="<function>",
};

static const char *const scope_names[SCOPE_COUNT+1]={
    [S_GLOBAL]="global",[S_FILE]="file",[S_EXPLORER]="explorer",[S_IMAGE]="image",[S_TERMINAL]="terminal",
    [S_SEARCH]="search",[S_COMMAND]="command",[S_FILENAME]="filename",[S_FILTER]="filter",[S_POPUP]="popup",
    [S_COMPLETE]="complete",
    [SCOPE_COUNT]=NULL
};

static const Theme rose_pine = {{
    0x191724, 0x1f1d2e, 0x26233a, 0x6e6a86, 0x908caa,
    0xe0def4, 0xeb6f92, 0xf6c177, 0xebbcba, 0x31748f, 0x9ccfd8,
    0xc4a7e7, 0x21202e, 0x403d52, 0x524f67
}, true, true};

// Pinks (love, rose, iris) and the pink-tinted line, selection and divider are deeper than they
// once were, so the accents show; everything else stays as calm as before.
static const Theme black_pink = {{
    0x000000, 0x0d0b0c, 0x1a1618, 0x6b6266, 0x8f8489,
    0xd9d2d5, 0xee7a9c, 0xd6b899, 0xf2a2c0, 0x6f8a92, 0xa9b8c4,
    0xeb93b6, 0x170f13, 0x4a2638, 0x3a2430
}, true, true};

static const Theme classic = {{
    0x181b21, 0x111419, 0x232832, 0x949faf, 0x949faf,
    0xd3dae5, 0x8ed7bd, 0x8ed7bd, 0x8ed7bd, 0x365574, 0x8ed7bd,
    0x8ed7bd, 0x20252e, 0x365574, 0x48505d
}, false, false};

// Lua aliases and user-defined functions share this target across startup and live calls.
typedef struct {
    Keymap *map;
    ApplySetting apply;
    void *user;
    bool loaded;
} SettingsTarget;
static char target_key;

static SettingsTarget *settings(lua_State *L) {
    SettingsTarget *target=lua_touserdata(L,lua_upvalueindex(1));
    if (!target->map) luaL_error(L,"editor settings are inactive");
    return target;
}

static Keymap *config(lua_State *L) {
    SettingsTarget *target=settings(L);
    if (target->loaded) luaL_error(L,"keymaps, syntax definitions and language servers are registered in init.lua");
    return target->map;
}

static const char *apply_setting(SettingsTarget *target,const char *name) {
    return target->apply ? target->apply(target->user,name) : NULL;
}

void activate_settings(Keymap *map, ApplySetting apply, void *user) {
    lua_State *L=map->lua;
    lua_rawgetp(L,LUA_REGISTRYINDEX,&target_key);
    SettingsTarget *target=lua_touserdata(L,-1);
    target->map=map;
    target->apply=apply;
    target->user=user;
    lua_pop(L,1);
}

static const char *string_arg(lua_State *L,int index) {
    luaL_checktype(L,index,LUA_TSTRING);
    size_t length;
    const char *s=lua_tolstring(L,index,&length);
    luaL_argcheck(L,length && strlen(s)==length,index,"expected a nonempty string without NUL");
    return s;
}

static const char *const roles[]={
    "base","surface","overlay","muted","subtle","text","love","gold",
    "rose","pine","foam","iris","line","selection","divider",NULL
};

// Validate the whole table before changing a live dock.
static void configure_chat(lua_State *L, ChatSettings *settings) {
    ChatSettings next=*settings;
    luaL_checktype(L,2,LUA_TTABLE);
    lua_pushnil(L);
    while (lua_next(L,2)) {
        const char *field=string_arg(L,-2);
        if (!strcmp(field,"width")) {
            lua_Integer width=luaL_checkinteger(L,-1);
            if (width!=0 && (width<200 || width>4096))
                luaL_error(L,"chat.width must be 0 or 200..4096");
            next.width=(int)width;
        } else if (!strcmp(field,"prefill") || !strcmp(field,"hints")) {
            luaL_checktype(L,-1,LUA_TBOOLEAN);
            if (!strcmp(field,"prefill")) next.prefill=lua_toboolean(L,-1);
            else next.hints=lua_toboolean(L,-1);
        } else if (!strcmp(field,"name_color") || !strcmp(field,"user_color")) {
            ThemeRole role=(ThemeRole)luaL_checkoption(L,-1,NULL,roles);
            if (!strcmp(field,"name_color")) next.name_color=role;
            else next.user_color=role;
        } else {
            char *dst=NULL;
            size_t cap=sizeof next.name;
            if (!strcmp(field,"name")) dst=next.name;
            else if (!strcmp(field,"user")) dst=next.user;
            else if (!strcmp(field,"title")) dst=next.title;
            else if (!strcmp(field,"placeholder")) {
                dst=next.placeholder;
                cap=sizeof next.placeholder;
            } else luaL_error(L,"unknown chat setting '%s'",field);
            const char *value=string_arg(L,-1);
            if (strlen(value)>=cap || strpbrk(value,"\r\n\t"))
                luaL_error(L,"chat.%s must fit on one line under %d bytes",field,(int)cap);
            strcpy(dst,value);
        }
        lua_pop(L,1);
    }
    *settings=next;
}

static int set_option(lua_State *L) {
    SettingsTarget *target=settings(L);
    Keymap *map=target->map;
    const char *name=string_arg(L,1);
    // The native window and font calls can fail. Keep their committed values for rollback.
    int old_size=map->font_size;
    bool old_borderless=map->borderless;
    char old_font[sizeof map->font];
    if (!strcmp(name,"font")) strcpy(old_font,map->font);
    if (!strcmp(name,"chat")) configure_chat(L,&map->chat);
    else if (!strcmp(name,"theme")) {
        const char *theme=string_arg(L,2);
        if (!strcmp(theme,"rose-pine")) map->theme=rose_pine;
        else if (!strcmp(theme,"black-pink")) map->theme=black_pink;
        else if (!strcmp(theme,"classic")) map->theme=classic;
        else return luaL_error(L,"unknown theme '%s'",theme);
    } else if (!strcmp(name,"borderless")) {
        luaL_checktype(L,2,LUA_TBOOLEAN);
        map->borderless=lua_toboolean(L,2);
    } else if (!strcmp(name,"center_half_page") || !strcmp(name,"auto_indent")) {
        luaL_checktype(L,2,LUA_TBOOLEAN);
        if (!strcmp(name,"auto_indent")) map->auto_indent=lua_toboolean(L,2);
        else map->center_half_page=lua_toboolean(L,2);
    } else if (!strcmp(name,"terminal_scrollback")) {
        lua_Integer value=luaL_checkinteger(L,2);
        luaL_argcheck(L,value>=0 && value<=1000000,2,"terminal_scrollback must be 0..1000000");
        map->scrollback=(int)value;
    } else if (!strcmp(name,"scroll_margin")) {
        lua_Integer value=luaL_checkinteger(L,2);
        luaL_argcheck(L,value>=0 && value<=100,2,"scroll_margin must be 0..100");
        map->scroll_margin=(int)value;
    } else if (!strcmp(name,"terminal_word_keys")) {
        const char *style=string_arg(L,2);
        if (!strcmp(style,"readline")) map->readline_words=true;
        else if (!strcmp(style,"windows")) map->readline_words=false;
        else return luaL_error(L,"terminal_word_keys must be \"readline\" or \"windows\"");
    } else if (!strcmp(name,"syntax")) {
        luaL_checktype(L,2,LUA_TBOOLEAN);
        map->theme.syntax=lua_toboolean(L,2);
    } else if (!strcmp(name,"font")) {
        const char *font=string_arg(L,2);
        luaL_argcheck(L,strlen(font)<sizeof map->font,2,"font path too long");
        strcpy(map->font,font);
    } else if (!strcmp(name,"tab_width")) {
        lua_Integer value=luaL_checkinteger(L,2);
        luaL_argcheck(L,value>=1 && value<=16,2,"tab_width must be 1..16");
        map->tab_width=(int)value;
    } else if (!strcmp(name,"font_size") || !strcmp(name,"resize_step")) {
        lua_Integer value=luaL_checkinteger(L,2);
        if (!strcmp(name,"font_size")) {
            luaL_argcheck(L,value>=8 && value<=48,2,"font_size must be 8..48");
            map->font_size=(int)value;
        } else {
            luaL_argcheck(L,value>=1 && value<=256,2,"resize_step must be 1..256");
            map->resize_step=(int)value;
        }
    } else return luaL_error(L,"unknown option '%s'",name);
    const char *problem=apply_setting(target,name);
    if (problem) {
        if (!strcmp(name,"font")) strcpy(map->font,old_font);
        map->font_size=old_size;
        map->borderless=old_borderless;
        return luaL_error(L,"%s",problem);
    }
    return 0;
}

static int set_color(lua_State *L) {
    int role=luaL_checkoption(L,1,NULL,roles);
    const char *hex=string_arg(L,2);
    luaL_argcheck(L,hex[0]=='#' && strlen(hex)==7 && strspn(hex+1,"0123456789abcdefABCDEF")==6,
                  2,"expected #RRGGBB");
    SettingsTarget *target=settings(L);
    target->map->theme.colors[role]=(unsigned)strtoul(hex+1,NULL,16);
    apply_setting(target,"theme");
    return 0;
}

static int option_index(lua_State *L,const char *name,const char *const *choices) {
    for (int i=0;choices[i];i++) if (!strcmp(name,choices[i])) return i;
    return luaL_error(L,"unknown value '%s'",name);
}

// ge.background(path, {fit=, opacity=, tint=, interval=, shuffle=, transition=, duration=})
static int set_background(lua_State *L) {
    static const char *const keys[]={"fit","opacity","tint","interval","shuffle","transition","duration",NULL};
    static const char *const fits[]={"cover","contain","stretch","tile","center",NULL};
    static const char *const shows[]={"fade","slide","none",NULL};
    Wallpaper w;
    memset(&w,0,sizeof w);
    w.opacity=0.15f;
    w.duration=1;
    w.tint=0xffffff;
    w.interval=300;
    if (!lua_isnoneornil(L,1)) {
        const char *path=string_arg(L,1);
        luaL_argcheck(L,strlen(path)<sizeof w.path,1,"path too long");
        strcpy(w.path,path);
        if (!lua_isnoneornil(L,2)) {
            luaL_checktype(L,2,LUA_TTABLE);
            lua_pushnil(L);
            while (lua_next(L,2)) {
                if (lua_type(L,-2)!=LUA_TSTRING) return luaL_error(L,"background options need names");
                const char *key=lua_tostring(L,-2);
                int k=-1;
                for (int i=0;keys[i];i++) if (!strcmp(key,keys[i])) k=i;
                if (k<0) return luaL_error(L,"unknown background option '%s'",key);
                if (k==4) {
                    luaL_argcheck(L,lua_isboolean(L,-1),2,"shuffle must be true or false");
                    w.shuffle=lua_toboolean(L,-1);
                } else if (k==0 || k==2 || k==5) {
                    if (lua_type(L,-1)!=LUA_TSTRING) return luaL_error(L,"background %s must be a string",key);
                    const char *value=lua_tostring(L,-1);
                    if (k==0) w.fit=(Fit)option_index(L,value,fits);
                    else if (k==5) w.transition=(Transition)option_index(L,value,shows);
                    else {
                        if (value[0]!='#' || strlen(value)!=7 || strspn(value+1,"0123456789abcdefABCDEF")!=6)
                            return luaL_error(L,"background tint must be #RRGGBB");
                        w.tint=(unsigned)strtoul(value+1,NULL,16);
                    }
                } else {
                    if (!lua_isnumber(L,-1)) return luaL_error(L,"background %s must be a number",key);
                    double value=lua_tonumber(L,-1);
                    double low=k==3 ? 1 : 0, high=k==1 ? 1 : k==3 ? 86400 : 10;
                    if (!(value>=low && value<=high)) return luaL_error(L,"background %s must be %d..%d",key,(int)low,(int)high);
                    if (k==1) w.opacity=(float)value;
                    else if (k==3) w.interval=(int)value;
                    else w.duration=(float)value;
                }
                lua_pop(L,1);
            }
        }
    }
    SettingsTarget *target=settings(L);
    Wallpaper previous=target->map->wallpaper;
    target->map->wallpaper=w;
    const char *problem=apply_setting(target,"background");
    if (problem) {
        target->map->wallpaper=previous;
        return luaL_error(L,"%s",problem);
    }
    return 0;
}

static void copy_field(lua_State *L,const char *key,char *out,size_t size) {
    size_t length=0;
    const char *text=lua_type(L,-1)==LUA_TSTRING ? lua_tolstring(L,-1,&length) : NULL;
    if (!text) luaL_error(L,"syntax %s must be a string",key);
    if (length>=size || strlen(text)!=length) luaL_error(L,"syntax %s is too long",key);
    memcpy(out,text,length+1);
}

// ge.syntax{name=, extensions={}, keyword={}, builtin={}, constant={}, type={}, declare={},
//           line_comment=, block_comment={open, close}, strings=, escape=, directive=,
//           long_strings={{open, close}, ...}, word_chars=, markup=, properties=}
// ge.lsp{name=, command={program, arguments...}, languages={syntax names}, root_markers={file names}}
// root_markers is optional. Any number of servers, arguments and languages. Everything is checked before anything is
// allocated, because a Lua error jumps straight out and would leak what was allocated so far.
static const char *lsp_string(lua_State *L,int table,const char *key,int index) {
    if (index) lua_rawgeti(L,table,index);
    else lua_getfield(L,table,key);
    size_t length=0;
    const char *text=lua_type(L,-1)==LUA_TSTRING ? lua_tolstring(L,-1,&length) : NULL;
    if (!text || !length || strlen(text)!=length)
        luaL_error(L,index ? "lsp %s entries must be non-empty strings" : "lsp %s must be a non-empty string",key);
    lua_pop(L,1); /* the table still holds it, so the text stays valid */
    return text;
}

static int list_length(lua_State *L,int table,const char *key,bool optional) {
    lua_getfield(L,table,key);
    if (optional && lua_isnil(L,-1)) { lua_pop(L,1); return 0; }
    if (!lua_istable(L,-1)) luaL_error(L,"lsp %s must be a list",key);
    int n=(int)lua_rawlen(L,-1);
    if (!n) luaL_error(L,"lsp %s needs at least one entry",key);
    lua_pop(L,1);
    return n;
}

static int set_lsp(lua_State *L) {
    Keymap *map=config(L);
    luaL_checktype(L,1,LUA_TTABLE);
    static const char *const lists[]={"command","languages","root_markers"};
    int counts[3];
    size_t bytes=sizeof(LspServer)+strlen(lsp_string(L,1,"name",0))+1;
    for (int list=0;list<3;list++) {
        counts[list]=list_length(L,1,lists[list],list==2);
        if (!counts[list]) { bytes+=sizeof(char *); continue; }
        lua_getfield(L,1,lists[list]);
        for (int i=1;i<=counts[list];i++) bytes+=sizeof(char *)+strlen(lsp_string(L,-1,lists[list],i))+1;
        lua_pop(L,1);
        bytes+=sizeof(char *); /* each list ends in NULL, as process arguments do */
    }
    if (map->server_count==map->server_capacity) {
        int capacity=map->server_capacity ? 2*map->server_capacity : 8;
        LspServer **grown=realloc(map->servers,(size_t)capacity*sizeof *grown);
        if (!grown) return luaL_error(L,"out of memory");
        map->servers=grown;
        map->server_capacity=capacity;
    }
    LspServer *server=malloc(bytes);
    if (!server) return luaL_error(L,"out of memory");
    char **slots=(char **)(server+1);
    char *text=(char *)(slots+counts[0]+1+counts[1]+1+counts[2]+1);
    server->args=slots;
    server->languages=slots+counts[0]+1;
    server->markers=server->languages+counts[1]+1;
    server->arg_count=counts[0];
    server->language_count=counts[1];
    server->marker_count=counts[2];
    const char *name=lsp_string(L,1,"name",0);
    server->name=text;
    text+=strlen(name)+1;
    memcpy(server->name,name,strlen(name)+1);
    for (int list=0;list<3;list++) {
        char **out=list==0 ? server->args : list==1 ? server->languages : server->markers;
        out[counts[list]]=NULL;
        if (!counts[list]) continue;
        lua_getfield(L,1,lists[list]);
        for (int i=1;i<=counts[list];i++) {
            const char *item=lsp_string(L,-1,lists[list],i);
            size_t n=strlen(item)+1;
            memcpy(text,item,n);
            out[i-1]=text;
            text+=n;
        }
        out[counts[list]]=NULL;
        lua_pop(L,1);
    }
    map->servers[map->server_count++]=server;
    return 0;
}

static void free_servers(Keymap *map) {
    for (int i=0;i<map->server_count;i++) free(map->servers[i]);
    free(map->servers);
    map->servers=NULL;
    map->server_count=map->server_capacity=0;
}

bool same_servers(const Keymap *a,const Keymap *b) {
    if (a->server_count!=b->server_count) return false;
    for (int i=0;i<a->server_count;i++) {
        const LspServer *x=a->servers[i], *y=b->servers[i];
        if (strcmp(x->name,y->name) || x->arg_count!=y->arg_count || x->language_count!=y->language_count)
            return false;
        for (int j=0;j<x->arg_count;j++) if (strcmp(x->args[j],y->args[j])) return false;
        for (int j=0;j<x->language_count;j++) if (strcmp(x->languages[j],y->languages[j])) return false;
        if (x->marker_count!=y->marker_count) return false;
        for (int j=0;j<x->marker_count;j++) if (strcmp(x->markers[j],y->markers[j])) return false;
    }
    return true;
}

// Group a language's words by first byte, keeping their order within each group, so the
// highlighter compares a name only with the words that start the same way.
static void index_words(Syntax *s, Word *words) {
    unsigned short counts[256]={0};
    for (int i=0;i<s->count;i++) counts[(unsigned char)words[i].text[0]]++;
    s->letters[0]=0;
    for (int c=0;c<256;c++) s->letters[c+1]=(unsigned short)(s->letters[c]+counts[c]);
    // An insertion sort is stable, and a language has at most a few hundred words.
    for (int i=1;i<s->count;i++) {
        Word w=words[i];
        int j=i;
        while (j>0 && (unsigned char)words[j-1].text[0]>(unsigned char)w.text[0]) { words[j]=words[j-1]; j--; }
        words[j]=w;
    }
}

static int set_syntax(lua_State *L) {
    static const char *const lists[]={"keyword","builtin","constant","type","declare",NULL};
    Keymap *map=config(L);
    luaL_checktype(L,1,LUA_TTABLE);
    if (map->syntax_count==MAX_SYNTAXES) return luaL_error(L,"too many syntax definitions (maximum %d)",MAX_SYNTAXES);
    Syntax s;
    memset(&s,0,sizeof s);
    s.first=map->word_count;
    lua_pushnil(L);
    while (lua_next(L,1)) {
        if (lua_type(L,-2)!=LUA_TSTRING) return luaL_error(L,"syntax fields need names");
        const char *key=lua_tostring(L,-2);
        int list=-1;
        for (int i=0;lists[i];i++) if (!strcmp(key,lists[i])) list=i;
        if (list>=0 || !strcmp(key,"extensions")) {
            if (!lua_istable(L,-1)) return luaL_error(L,"syntax %s must be a list of words",key);
            lua_Integer n=(lua_Integer)lua_rawlen(L,-1);
            for (lua_Integer i=1;i<=n;i++) {
                lua_rawgeti(L,-1,i);
                size_t length;
                const char *word=lua_type(L,-1)==LUA_TSTRING ? lua_tolstring(L,-1,&length) : NULL;
                if (!word || !length) return luaL_error(L,"syntax %s must hold only words",key);
                if (list<0) {
                    if (*word=='.') { word++; length--; }
                    if (s.extension_count==8 || length>=sizeof s.extensions[0])
                        return luaL_error(L,"syntax extensions: at most 8, each under 12 letters");
                    memcpy(s.extensions[s.extension_count++],word,length+1);
                } else {
                    if (map->word_count==MAX_WORDS) return luaL_error(L,"too many syntax words (maximum %d)",MAX_WORDS);
                    if (length>=sizeof map->words[0].text) return luaL_error(L,"syntax word '%s' is too long",word);
                    Word *w=&map->words[map->word_count++];
                    memcpy(w->text,word,length+1);
                    w->kind=(unsigned char)list;
                    w->length=(unsigned char)length;
                }
                lua_pop(L,1);
            }
        } else if (!strcmp(key,"block_comment")) {
            if (!lua_istable(L,-1) || lua_rawlen(L,-1)!=2) return luaL_error(L,"syntax block_comment must be {open, close}");
            lua_rawgeti(L,-1,1);
            copy_field(L,key,s.block_open,sizeof s.block_open);
            lua_pop(L,1);
            lua_rawgeti(L,-1,2);
            copy_field(L,key,s.block_close,sizeof s.block_close);
            lua_pop(L,1);
        } else if (!strcmp(key,"long_strings")) {
            if (!lua_istable(L,-1) || lua_rawlen(L,-1)>2) return luaL_error(L,"syntax long_strings must hold at most 2 {open, close} pairs");
            for (lua_Integer i=1;i<=(lua_Integer)lua_rawlen(L,-1);i++) {
                lua_rawgeti(L,-1,i);
                if (!lua_istable(L,-1) || lua_rawlen(L,-1)!=2) return luaL_error(L,"syntax long_strings must hold {open, close} pairs");
                lua_rawgeti(L,-1,1);
                copy_field(L,key,s.long_open[s.long_count],sizeof s.long_open[0]);
                lua_pop(L,1);
                lua_rawgeti(L,-1,2);
                copy_field(L,key,s.long_close[s.long_count],sizeof s.long_close[0]);
                lua_pop(L,2);
                s.long_count++;
            }
        } else if (!strcmp(key,"markup") || !strcmp(key,"properties")) {
            luaL_checktype(L,-1,LUA_TBOOLEAN);
            if (!strcmp(key,"markup")) s.markup=lua_toboolean(L,-1);
            else s.properties=lua_toboolean(L,-1);
        } else if (!strcmp(key,"word_chars")) copy_field(L,key,s.word_chars,sizeof s.word_chars);
        else if (!strcmp(key,"name")) copy_field(L,key,s.name,sizeof s.name);
        else if (!strcmp(key,"line_comment")) copy_field(L,key,s.line_comment,sizeof s.line_comment);
        else if (!strcmp(key,"strings")) copy_field(L,key,s.quotes,sizeof s.quotes);
        else if (!strcmp(key,"directive")) copy_field(L,key,s.directive,sizeof s.directive);
        else if (!strcmp(key,"escape")) {
            char escape[2];
            copy_field(L,key,escape,sizeof escape);
            s.escape=escape[0];
        } else return luaL_error(L,"unknown syntax field '%s'",key);
        lua_pop(L,1);
    }
    if (!*s.name) return luaL_error(L,"syntax needs a name");
    if (!s.extension_count) return luaL_error(L,"syntax '%s' needs extensions",s.name);
    for (int i=0;i<map->syntax_count;i++)
        if (!strcmp(map->syntaxes[i].name,s.name)) return luaL_error(L,"syntax '%s' is defined twice",s.name);
    s.count=map->word_count-s.first;
    index_words(&s,map->words+s.first);
    map->syntaxes[map->syntax_count++]=s;
    return 0;
}

const char *command_name(Command cmd) { return names[cmd]; }

Command command_named(const char *name) {
    if (!strcmp(name,"cancel")) return ESCAPE;
    for (int id=0;id<COMMAND_COUNT;id++) if (names[id] && !strcmp(names[id],name)) return (Command)id;
    return NONE;
}

void key_modifiers(char *key, bool legacy) {
    static const char *const prefixes[]={"ctrl+","alt+","shift+"};
    for (char *p=key; *p;) {
        size_t length=0;
        for (size_t i=0;i<sizeof prefixes/sizeof prefixes[0];i++) {
            const char *prefix=prefixes[i];
            size_t n=strlen(prefix);
            if (tolower((unsigned char)*p)==*prefix && !strncmp(p+1,prefix+1,n-1)) {
                *p=legacy ? (char)toupper(*prefix) : *prefix;
                length=n;
                break;
            }
        }
        if (length) p+=length;
        else {
            p=strchr(p,',');
            if (!p) break;
            p++;
        }
    }
}

static int set_keymap(lua_State *L) {
    static const char *const modes[]={"normal","insert","visual","all",NULL};
    static const Mode mode_ids[]={NORMAL,INSERT,VISUAL,ANY};
    Keymap *map=config(L);
    Binding b={0};
    string_arg(L,1);
    b.scope=(Scope)luaL_checkoption(L,1,NULL,scope_names);
    string_arg(L,2);
    b.mode=mode_ids[luaL_checkoption(L,2,NULL,modes)];
    const char *key=string_arg(L,3);
    luaL_argcheck(L,strlen(key)<sizeof b.key && !strpbrk(key," \r\t\n"),3,"invalid key or sequence");
    strcpy(b.key,key);
    key_modifiers(b.key,false);
    // The action is a name, or a function to call.
    bool function=lua_isfunction(L,4);
    if (function) b.command=RUN_LUA;
    else {
        const char *name=string_arg(L,4);
        b.command=command_named(name);
        if (b.command==NONE || b.command==RUN_LUA) return luaL_error(L,"unknown action '%s'",name);
    }
    for (int i=0;i<map->count;i++) {
        const Binding *old=&map->entries[i];
        if (old->scope==b.scope && old->mode==b.mode && !strcmp(old->key,b.key))
            return luaL_error(L,"duplicate binding for %s %s %s",scope_names[b.scope],lua_tostring(L,2),key);
    }
    if ((size_t)map->count==sizeof map->entries/sizeof map->entries[0])
        return luaL_error(L,"too many bindings (maximum 1024)");
    if (function) {
        lua_pushvalue(L,4);
        b.ref=luaL_ref(L,LUA_REGISTRYINDEX);
    }
    map->entries[map->count++]=b;
    return 0;
}

typedef struct {
    Keymap map;
    const char *source,*base;
    size_t length;
    void (*api)(lua_State *L, void *user); /* adds the functions keys can call to ge */
    void *user;
} ConfigLoad;

static int evaluate(lua_State *L) {
    ConfigLoad *load=lua_touserdata(L,1);
    luaL_openlibs(L);
    lua_getglobal(L,"package");
    lua_pushfstring(L,"%slua/?.lua;%slua/?/init.lua",load->base,load->base);
    lua_setfield(L,-2,"path");
    lua_pushliteral(L,"");
    lua_setfield(L,-2,"cpath");
    lua_pop(L,1);

    static const luaL_Reg options[]={{"set",set_option},{"color",set_color},{"background",set_background},{"syntax",set_syntax},{"lsp",set_lsp},{NULL,NULL}};
    lua_newtable(L);
    SettingsTarget *target=lua_newuserdatauv(L,sizeof *target,0);
    *target=(SettingsTarget){.map=&load->map};
    lua_pushvalue(L,-1);
    lua_rawsetp(L,LUA_REGISTRYINDEX,&target_key);
    luaL_setfuncs(L,options,1);
    lua_newtable(L);
    lua_rawgetp(L,LUA_REGISTRYINDEX,&target_key);
    lua_pushcclosure(L,set_keymap,1);
    lua_setfield(L,-2,"set");
    lua_setfield(L,-2,"keymap");
    lua_setglobal(L,"ge");
    if (load->api) load->api(L,load->user);
    if (luaL_loadbufferx(L,load->source,load->length,"@init.lua","t")!=LUA_OK)
        return lua_error(L);
    lua_call(L,0,0);
    if (!load->map.count) return luaL_error(L,"init.lua must define at least one binding");
    return 0;
}

bool load_config(Keymap *out,const char *source,size_t length,const char *base,char *message,size_t capacity,
                 void (*api)(lua_State *L, void *user), void *user) {
#ifdef _WIN32
    bool readline=false;
#else
    bool readline=true;
#endif
    for (int id=0;id<COMMAND_COUNT;id++)
        if (!names[id]) {
            snprintf(message,capacity,"Command %d has no name in config.c",id);
            return false;
        }
    ConfigLoad load={.map={.font_size=16,.resize_step=24,.tab_width=4,.theme=rose_pine,.scroll_margin=8,
                           .center_half_page=true,.auto_indent=true,.readline_words=readline,
                           .chat={.name="Astra",.user="You",.title="Chat",.placeholder="Ask a question...",
                                  .name_color=THEME_IRIS,.user_color=THEME_FOAM,.prefill=true,.hints=true},
                           .scrollback=10000},
                     .source=source,.base=base,.length=length,.api=api,.user=user};
    lua_State *L=luaL_newstate();
    if (!L) {
        snprintf(message,capacity,"Out of memory loading init.lua");
        return false;
    }
    lua_pushcfunction(L,evaluate);
    lua_pushlightuserdata(L,&load);
    bool ok=lua_pcall(L,1,0,0)==LUA_OK;
    if (ok) {
        // Keys may call functions from init.lua, so its state lives on with the Keymap.
        lua_rawgetp(L,LUA_REGISTRYINDEX,&target_key);
        SettingsTarget *target=lua_touserdata(L,-1);
        target->map=NULL;
        target->loaded=true;
        lua_pop(L,1);
        load.map.lua=L;
        *out=load.map;
        return true;
    }
    const char *why=lua_tostring(L,-1);
    snprintf(message,capacity,"%s",why ? why : "init.lua raised a non-string error");
    lua_close(L);
    free_servers(&load.map);
    return false;
}

void free_config(Keymap *map) {
    free_servers(map);
    if (!map->lua) return;
    lua_rawgetp(map->lua,LUA_REGISTRYINDEX,&target_key);
    SettingsTarget *target=lua_touserdata(map->lua,-1);
    target->map=NULL;
    lua_pop(map->lua,1);
    lua_close(map->lua);
    map->lua=NULL;
}
