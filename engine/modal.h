#pragma once
#include "editor.h"

typedef enum { S_GLOBAL,S_FILE,S_EXPLORER,S_IMAGE,S_TERMINAL,S_SEARCH,S_COMMAND,S_FILENAME,S_FILTER } Scope;
typedef enum { NORMAL, INSERT, VISUAL, LINES, ANY } Mode;
typedef enum {
    NONE, ESCAPE, ENTER_INSERT, APPEND, INDENT_INSERT, END_INSERT,
    SELECT_CHAR, SELECT_LINE, CUT, CUT_BACK, SUBSTITUTE, CHANGE_LINE,
    DELETE_OP, CHANGE_OP, DELETE_END, CHANGE_END,
    MOVE_LEFT, MOVE_RIGHT, MOVE_UP, MOVE_DOWN, START, FINISH, WORD_F, BACK_WORD, WORD_END, CHAR_F, CHAR_BACK, TILL_F, TILL_BACK, FIRST_LINE, LAST_LINE,
    ERASE, REMOVE_NEXT, NEWLINE, TAB_CHAR,
    BELOW, ABOVE, YANK, YANK_LINE, PUT_AFTER, PUT_BEFORE, UNDO_EDIT, REDO_EDIT, OTHER_BRANCH, REPLACE_CHAR,
    COMMAND_LINE, OPEN_FILE, SAVE_FILE, SAVE_AS, PASTE, SPLIT_RIGHT, SPLIT_DOWN, CYCLE, CLOSE_VIEW,
    FOCUS_LEFT, FOCUS_RIGHT, FOCUS_UP, FOCUS_DOWN, NEW_TAB, CLOSE_TAB,
    TAB_1, TAB_2, TAB_3, TAB_4, TAB_5, TAB_6, TAB_7, TAB_8, TAB_9,
    EXPLORER, TERMINAL, SIZE_LEFT, SIZE_RIGHT, SIZE_UP, SIZE_DOWN, HALF_DOWN, HALF_UP, FIND_TEXT, FIND_NEXT, FIND_PREV, FIND_FILE, GREP_FILES, COPY_OS,
    ZOOM_IN, ZOOM_OUT, ZOOM_RESET, SWAP_LEFT, SWAP_RIGHT, SWAP_UP, SWAP_DOWN, RELOAD,
    ACCEPT, ACCEPT_RIGHT, ACCEPT_TAB, PARENT_DIR, REFRESH_DIR, FILTER_DIR, CLEAR_FILTER,
    CREATE_ENTRY, CREATE_FOLDER, RENAME_ENTRY, DELETE_ENTRY, TERM_ENTER, POINTER_SELECT, POINTER_MOVE,
    COPY_FILES, PUT_FILES, CUT_OS, COPY_PATH, MOVE_TO, MARK_ENTRY, MARK_ALL, EXTEND_UP, EXTEND_DOWN,
    SORT_DIR, TOGGLE_HIDDEN, POINTER_TOGGLE, POINTER_RANGE, COMMAND_COUNT
} Command;

typedef struct {
    Mode mode;
    Command pending, seeking;
    char target[8];
    size_t anchor;
    unsigned count, prefix;
} Modal;

typedef enum {
    THEME_BASE, THEME_SURFACE, THEME_OVERLAY, THEME_MUTED, THEME_SUBTLE,
    THEME_TEXT, THEME_LOVE, THEME_GOLD, THEME_ROSE, THEME_PINE, THEME_FOAM,
    THEME_IRIS, THEME_LINE, THEME_SELECTION, THEME_DIVIDER, THEME_COUNT
} ThemeRole;
typedef struct { unsigned colors[THEME_COUNT]; bool syntax, terminal_palette; } Theme;

typedef struct { Scope scope; Mode mode; char key[48]; Command command; } Binding;
typedef struct {
    Binding entries[256];
    int count, font_size, resize_step;
    char font[1024];
    Theme theme;
} Keymap;

Command lookup(const Keymap *map, Scope scope, Mode mode, const char *key);
void selection(const Modal *m, Editor *e, size_t *lo, size_t *hi);
void normalize(Modal *m, Editor *e);
bool execute(Modal *m, Editor *e, Command cmd);
