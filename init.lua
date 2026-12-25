local set = ge.keymap.set

-- map(scope, mode, key, action). Scope and mode can also be lists, to bind one key in several
-- places at once; the lists below are the places that share keys.
local function map(scope, mode, key, action)
    for _, sc in ipairs(type(scope) == "table" and scope or { scope }) do
        for _, mo in ipairs(type(mode) == "table" and mode or { mode }) do set(sc, mo, key, action) end
    end
end

-- Explorer and terminal keys work in Visual as in Normal, so moving extends the selection,
-- as it does in files.
local both = { "normal", "visual" }
-- All text boxes edit alike: search (find, files, grep), command (the : command line, alt+;
-- and the Lua prompt), filename (new file, rename, open, save as, move) and filter (the
-- explorer filter).
local boxes = { "search", "command", "filename", "filter" }
-- Boxes with a list choose from it with the same keys. In the command boxes, Up and Down
-- bring back earlier commands. The : command line and the Lua prompt keep theirs in a file, so
-- they are there next time ge starts and are shared between windows.
local lists = { "search", "filter" }

-- Appearance
ge.set("font", "CascadiaMono.ttf")
ge.set("font_size", 16)
ge.set("resize_step", 24)

-- No title bar. Drag the empty part of the tab bar to move the window,
-- its edges to resize it, alt+F4 to close.
ge.set("borderless", true)

