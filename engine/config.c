#include "config.h"
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *names[] = {
    "none","normal","insert","append","insert_indent","append_end",
    "visual","visual_line","cut","cut_back","substitute","change_line",
    "delete","change","delete_end","change_end",
    "left","right","up","down","line_start","line_end","word","back_word","word_end","find_char","find_back","till","till_back","first_line","last_line",
    "backspace","delete_next","newline","tab",
    "open_below","open_above","yank","yank_line","put_after","put_before",
    "undo","redo","other_branch","replace_char","command","open","save","save_as","paste","split_right","split_down","cycle","close_view",
    "focus_left","focus_right","focus_up","focus_down","new_tab","close_tab",
    "tab_1","tab_2","tab_3","tab_4","tab_5","tab_6","tab_7","tab_8","tab_9",
    "explorer","terminal","size_left","size_right","size_up","size_down","half_down","half_up","find","find_next","find_prev","find_file","grep","copy_os",
    "zoom_in","zoom_out","zoom_reset","swap_left","swap_right","swap_up","swap_down","reload",
    "accept","open_right","open_tab","parent","refresh","filter","clear_filter",
    "create_file","create_folder","rename","delete_file","terminal_enter","pointer_select","pointer_move",
    "copy","put","cut_os","copy_path","move_to","mark","mark_all","extend_up","extend_down",
    "sort","toggle_hidden","pointer_toggle","pointer_range"
};

static const char *scope_names[]={
    "global","file","explorer","image","terminal","search","command","filename","filter",NULL
};

static const Theme rose_pine = {{
    0x191724, 0x1f1d2e, 0x26233a, 0x6e6a86, 0x908caa,
    0xe0def4, 0xeb6f92, 0xf6c177, 0xebbcba, 0x31748f, 0x9ccfd8,
    0xc4a7e7, 0x21202e, 0x403d52, 0x524f67
}, true, true};

static const Theme black_pink = {{
    0x000000, 0x0d0b0c, 0x1a1618, 0x6b6266, 0x8f8489,
    0xd9d2d5, 0xd98a9e, 0xd6b899, 0xe0b4c0, 0x6f8a92, 0xa9b8c4,
    0xd9a3b5, 0x120e10, 0x3a2a31, 0x2a2226
}, true, true};

static const Theme classic = {{
    0x181b21, 0x111419, 0x232832, 0x949faf, 0x949faf,
    0xd3dae5, 0x8ed7bd, 0x8ed7bd, 0x8ed7bd, 0x365574, 0x8ed7bd,
    0x8ed7bd, 0x20252e, 0x365574, 0x48505d
}, false, false};

static Keymap *config(lua_State *L) {
    return lua_touserdata(L,lua_upvalueindex(1));
}

static const char *string_arg(lua_State *L,int index) {
    luaL_checktype(L,index,LUA_TSTRING);
    size_t length;
    const char *s=lua_tolstring(L,index,&length);
    luaL_argcheck(L,length && strlen(s)==length,index,"expected a nonempty string without NUL");
    return s;
}

static int set_option(lua_State *L) {
    Keymap *map=config(L);
    const char *name=string_arg(L,1);
    if (!strcmp(name,"theme")) {
        const char *theme=string_arg(L,2);
        if (!strcmp(theme,"rose-pine")) map->theme=rose_pine;
        else if (!strcmp(theme,"black-pink")) map->theme=black_pink;
        else if (!strcmp(theme,"classic")) map->theme=classic;
        else return luaL_error(L,"unknown theme '%s'",theme);
    } else if (!strcmp(name,"syntax")) {
        luaL_checktype(L,2,LUA_TBOOLEAN);
        map->theme.syntax=lua_toboolean(L,2);
    } else if (!strcmp(name,"font")) {
        const char *font=string_arg(L,2);
        luaL_argcheck(L,strlen(font)<sizeof map->font,2,"font path too long");
        strcpy(map->font,font);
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
    return 0;
}

static int set_color(lua_State *L) {
    static const char *const roles[]={
        "base","surface","overlay","muted","subtle","text","love","gold",
        "rose","pine","foam","iris","line","selection","divider",NULL
    };
    int role=luaL_checkoption(L,1,NULL,roles);
    const char *hex=string_arg(L,2);
    luaL_argcheck(L,hex[0]=='#' && strlen(hex)==7 && strspn(hex+1,"0123456789abcdefABCDEF")==6,
                  2,"expected #RRGGBB");
    config(L)->theme.colors[role]=(unsigned)strtoul(hex+1,NULL,16);
    return 0;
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
    const char *name=string_arg(L,4);
    if (!strcmp(name,"cancel")) b.command=ESCAPE;
    else {
        int id=0;
        while (id<COMMAND_COUNT && strcmp(names[id],name)) id++;
        if (id==COMMAND_COUNT) return luaL_error(L,"unknown action '%s'",name);
        b.command=(Command)id;
    }
    for (int i=0;i<map->count;i++) {
        const Binding *old=&map->entries[i];
        if (old->scope==b.scope && old->mode==b.mode && !strcmp(old->key,key))
            return luaL_error(L,"duplicate binding for %s %s %s",scope_names[b.scope],lua_tostring(L,2),key);
    }
    if ((size_t)map->count==sizeof map->entries/sizeof map->entries[0])
        return luaL_error(L,"too many bindings (maximum 256)");
    map->entries[map->count++]=b;
    return 0;
}

typedef struct {
    Keymap map;
    const char *source,*base;
    size_t length;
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

    static const luaL_Reg options[]={{"set",set_option},{"color",set_color},{NULL,NULL}};
    lua_newtable(L);
    lua_pushlightuserdata(L,&load->map);
    luaL_setfuncs(L,options,1);
    lua_newtable(L);
    lua_pushlightuserdata(L,&load->map);
    lua_pushcclosure(L,set_keymap,1);
    lua_setfield(L,-2,"set");
    lua_setfield(L,-2,"keymap");
    lua_setglobal(L,"ge");
    if (luaL_loadbufferx(L,load->source,load->length,"@init.lua","t")!=LUA_OK)
        return lua_error(L);
    lua_call(L,0,0);
    if (!load->map.count) return luaL_error(L,"init.lua must define at least one binding");
    return 0;
}

bool load_config(Keymap *out,const char *source,size_t length,const char *base,char *message,size_t capacity) {
    ConfigLoad load={.map={.font_size=16,.resize_step=24,.theme=rose_pine},
                     .source=source,.base=base,.length=length};
    lua_State *L=luaL_newstate();
    if (!L) {
        snprintf(message,capacity,"Out of memory loading init.lua");
        return false;
    }
    lua_pushcfunction(L,evaluate);
    lua_pushlightuserdata(L,&load);
    bool ok=lua_pcall(L,1,0,0)==LUA_OK;
    if (ok) *out=load.map;
    else {
        const char *why=lua_tostring(L,-1);
        snprintf(message,capacity,"%s",why ? why : "init.lua raised a non-string error");
    }
    lua_close(L);
    return ok;
}
