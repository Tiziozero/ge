#pragma once
#include "editor.h"

typedef enum { S_GLOBAL,S_FILE,S_EXPLORER,S_IMAGE,S_TERMINAL,S_SEARCH,S_COMMAND,S_FILENAME,S_FILTER,S_POPUP,S_COMPLETE,SCOPE_COUNT } Scope;
typedef enum { NORMAL, INSERT, VISUAL, LINES, ANY } Mode;
typedef enum {
    NONE, ESCAPE, ENTER_INSERT, APPEND, INDENT_INSERT, END_INSERT,
    SELECT_CHAR, SELECT_LINE, CUT, CUT_BACK, SUBSTITUTE, CHANGE_LINE,
    DELETE_OP, CHANGE_OP, DELETE_END, CHANGE_END,
    MOVE_LEFT, MOVE_RIGHT, MOVE_UP, MOVE_DOWN, START, FINISH, WORD_F, BACK_WORD, WORD_END, CHAR_F, CHAR_BACK, TILL_F, TILL_BACK, FIRST_LINE, LAST_LINE,
    BIG_WORD, BIG_BACK, BIG_END, MATCH_PAIR, SCREEN_TOP, SCREEN_BOTTOM, FIRST_MATCH, NEXT_USE,
    PARAGRAPH_UP, PARAGRAPH_DOWN, LINE_TEXT, REPEAT_SEEK, REVERSE_SEEK,
    ERASE, REMOVE_NEXT, NEWLINE, TAB_CHAR, LITERAL_TAB,
    BELOW, ABOVE, YANK, YANK_LINE, PUT_AFTER, PUT_BEFORE, UNDO_EDIT, REDO_EDIT, OTHER_BRANCH, REPLACE_CHAR, JOIN_LINES, REPLACE_MODE,
    SWAP_CASE, INDENT, OUTDENT, LINES_UP, LINES_DOWN, CENTER_VIEW,
    ERASE_WORD, REMOVE_WORD, ERASE_LINE, WORD_LEFT, WORD_RIGHT, TOP_OF_FILE, END_OF_FILE, SMART_HOME,
    COMMAND_LINE, OPEN_FILE, SAVE_FILE, SAVE_AS, PASTE, SPLIT_RIGHT, SPLIT_DOWN, CYCLE, CLOSE_VIEW,
    FOCUS_LEFT, FOCUS_RIGHT, FOCUS_UP, FOCUS_DOWN, NEW_TAB, CLOSE_TAB,
    TAB_1, TAB_2, TAB_3, TAB_4, TAB_5, TAB_6, TAB_7, TAB_8, TAB_9,
    EXPLORER, TERMINAL, SIZE_LEFT, SIZE_RIGHT, SIZE_UP, SIZE_DOWN, HALF_DOWN, HALF_UP, FIND_TEXT, FIND_NEXT, FIND_PREV, FIND_FILE, GREP_FILES, COPY_OS,
    ZOOM_IN, ZOOM_OUT, ZOOM_RESET, SWAP_LEFT, SWAP_RIGHT, SWAP_UP, SWAP_DOWN, RELOAD,
    ACCEPT, ACCEPT_RIGHT, ACCEPT_TAB, PARENT_DIR, REFRESH_DIR, FILTER_DIR, CLEAR_FILTER,
    CREATE_ENTRY, CREATE_FOLDER, RENAME_ENTRY, DELETE_ENTRY, TERM_ENTER, POINTER_SELECT, POINTER_MOVE,
    COPY_FILES, PUT_FILES, CUT_OS, COPY_PATH, MOVE_TO, MARK_ENTRY, MARK_ALL, EXTEND_UP, EXTEND_DOWN,
    SORT_DIR, TOGGLE_HIDDEN, POINTER_TOGGLE, POINTER_RANGE,
    JUMP_BACK, JUMP_FORWARD, RECORD_MACRO, PLAY_MACRO, REPLAY_MACRO, GREP_WORD, SEARCH_BACK, REPEAT_CHANGE, NEXT_TAB, PREVIOUS_TAB, NEW_WINDOW, FULLSCREEN, MAXIMIZE_WINDOW, SET_CWD, DEFINITION, HOVER, NEXT_ERROR, PREVIOUS_ERROR,
    BOOKMARKS, BOOKMARK_ADD, BOOKMARK_1, BOOKMARK_2, BOOKMARK_3, BOOKMARK_4, BOOKMARK_5, BOOKMARK_6, BOOKMARK_7, BOOKMARK_8, BOOKMARK_9,
    COMMAND_PALETTE, LUA_EXECUTOR, COMMAND_PROMPT, NEW_TERMINAL, NEW_EXPLORER, REVEAL_IN_EXPLORER, COMPLETE, RUN_LUA, COMMAND_COUNT
} Command;

typedef struct {
    Mode mode;
    Command pending, seeking, last_seek;
    char target[8], seek_target[8];
    size_t anchor;
    unsigned count, prefix;
    int rows;       /* lines on screen, for moving to its top or bottom */
    bool inner;     /* "i" was typed after change or yank, so a word comes next */
    bool overwrite; /* typing replaces text while in Insert */
    bool failed;    /* the last motion went nowhere, which ends a macro */
    bool auto_indent; /* new lines are indented by how many brackets are open there */
    const struct Syntax *syntax; /* the file's rules, so brackets in strings and comments are skipped */
} Modal;