-- Editing and scrolling
-- scroll_margin:    lines kept between the cursor and the top or bottom of a pane.
--                   The page moves instead of the cursor once it gets this close (0 turns it off).
-- center_half_page: half_down and half_up (alt+d, alt+u) leave the cursor in the middle of the pane.
-- auto_indent:      Return, o and O indent the new line 4 spaces for every ( [ { still open there
--                   (brackets in strings and comments do not count). Typing a closing bracket at
--                   the start of a line moves it out one level.
ge.set("scroll_margin", 8)
ge.set("center_half_page", true)
ge.set("auto_indent", true)

-- How many columns a tab character spans on screen (1 to 16).
ge.set("tab_width", 4)

-- Lines a terminal keeps after they scroll off the top, for scrolling back (0 keeps none).
ge.set("terminal_scrollback", 10000)

-- What the terminal sends for ctrl+Backspace and ctrl+Delete (delete a word), since shells
-- don't agree: "windows" for PowerShell, "readline" for bash, zsh and fish (readline is the
-- line editor bash uses; the others copy its keys). Leave it out to pick by system.
-- ge.set("terminal_word_keys", "readline")

-- Pick a theme: "black-pink", "rose-pine" or "classic".
local theme = "black-pink"
-- theme = "rose-pine"
ge.set("theme", theme)
ge.set("syntax", true)

function set_theme(theme) 
    ge.set("theme", theme)
end

-- Highlighting rules, one file per language in lua/syntax beside the ge executable.
require("syntax.c")
require("syntax.gala")
require("syntax.lua")
require("syntax.python")
require("syntax.javascript")
require("syntax.typescript")
require("syntax.html")
require("syntax.css")
require("syntax.odin")

-- Language servers report errors, find definitions (gd), describe names (K) and suggest
-- completions (ctrl+x in Insert, ahead of the words in open files). ge starts a server when a
-- file it is for is open, and stops it a minute after the last such file closes. Several servers
-- can work on the same file; their errors show together.
--   command:      the program and its arguments. It must be on PATH or given in full.
--   languages:    syntax names (from lua/syntax) or file extensions it handles.
--   root_markers: optional. Files that mark a project using this server, such as
--                 tailwind.config.js. The server then works only on files with one of them in
--                 the file's own folder or a folder above it, and runs in that folder.
--                 Without root_markers it works on every file in its languages.
-- clangd must be installed and on PATH; make writes compile_commands.json, which tells it how
-- ge's files are built.
local windows = package.config:sub(1, 1) == "\\"
local function executable(name)
    return windows and name .. ".exe" or name
end

ge.lsp { name = "clangd", command = { "clangd" }, languages = { "c" } }
ge.lsp { name = "ols", command = { windows and "ols-x86_64-pc-windows-msvc.exe" or "ols" }, languages = { "odin" } }
ge.lsp { name = "galac lsp", command = { executable("galac"), "lsp" }, languages = { "gala" } }
ge.lsp {
    name = "html",
    command = { executable("vscode-html-language-server"), "--stdio" },
    languages = { "html" },
}

ge.lsp {
    name = "ts_ls",
    command = { executable("typescript-language-server"), "--stdio" },
    languages = { "javascript", "typescript" },
    root_markers = { "tsconfig.json", "jsconfig.json", "package.json", ".git" },
}

ge.lsp {
    name = "tailwindcss",
    command = { executable("tailwindcss-language-server"), "--stdio" },
    languages = { "html", "css", "javascript", "typescript" },
    -- Tailwind 4 projects may have none of these files: add "package.json" for those.
    root_markers = {
        "tailwind.config.js", "tailwind.config.cjs", "tailwind.config.mjs", "tailwind.config.ts",
        "postcss.config.js", "postcss.config.cjs", "postcss.config.mjs",
    },
}

-- Background image. Give a folder instead of a file for a slideshow. Remove the -- to use it.
-- Relative paths start beside the ge executable.
--   fit:        "cover" (fill, cropping the edges), "contain", "stretch", "tile" or "center"
--   opacity:    0 to 1, how strongly the image shows through
--   tint:       "#RRGGBB", multiplies the image's colors ("#ffffff" changes nothing)
--   interval:   seconds between slides
--   shuffle:    true or false
--   transition: "fade", "slide" or "none"
--   duration:   seconds a transition takes
function bg_path(path, op)
	ge.background(path, { fit = "contain", opacity = op, tint = "#ffd6e0",
    		interval = 30, shuffle = true, transition = "fade", duration = 1 })
end

bg_path("../_wp", 0.0)

-- Your own colors on top of rose-pine.
if theme == "rose-pine" then
    -- ge.color("base", "#11001c")
    ge.color("base", "#020002")
    ge.color("surface", "#1f1d2e")
    ge.color("overlay", "#26233a")
    ge.color("muted", "#6e6a86")
    ge.color("subtle", "#908caa")
    ge.color("text", "#e0def4")
    ge.color("love", "#eb6f92")
    ge.color("gold", "#f6c177")
    ge.color("rose", "#ebbcba")
    ge.color("pine", "#31748f")
    ge.color("foam", "#9ccfd8")
    ge.color("iris", "#c4a7e7")
    ge.color("line", "#21202e")
    ge.color("selection", "#403d52")
    ge.color("divider", "#524f67")
end

-- map(scope, mode, key, action)
-- SCOPE: global, file, explorer, image, terminal, search, command, filename, filter, complete
-- MODE: all, normal, insert, visual. Commas join keys in a sequence.

-- alt. Focus, arrange and navigate the workspace.
map("global", "all", "alt+shift+h", "focus_left")
map("global", "all", "alt+shift+j", "focus_down")
map("global", "all", "alt+shift+k", "focus_up")
map("global", "all", "alt+shift+l", "focus_right")
map("global", "all", "alt+h", "previous_tab")
map("global", "all", "alt+l", "next_tab")
map("global", "all", "alt+w", "cycle")

map("global", "all", "alt+Left", "swap_left")
map("global", "all", "alt+Right", "swap_right")
map("global", "all", "alt+Up", "swap_up")
map("global", "all", "alt+Down", "swap_down")
map("global", "all", "ctrl+shift+h", "size_left")
map("global", "all", "ctrl+shift+j", "size_down")
map("global", "all", "ctrl+shift+k", "size_up")
map("global", "all", "ctrl+shift+l", "size_right")

map("global", "all", "alt+v", "split_right")
map("global", "all", "alt+s", "split_down")
map("global", "all", "alt+e", "explorer")
map("global", "all", "alt+t", "terminal")
map("global", "all", "alt+q", "close_view")
map("global", "all", "alt+n", "new_tab")
map("global", "all", "alt+shift+q", "close_tab")
map("global", "all", "alt+1", "tab_1")
map("global", "all", "alt+2", "tab_2")
map("global", "all", "alt+3", "tab_3")
map("global", "all", "alt+4", "tab_4")
map("global", "all", "alt+5", "tab_5")
map("global", "all", "alt+6", "tab_6")
map("global", "all", "alt+7", "tab_7")
map("global", "all", "alt+8", "tab_8")
map("global", "all", "alt+9", "tab_9")
map("global", "all", "alt+Comma", "previous_tab")
map("global", "all", "alt+.", "next_tab")
map("global", "all", "alt+shift+g", "open_folder_window")

-- alt. Navigate the active buffer or find a destination.
map("file", "all", "alt+d", "half_down")
map("file", "all", "alt+u", "half_up")
map("file", "all", "alt+f", "find")
map("global", "all", "ctrl+p", "command_palette")
map("global", "all", "ctrl+shift+p", "lua_executor")
map("global", "all", "alt+shift+t", "new_terminal")
map("global", "all", "alt+shift+e", "new_explorer")
map("file", "all", "alt+Backspace", "reveal_in_explorer")
map("image", "all", "alt+Backspace", "reveal_in_explorer")
map("global", "all", "alt+p", "find_file")
map("global", "all", "alt+g", "grep")

-- Shell prompt. alt+; runs one shell command, as :term does, and works everywhere, even
-- while typing or in a terminal. Its output stays up until you press Escape or ctrl+c, or move
-- to another pane or tab. While it shows, ctrl+shift+c copies all of it and leaves it up.
map("global", "all", "alt+;", "shell")

-- The : command line, as in Vim. Up and Down bring back earlier lines.
--   :120            go to line 120
--   :w [name]       save (to name: save as)     :q   close the pane (:q! drops changes)
--   :wq [name]      save and close              :x   the same, saving only if changed
--   :qa             quit ge (:qa! drops every unsaved change)
--   :e name         open a file here            :new [name]  a new tab, or name in one
--   :term command   run a shell command and show its output (:!command does the same)
--   :term           open a terminal below
--   :action_name    any action from this file, such as :split_right or :reload
-- Add your own with ge.command(name, function(args, bang) ... end). args is the text after the
-- name, bang is true for :name!. Yours come first, so one named like a built-in replaces it.
map("file", "normal", ":", "command_line")
map("explorer", both, ":", "command_line")
map("image", "normal", ":", "command_line")
map("terminal", "normal", ":", "command_line")

-- :comp builds the project: it opens a terminal below and runs compile_command in it.
-- :comp some other command runs that instead, and makes it the one :comp runs from then on
-- (until ge closes; set compile_command here to change it for good).
local compile_command = "make"
ge.command("comp", function(args)
    if args ~= "" then ge.state.compile_command = args end
    ge.terminal(ge.state.compile_command or compile_command)
end)

-- ge.state is a table for your own values. Unlike other variables here, it keeps them when
-- init.lua reloads (F5), until ge closes. Strings, numbers, true/false and tables of them are
-- kept; functions are not.
--   ge.state.name = value          set one
--   local state = ge.state()       the table itself
--   ge.state({ a = 1, b = "x" })   set several at once

-- ctrl+shift. File actions and OS clipboard.
map("global", "all", "ctrl+shift+o", "open")
map("file", "all", "ctrl+shift+s", "save")
map("file", "all", "ctrl+s", "save")
map("file", "all", "ctrl+shift+a", "save_as")
map("global", "all", "ctrl+shift+c", "copy_os")
map("global", "all", "ctrl+shift+x", "cut_os")
map("global", "all", "ctrl+shift+v", "paste")

-- ASTRA-6.2: type to filter sessions, arrows to select, Return to open.
-- ctrl+n creates, ctrl+r renames, Delete removes a saved session.
-- :session new NAME [directory], :session NAME, :session save, :session list
map("global", "all", "alt+Space", function() ge.sessions() end)

-- Display and configuration.
map("global", "all", "ctrl+Plus", "zoom_in")
map("global", "all", "ctrl+shift+Plus", "zoom_in")
map("global", "all", "ctrl+Minus", "zoom_out")
map("global", "all", "ctrl+0", "zoom_reset")
map("global", "all", "F5", "reload")
map("global", "all", "ctrl+g", "set_cwd")
map("global", "all", "ctrl+shift+f", "maximize")
map("global", "all", "F11", "fullscreen")

-- Modal editing and basic text movement.
map("file", "all", "Escape", "normal")
map("file", "all", "Left", "left")
map("file", "all", "Right", "right")
map("file", "all", "Up", "up")
map("file", "all", "Down", "down")
-- Home goes to the first character after the indent, then to the very start. Use
-- "line_start" here instead to always go to the very start.
map("file", "all", "Home", "smart_home")
map("file", "all", "End", "line_end")
map("file", "all", "ctrl+Left", "word_left")
map("file", "all", "ctrl+Right", "word_right")
map("file", "all", "ctrl+Home", "file_start")
map("file", "all", "ctrl+End", "file_end")
map("file", "all", "PageUp", "half_up")
map("file", "all", "PageDown", "half_down")
map("file", "all", "ctrl+c", "normal")

map("file", "insert", "Return", "newline")
map("file", "insert", "Tab", "tab")
map("file", "insert", "ctrl+shift+Tab", "literal_tab")

-- Word completion. ctrl+x lists the words in every open file that start with what is typed
-- before the cursor, nearest first. While the list is open these keys come first; typing more of
-- the word narrows it, and any other key closes it and does what it always does.
map("file", "insert", "ctrl+x", "complete")
map("complete", "insert", "ctrl+x", "down")
map("complete", "insert", "Down", "down")
map("complete", "insert", "Up", "up")
map("complete", "insert", "Tab", "accept")
map("file", "insert", "Backspace", "backspace")
map("file", "insert", "Delete", "delete_next")

-- Typing keys as in most text boxes, plus Vim's ctrl+w and ctrl+u.
map("file", "insert", "ctrl+Backspace", "delete_word_back")
map("file", "insert", "ctrl+w", "delete_word_back")
map("file", "insert", "ctrl+Delete", "delete_word")
map("file", "insert", "ctrl+u", "delete_to_line_start") -- to the indent, then the very start
map("file", "insert", "shift+Tab", "outdent")
map("file", "insert", "ctrl+Return", "open_below")
map("file", "insert", "ctrl+shift+Return", "open_above")
map("file", "insert", "ctrl+v", "paste")
map("file", "insert", "ctrl+z", "undo")
map("file", "insert", "ctrl+y", "redo")

map("file", "normal", "h", "left")
map("file", "normal", "j", "down")
map("file", "normal", "k", "up")
map("file", "normal", "l", "right")
map("file", "normal", "w", "word")
map("file", "normal", "b", "back_word")
map("file", "normal", "0", "line_start")
map("file", "normal", "$", "line_end")
map("file", "normal", "i", "insert")
map("file", "normal", "I", "insert_indent")
map("file", "normal", "a", "append")
map("file", "normal", "A", "append_end")
map("file", "normal", "v", "visual")
map("file", "normal", "V", "visual_line")
map("file", "normal", "x", "cut")
map("file", "normal", "r", "replace_char")
map("file", "normal", "X", "cut_back")
map("file", "normal", "s", "substitute")
map("file", "normal", "S", "change_line")
map("file", "normal", "d", "delete")
map("file", "normal", "D", "delete_end")
map("file", "normal", "c", "change")
map("file", "normal", "C", "change_end")

map("file", "visual", "h", "left")
map("file", "visual", "j", "down")
map("file", "visual", "k", "up")
map("file", "visual", "l", "right")
map("file", "visual", "w", "word")
map("file", "visual", "b", "back_word")
map("file", "visual", "0", "line_start")
map("file", "visual", "$", "line_end")
map("file", "visual", "v", "visual")
map("file", "visual", "V", "visual_line")
map("file", "visual", "x", "cut")
map("file", "visual", "X", "delete_end")
map("file", "visual", "d", "delete")
map("file", "visual", "D", "delete_end")
map("file", "visual", "c", "change")
map("file", "visual", "C", "change_end")
map("file", "visual", "s", "substitute")
map("file", "visual", "S", "change_line")

map("file", "normal", "o", "open_below")
map("file", "normal", "O", "open_above")
map("file", "normal", "y", "yank")
map("file", "normal", "Y", "yank_line")
map("file", "visual", "y", "yank")
map("file", "visual", "Y", "yank_line")
map("file", "normal", "p", "put_after")
map("file", "normal", "P", "put_before")
map("file", "visual", "p", "put_after")
map("file", "visual", "P", "put_before")
map("file", "normal", "u", "undo")
map("file", "normal", "ctrl+r", "redo")
map("file", "normal", "ctrl+shift+r", "other_branch")
map("file", "normal", "/", "find")

map("file", "normal", "n", "find_next")
map("file", "normal", "?", "search_back")
map("file", "normal", "N", "find_prev")
map("file", "normal", "e", "word_end")
map("file", "normal", "f", "find_char")
map("file", "normal", "F", "find_back")
map("file", "normal", "t", "till")
map("file", "normal", "T", "till_back")
map("file", "visual", "e", "word_end")
map("file", "visual", "f", "find_char")
map("file", "visual", "F", "find_back")
map("file", "visual", "t", "till")
map("file", "visual", "T", "till_back")

-- Document navigation. Prefix either motion with a line number.
map("file", "normal", "g,g", "first_line")
map("file", "normal", "g,d", "definition") -- ctrl+o comes back
map("file", "normal", "G", "last_line")
map("file", "visual", "g,g", "first_line")
map("file", "visual", "G", "last_line")

-- More Vim keys. # greps for the word under the cursor; K shows what it is (from the language server).
map("file", "normal", "W", "big_word")
map("file", "normal", "B", "big_back_word")
map("file", "normal", "E", "big_word_end")
map("file", "normal", "%", "match_pair")
map("file", "normal", "#", "grep_word")
map("file", "normal", "H", "screen_top")
map("file", "normal", "L", "screen_bottom")
map("file", "normal", "J", "join_lines")
map("file", "visual", "W", "big_word")
map("file", "visual", "B", "big_back_word")
map("file", "visual", "E", "big_word_end")
map("file", "visual", "%", "match_pair")
map("file", "visual", "#", "grep_word")
map("file", "visual", "H", "screen_top")
map("file", "visual", "L", "screen_bottom")
map("file", "visual", "J", "join_lines")
map("file", "normal", "K", "hover")
map("file", "normal", "R", "replace_mode")

-- Go back to the previous position, and forward again.
map("file", "normal", "ctrl+o", "jump_back")
map("file", "normal", "ctrl+i", "jump_forward")
map("explorer", both, "ctrl+o", "jump_back")

-- Macros: q then a letter records, q stops, @ then the letter plays. Q or @@ repeats the last one.
map("file", "normal", "q", "record_macro")
map("file", "normal", "@", "play_macro")
map("file", "normal", "Q", "replay_macro")

-- . repeats the last change. ; and , repeat the last f or t, forwards and backwards.
map("file", "normal", ".", "repeat_change")
map("file", "normal", ";", "repeat_find")
map("file", "normal", "Comma", "reverse_find")
map("file", "normal", "*", "next_use")
map("file", "normal", "^", "line_text")
map("file", "normal", "~", "swap_case")
map("file", "normal", ">", "indent")
map("file", "normal", "<", "outdent")
map("file", "visual", ";", "repeat_find")
map("file", "visual", "Comma", "reverse_find")
map("file", "visual", "*", "next_use")
map("file", "visual", "^", "line_text")
map("file", "visual", "~", "swap_case")
map("file", "visual", ">", "indent")
map("file", "visual", "<", "outdent")

-- alt. Bigger moves: by paragraph, center the view, and carry lines up or down.
map("file", "all", "alt+[", "paragraph_up")
map("file", "all", "alt+]", "paragraph_down")
map("file", "all", "alt+z", "center_view")
map("file", "all", "alt+shift+Up", "lines_up")
map("file", "all", "alt+shift+Down", "lines_down")

-- Explorer: navigation, filtering and file operations.
map("explorer", both, "/", "filter")
map("explorer", both, "Escape", "clear_filter")
map("explorer", both, "ctrl+c", "clear_filter")
map("explorer", both, "r", "rename")
map("explorer", both, "F2", "rename")
map("explorer", both, "R", "refresh")
map("explorer", both, "a", "create_file")
map("explorer", both, "A", "create_folder")
map("explorer", both, "Delete", "delete_file")
map("explorer", both, "d", "delete_file")

-- Explorer: select, copy, cut, paste and move.
map("explorer", both, "v", "visual")
-- s marks. Space is not bound here, as it starts the Space keys below in every pane.
map("explorer", both, "s", "mark")
map("explorer", both, "ctrl+a", "mark_all")
map("explorer", both, "shift+Up", "extend_up")
map("explorer", both, "shift+Down", "extend_down")
map("explorer", both, "c", "copy")
map("explorer", both, "y", "copy")
map("explorer", both, "x", "cut")
map("explorer", both, "p", "put")
map("explorer", both, "m", "move_to")
map("explorer", both, "Y", "copy_path")
-- ctrl+shift+c, x and v are global: they share files with other programs here.

-- Explorer: view.
map("explorer", both, "S", "sort")
map("explorer", both, ".", "toggle_hidden")

-- Explorer: move around.
map("explorer", both, "j", "down")
map("explorer", both, "Down", "down")
map("explorer", both, "k", "up")
map("explorer", both, "Up", "up")
map("explorer", both, "h", "parent")
map("explorer", both, "Left", "parent")
map("explorer", both, "Backspace", "parent")
map("explorer", both, "l", "accept")
map("explorer", both, "Right", "accept")
map("explorer", both, "Return", "accept")
map("explorer", both, "ctrl+Return", "open_right")
map("explorer", both, "shift+Return", "open_tab")

-- Image: pan. The global zoom keys also control the viewer.
map("image", "normal", "h", "left")
map("image", "normal", "Left", "left")
map("image", "normal", "j", "down")
map("image", "normal", "Down", "down")
map("image", "normal", "k", "up")
map("image", "normal", "Up", "up")
map("image", "normal", "l", "right")
map("image", "normal", "Right", "right")
map("image", "normal", "Escape", "normal")
map("image", "normal", "c", "copy")
map("image", "normal", "y", "copy")
map("image", "normal", "x", "cut")
map("image", "normal", "Y", "copy_path")

-- Terminal. In Insert, keys with no binding go straight to the shell, with ctrl, alt and shift,
-- and holding ctrl repeats them. Return sends Enter, or restarts a shell that has exited.
map("terminal", "insert", "Return", "terminal_enter")

-- Terminals have modes like files: Insert types into the shell, Normal moves a cursor over
-- everything it has printed, Visual (v or V) selects. i, a, I or A go back to Insert.
-- The mouse wheel scrolls back without leaving Insert; typing anything returns to the bottom.
map("terminal", "insert", "alt+shift+n", "normal")
map("terminal", "insert", "alt+shift+v", "visual")
map("terminal", both, "Escape", "normal") -- clears a selection, then goes back to typing
map("terminal", both, "i", "insert")
map("terminal", both, "a", "append")
map("terminal", both, "I", "insert_indent")
map("terminal", both, "A", "append_end")
map("terminal", both, "h", "left")
map("terminal", both, "j", "down")
map("terminal", both, "k", "up")
map("terminal", both, "l", "right")
map("terminal", both, "Left", "left")
map("terminal", both, "Down", "down")
map("terminal", both, "Up", "up")
map("terminal", both, "Right", "right")
map("terminal", both, "w", "word")
map("terminal", both, "b", "back_word")
map("terminal", both, "e", "word_end")
map("terminal", both, "W", "big_word")
map("terminal", both, "B", "big_back_word")
map("terminal", both, "E", "big_word_end")
map("terminal", both, "ctrl+Left", "word_left")
map("terminal", both, "ctrl+Right", "word_right")
map("terminal", both, "0", "line_start")
map("terminal", both, "^", "line_text")
map("terminal", both, "$", "line_end")
map("terminal", both, "Home", "smart_home")
map("terminal", both, "End", "line_end")
map("terminal", both, "g,g", "first_line")
map("terminal", both, "G", "last_line")
map("terminal", both, "ctrl+Home", "file_start")
map("terminal", both, "ctrl+End", "file_end")
map("terminal", both, "H", "screen_top")
map("terminal", both, "L", "screen_bottom")
map("terminal", both, "alt+d", "half_down")
map("terminal", both, "alt+u", "half_up")
map("terminal", both, "PageDown", "half_down")
map("terminal", both, "PageUp", "half_up")
map("terminal", both, "alt+z", "center_view")
map("terminal", both, "v", "visual")
map("terminal", both, "V", "visual_line")
map("terminal", both, "y", "yank")      -- copies the selection, or the line without one
map("terminal", both, "Y", "yank_line")

-- Text boxes.
map(boxes, "insert", "Escape", "cancel")
map(boxes, "insert", "ctrl+c", "cancel")
map(boxes, "insert", "Return", "accept")
map(boxes, "insert", "ctrl+v", "paste")
map(boxes, "insert", "Left", "left")
map(boxes, "insert", "Right", "right")
map(boxes, "insert", "ctrl+Left", "word_left")
map(boxes, "insert", "ctrl+Right", "word_right")
map(boxes, "insert", "Home", "line_start")
map(boxes, "insert", "End", "line_end")
map(boxes, "insert", "Backspace", "backspace")
map(boxes, "insert", "Delete", "delete_next")
map(boxes, "insert", "ctrl+Backspace", "delete_word_back")
map(boxes, "insert", "ctrl+w", "delete_word_back")
map(boxes, "insert", "ctrl+Delete", "delete_word")
map(boxes, "insert", "ctrl+u", "delete_to_line_start")
map({ "search", "filter", "command" }, "insert", "Up", "up")
map({ "search", "filter", "command" }, "insert", "Down", "down")
map(lists, "insert", "ctrl+k", "up")
map(lists, "insert", "ctrl+j", "down")
map(lists, "insert", "ctrl+Return", "open_right")
map(lists, "insert", "shift+Return", "open_tab")

-- Pointer: select tabs or panes, drag dividers or terminal selections, and move panes.
map("global", "all", "Mouse1", "pointer_select")
map("global", "all", "ctrl+Mouse1", "pointer_toggle")
map("global", "all", "shift+Mouse1", "pointer_range")
map("global", "all", "alt+Mouse1", "pointer_move")

map("explorer", both, "g,g", "first_line")
map("explorer", both, "G", "last_line")
map("explorer", both, "Home", "first_line")
map("explorer", both, "End", "last_line")
map("explorer", both, "alt+d", "half_down")
map("explorer", both, "alt+u", "half_up")
map("explorer", both, "PageDown", "half_down")
map("explorer", both, "PageUp", "half_up")
map("explorer", both, "H", "screen_top")
map("explorer", both, "L", "screen_bottom")
map("explorer", both, "alt+z", "center_view")
map("explorer", both, "ctrl+Home", "file_start")
map("explorer", both, "ctrl+End", "file_end")
map("explorer", both, "V", "visual")
map("explorer", both, "f", "find_char")
map("explorer", both, "F", "find_back")
map("explorer", both, "n", "find_next")
map("explorer", both, "N", "find_prev")
map("explorer", both, "alt+f", "filter")
map("filename", "insert", "Tab", "tab")
map("file", "normal", "alt+j", "next_error")
map("file", "normal", "alt+k", "previous_error")


map("terminal", both, "/", "find")
map("terminal", both, "?", "search_back")
map("terminal", both, "n", "find_next")
map("terminal", both, "N", "find_prev")

-- Space keys, as a leader in Neovim: press Space, then the letter. They work in Normal mode in
-- every pane; while typing, Space is just a space.

-- Bookmarks: files to come back to, one list per project folder. The list grows as needed;
-- alt+shift+1 to 9 open the first nine, and the popup opens any of them.
map("global", "normal", "Space,a", "bookmark_add") -- the file in front, or the explorer's entry
map("global", "normal", "Space,e", "bookmarks")    -- the list; Space e again closes it
for i = 1, 9 do
    map("file", "all", "alt+shift+" .. i, "bookmark_" .. i)
    map("explorer", "all", "alt+shift+" .. i, "bookmark_" .. i)
end

-- Popups: the bookmarks, and lists made with ge.popup (below). 1 to 9 open a numbered row.
map("popup", "normal", "j", "down")
map("popup", "normal", "k", "up")
map("popup", "normal", "Down", "down")
map("popup", "normal", "Up", "up")
map("popup", "normal", "ctrl+j", "down")
map("popup", "normal", "ctrl+k", "up")
map("popup", "normal", "g,g", "first_line")
map("popup", "normal", "G", "last_line")
map("popup", "normal", "alt+d", "half_down")
map("popup", "normal", "alt+u", "half_up")
map("popup", "normal", "Return", "accept")
map("popup", "normal", "l", "accept")
map("popup", "normal", "ctrl+Return", "open_right")
map("popup", "normal", "shift+Return", "open_tab")
map("popup", "normal", "Escape", "cancel")
map("popup", "normal", "ctrl+c", "cancel")
map("popup", "normal", "q", "cancel")
-- Bookmarks only: a adds a path, r changes the selected one (Tab completes both), d removes it,
-- and alt+shift+j or k moves it down or up the list.
map("popup", "normal", "a", "create_file")
map("popup", "normal", "r", "rename")
map("popup", "normal", "d", "delete_file")
map("popup", "normal", "Delete", "delete_file")
map("popup", "normal", "alt+shift+j", "lines_down")
map("popup", "normal", "alt+shift+k", "lines_up")
map("popup", "normal", "alt+shift+Down", "lines_down")
map("popup", "normal", "alt+shift+Up", "lines_up")

-- Popups from Lua. Inside a key's function, ge.popup{...} opens a list. Its fields:
--   title      the heading
--   items      strings, or tables with text= and detail= (dimmer, after the text), plus any
--              fields of your own for your functions to use
--   numbered   true to number the rows, so 1 to 9 pick one
--   selected   the row to start on, from 1
--   empty      what to show when there are no items
--   on_choose  function(index, item, where): Return picked a row. The popup has closed by then.
--              where is "here", "right" (ctrl+Return) or "tab" (shift+Return).
--   on_close   function(): Escape closed the popup.
--   keys       { ["key"] = function(index, item, popup) }: keys of its own while it is open,
--              named as in map(), such as d or ctrl+d. They come before the popup keys above.
--              Change popup.items or popup.title inside one and the list updates afterwards.
-- ge.popup_close() closes it without on_close; ge.popup_select(n) moves to row n.
--
-- Example: Space then p lists some actions and runs the one picked; d takes one off the list.
local actions = {
    { text = "Split right", detail = "alt+v", action = "split_right" },
    { text = "Split down", detail = "alt+s", action = "split_down" },
    { text = "Explorer", detail = "alt+e", action = "explorer" },
    { text = "Terminal", detail = "alt+t", action = "terminal" },
    { text = "Reload init.lua", detail = "F5", action = "reload" },
}
map("global", "normal", "Space,p", function()
    ge.popup {
        title = "Actions",
        items = { table.unpack(actions) },
        on_choose = function(_, item) ge.run(item.action) end,
        keys = {
            d = function(index, _, popup)
                if index then table.remove(popup.items, index) end
            end,
        },
    }
end)


ge.set("chat", {
    name = "Layla",
    user = "Lily",
    title = "Chat <3",

    name_color = "iris",
    user_color = "foam",

    placeholder = "Hi, love~",
    width = 800,

    prefill = true,
    hints = true,
})