typedef enum {
    THEME_BASE, THEME_SURFACE, THEME_OVERLAY, THEME_MUTED, THEME_SUBTLE,
    THEME_TEXT, THEME_LOVE, THEME_GOLD, THEME_ROSE, THEME_PINE, THEME_FOAM,
    THEME_IRIS, THEME_LINE, THEME_SELECTION, THEME_DIVIDER, THEME_COUNT
} ThemeRole;
typedef struct { unsigned colors[THEME_COUNT]; bool syntax, terminal_palette; } Theme;

typedef enum { FIT_COVER, FIT_CONTAIN, FIT_STRETCH, FIT_TILE, FIT_CENTER } Fit;
typedef enum { SHOW_FADE, SHOW_SLIDE, SHOW_NONE } Transition;
// A background image, or a folder of them shown as a slideshow. An empty path means none.
typedef struct {
    char path[1024];
    Fit fit;
    float opacity, duration;  /* duration: seconds a transition takes */
    unsigned tint;            /* multiplies the image's colors; white leaves them alone */
    int interval;             /* seconds between slides */
    bool shuffle;
    Transition transition;
} Wallpaper;

// Highlighting rules for one language, defined with ge.syntax in Lua.
enum { MAX_SYNTAXES=16, MAX_WORDS=1024 };
typedef enum { WORD_KEYWORD, WORD_BUILTIN, WORD_CONSTANT, WORD_TYPE, WORD_DECLARE } WordKind;
typedef struct { char text[24]; unsigned char kind, length; } Word;
typedef struct Syntax {
    char name[24], extensions[8][12];
    int extension_count, first, count;  /* this language's words in Keymap.words */
    char line_comment[8], block_open[8], block_close[8], quotes[8], directive[4];
    char escape;
    char long_open[2][8], long_close[2][8]; /* strings that span lines, such as """ ... """ */
    int long_count;
    char word_chars[4]; /* characters names may also hold, such as - in CSS or $ in JavaScript */
    bool markup;        /* HTML: <tags> with attributes; quotes only count inside tags */
    bool properties;    /* CSS: a name followed by : inside { } is a property */
    // The words are sorted by their first byte: those starting with byte c are
    // words[first+letters[c]] up to words[first+letters[c+1]].
    unsigned short letters[257];
} Syntax;

typedef struct {
    Scope scope;
    Mode mode;
    char key[48];
    Command command;
    int ref; /* for RUN_LUA: the Lua function to call, kept in the registry */
} Binding;

// A language server: the program to run and the languages (syntax names) it handles.
// Each one is a single allocation: the lists and their strings follow the struct.
typedef struct {
    char *name;
    char **args;      /* the program, then its arguments */
    char **languages;
    char **markers;   /* root_markers: files that show a project uses this server; none means always */
    int arg_count, language_count, marker_count;
} LspServer;

typedef struct {
    char name[96], user[96], title[96], placeholder[256];
    ThemeRole name_color, user_color;
    int width;
    bool prefill, hints;
} ChatSettings;

typedef struct {
    Binding entries[1024];
    int count, font_size, resize_step;
    int tab_width;         /* columns a tab character spans */
    bool borderless; /* no title bar or frame from the system */
    int scroll_margin;     /* lines kept between the cursor and the top or bottom edge */
    bool center_half_page; /* half-page moves put the cursor in the middle of the pane */
    bool auto_indent;      /* new lines are indented by how many brackets are open there */
    bool readline_words;   /* terminal word keys: true for bash/zsh/fish, false for PowerShell */
    int scrollback;        /* terminal lines kept after they scroll off the top */
    char font[1024];
    Theme theme;
    ChatSettings chat;
    Wallpaper wallpaper;
    Syntax syntaxes[MAX_SYNTAXES];
    Word words[MAX_WORDS];
    int syntax_count, word_count;
    LspServer **servers;   /* as many as init.lua registers */
    int server_count, server_capacity;
    void *lua; /* the lua_State init.lua ran in, kept for the functions keys call */
} Keymap;

Command lookup(const Keymap *map, Scope scope, Mode mode, const char *key);
// When lookup returns RUN_LUA, the function it found.
extern int lookup_ref;
void selection(const Modal *m, Editor *e, size_t *lo, size_t *hi);
void normalize(Modal *m, Editor *e);
size_t word_at(const Document *d, size_t pos, size_t *end);
size_t word_edge(const char *s, size_t length, size_t pos, bool back);
int edit_line(char *text, size_t capacity, size_t *cursor, size_t *anchor, const char *typed, Command cmd);
// Type text in Insert. With auto_indent, a closing bracket typed at the start of a line moves the
// line out to its bracket depth. syntax may be NULL; it says which brackets sit in strings or comments.
bool type_insert_text(Editor *e,const char *text,const Syntax *syntax,bool auto_indent,bool overwrite);
// How many ( [ { are open before pos, not counting any inside strings or comments.
size_t bracket_depth(const Document *d,const Syntax *syntax,size_t pos);
bool execute(Modal *m, Editor *e, Command cmd);
