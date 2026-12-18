local map = ge.keymap.set

-- Appearance
ge.set("font", "CascadiaMono.ttf")
ge.set("font_size", 16)
ge.set("resize_step", 24)

-- No title bar. Drag the empty part of the tab bar to move the window,
-- its edges to resize it, Alt+F4 to close.
ge.set("borderless", true)

-- Editing and scrolling
-- scroll_margin:    lines kept between the cursor and the top or bottom of a pane.
--                   The page moves instead of the cursor once it gets this close (0 turns it off).
-- center_half_page: half_down and half_up (Alt+d, Alt+u) leave the cursor in the middle of the pane.
-- auto_indent:      Return, o and O start the new line with the indent of the current one.
ge.set("scroll_margin", 8)
ge.set("center_half_page", true)
ge.set("auto_indent", true)

-- Lines a terminal keeps after they scroll off the top, for scrolling back (0 keeps none).
ge.set("terminal_scrollback", 10000)

-- What the terminal sends for Ctrl+Backspace and Ctrl+Delete (delete a word), since shells
-- don't agree: "windows" for PowerShell, "readline" for bash, zsh and fish (readline is the
-- line editor bash uses; the others copy its keys). Leave it out to pick by system.
-- ge.set("terminal_word_keys", "readline")

-- Pick a theme: "black-pink", "rose-pine" or "classic".
local theme = "black-pink"
ge.set("theme", theme)
ge.set("syntax", true)

-- Highlighting rules, one file per language in lua/syntax beside ge.exe.
require("syntax.c")
require("syntax.gala")

-- Background image. Give a folder instead of a file for a slideshow. Remove the -- to use it.
-- Paths are relative to ge.exe unless they start from a drive, like "C:/Users/kleid/Pictures".
--   fit:        "cover" (fill, cropping the edges), "contain", "stretch", "tile" or "center"
--   opacity:    0 to 1, how strongly the image shows through
--   tint:       "#RRGGBB", multiplies the image's colors ("#ffffff" changes nothing)
--   interval:   seconds between slides
--   shuffle:    true or false
--   transition: "fade", "slide" or "none"
--   duration:   seconds a transition takes
ge.background("../wp", { fit = "contain", opacity = 0.10, tint = "#ffd6e0",
     interval = 30, shuffle = true, transition = "fade", duration = 1 })

-- Your own colors on top of rose-pine.
if theme == "rose-pine" then
    -- ge.color("base", "#11001c")
    ge.color("base", "#080008")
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
-- SCOPE: global, file, explorer, image, terminal, search, command, filename, filter
-- MODE: all, normal, insert, visual. Commas join keys in a sequence.

-- Alt. Focus, arrange and navigate the workspace.
map("global", "all", "Alt+Shift+h", "focus_left")
map("global", "all", "Alt+Shift+j", "focus_down")
map("global", "all", "Alt+Shift+k", "focus_up")
map("global", "all", "Alt+Shift+l", "focus_right")
map("global", "all", "Alt+h", "previous_tab")
map("global", "all", "Alt+l", "next_tab")
map("global", "all", "Alt+w", "cycle")

map("global", "all", "Alt+Left", "swap_left")
map("global", "all", "Alt+Right", "swap_right")
map("global", "all", "Alt+Up", "swap_up")
map("global", "all", "Alt+Down", "swap_down")
map("global", "all", "Ctrl+Shift+h", "size_left")
map("global", "all", "Ctrl+Shift+j", "size_down")
map("global", "all", "Ctrl+Shift+k", "size_up")
map("global", "all", "Ctrl+Shift+l", "size_right")

map("global", "all", "Alt+v", "split_right")
map("global", "all", "Alt+s", "split_down")
map("global", "all", "Alt+e", "explorer")
map("global", "all", "Alt+t", "terminal")
map("global", "all", "Alt+q", "close_view")
map("global", "all", "Alt+n", "new_tab")
map("global", "all", "Alt+Shift+q", "close_tab")
map("global", "all", "Alt+1", "tab_1")
map("global", "all", "Alt+2", "tab_2")
map("global", "all", "Alt+3", "tab_3")
map("global", "all", "Alt+4", "tab_4")
map("global", "all", "Alt+5", "tab_5")
map("global", "all", "Alt+6", "tab_6")
map("global", "all", "Alt+7", "tab_7")
map("global", "all", "Alt+8", "tab_8")
map("global", "all", "Alt+9", "tab_9")
map("global", "all", "Alt+Comma", "previous_tab")
map("global", "all", "Alt+.", "next_tab")
map("global", "all", "Alt+Shift+g", "open_folder_window")

-- Alt. Navigate the active buffer or find a destination.
map("file", "all", "Alt+d", "half_down")
map("file", "all", "Alt+u", "half_up")
map("file", "all", "Alt+f", "find")
map("global", "all", "Alt+p", "find_file")
map("global", "all", "Alt+g", "grep")

-- Command prompt. Alt+; works everywhere, even while typing or in a terminal.
map("global", "all", "Alt+;", "command")

-- Ctrl+Shift. File actions and OS clipboard.
map("global", "all", "Ctrl+Shift+o", "open")
map("file", "all", "Ctrl+Shift+s", "save")
map("file", "all", "Ctrl+s", "save")
map("file", "all", "Ctrl+Shift+a", "save_as")
map("global", "all", "Ctrl+Shift+c", "copy_os")
map("global", "all", "Ctrl+Shift+x", "cut_os")
map("global", "all", "Ctrl+Shift+v", "paste")

-- Display and configuration.
map("global", "all", "Ctrl+Plus", "zoom_in")
map("global", "all", "Ctrl+Shift+Plus", "zoom_in")
map("global", "all", "Ctrl+Minus", "zoom_out")
map("global", "all", "Ctrl+0", "zoom_reset")
map("global", "all", "F5", "reload")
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
map("file", "all", "Ctrl+Left", "word_left")
map("file", "all", "Ctrl+Right", "word_right")
map("file", "all", "Ctrl+Home", "file_start")
map("file", "all", "Ctrl+End", "file_end")
map("file", "all", "PageUp", "half_up")
map("file", "all", "PageDown", "half_down")
map("file", "all", "Ctrl+c", "normal")

map("file", "insert", "Return", "newline")
map("file", "insert", "Tab", "tab")
map("file", "insert", "Backspace", "backspace")
map("file", "insert", "Delete", "delete_next")

-- Typing keys as in most text boxes, plus Vim's Ctrl+w and Ctrl+u.
map("file", "insert", "Ctrl+Backspace", "delete_word_back")
map("file", "insert", "Ctrl+w", "delete_word_back")
map("file", "insert", "Ctrl+Delete", "delete_word")
map("file", "insert", "Ctrl+u", "delete_to_line_start") -- to the indent, then the very start
map("file", "insert", "Shift+Tab", "outdent")
map("file", "insert", "Ctrl+Return", "open_below")
map("file", "insert", "Ctrl+Shift+Return", "open_above")
map("file", "insert", "Ctrl+v", "paste")
map("file", "insert", "Ctrl+z", "undo")
map("file", "insert", "Ctrl+y", "redo")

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
map("file", "normal", "Ctrl+r", "redo")
map("file", "normal", "Ctrl+Shift+r", "other_branch")
map("file", "normal", ":", "command")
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
map("file", "normal", "G", "last_line")
map("file", "visual", "g,g", "first_line")
map("file", "visual", "G", "last_line")

-- More Vim keys. # goes to the first use of the word under the cursor; K greps for it.
map("file", "normal", "W", "big_word")
map("file", "normal", "B", "big_back_word")
map("file", "normal", "E", "big_word_end")
map("file", "normal", "%", "match_pair")
map("file", "normal", "#", "first_match")
map("file", "normal", "H", "screen_top")
map("file", "normal", "L", "screen_bottom")
map("file", "normal", "J", "join_lines")
map("file", "visual", "W", "big_word")
map("file", "visual", "B", "big_back_word")
map("file", "visual", "E", "big_word_end")
map("file", "visual", "%", "match_pair")
map("file", "visual", "#", "first_match")
map("file", "visual", "H", "screen_top")
map("file", "visual", "L", "screen_bottom")
map("file", "visual", "J", "join_lines")
map("file", "normal", "K", "grep_word")
map("file", "normal", "R", "replace_mode")

-- Go back to the previous position, and forward again.
map("file", "normal", "Ctrl+o", "jump_back")
map("file", "normal", "Ctrl+i", "jump_forward")
map("explorer", "normal", "Ctrl+o", "jump_back")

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

-- Alt. Bigger moves: by paragraph, center the view, and carry lines up or down.
map("file", "all", "Alt+[", "paragraph_up")
map("file", "all", "Alt+]", "paragraph_down")
map("file", "all", "Alt+z", "center_view")
map("file", "all", "Alt+Shift+Up", "lines_up")
map("file", "all", "Alt+Shift+Down", "lines_down")

-- Explorer: navigation, filtering and file operations.
map("explorer", "normal", "/", "filter")
map("explorer", "normal", "Escape", "clear_filter")
map("explorer", "normal", "Ctrl+c", "clear_filter")
map("explorer", "normal", "r", "rename")
map("explorer", "normal", "F2", "rename")
map("explorer", "normal", "R", "refresh")
map("explorer", "normal", "a", "create_file")
map("explorer", "normal", "A", "create_folder")
map("explorer", "normal", "Delete", "delete_file")
map("explorer", "normal", "d", "delete_file")

-- Explorer: select, copy, cut, paste and move.
map("explorer", "normal", "v", "visual")
map("explorer", "normal", "Space", "mark")
map("explorer", "normal", "Ctrl+a", "mark_all")
map("explorer", "normal", "Shift+Up", "extend_up")
map("explorer", "normal", "Shift+Down", "extend_down")
map("explorer", "normal", "c", "copy")
map("explorer", "normal", "y", "copy")
map("explorer", "normal", "x", "cut")
map("explorer", "normal", "p", "put")
map("explorer", "normal", "m", "move_to")
map("explorer", "normal", "Y", "copy_path")
-- Ctrl+Shift+c, x and v are global: they share files with other programs here.
map("explorer", "normal", ":", "command")

-- Explorer: view.
map("explorer", "normal", "s", "sort")
map("explorer", "normal", ".", "toggle_hidden")

-- Explorer: move around.
map("explorer", "normal", "j", "down")
map("explorer", "normal", "Down", "down")
map("explorer", "normal", "k", "up")
map("explorer", "normal", "Up", "up")
map("explorer", "normal", "h", "parent")
map("explorer", "normal", "Left", "parent")
map("explorer", "normal", "Backspace", "parent")
map("explorer", "normal", "l", "accept")
map("explorer", "normal", "Right", "accept")
map("explorer", "normal", "Return", "accept")
map("explorer", "normal", "Ctrl+Return", "open_right")
map("explorer", "normal", "Shift+Return", "open_tab")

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
map("image", "normal", ":", "command")

-- Terminal. In Insert, keys with no binding go straight to the shell, with Ctrl, Alt and Shift,
-- and holding Ctrl repeats them. Return sends Enter, or restarts a shell that has exited.
map("terminal", "insert", "Return", "terminal_enter")

-- Terminals have modes like files: Insert types into the shell, Normal moves a cursor over
-- everything it has printed, Visual selects. i, a, I or A go back to Insert.
-- The mouse wheel scrolls back without leaving Insert; typing anything returns to the bottom.
map("terminal", "insert", "Alt+Shift+n", "normal")
map("terminal", "insert", "Alt+Shift+v", "visual")
map("terminal", "normal", "Escape", "normal") -- clears a selection, then goes back to typing
map("terminal", "normal", "i", "insert")
map("terminal", "normal", "a", "append")
map("terminal", "normal", "I", "insert_indent")
map("terminal", "normal", "A", "append_end")
map("terminal", "normal", "h", "left")
map("terminal", "normal", "j", "down")
map("terminal", "normal", "k", "up")
map("terminal", "normal", "l", "right")
map("terminal", "normal", "Left", "left")
map("terminal", "normal", "Down", "down")
map("terminal", "normal", "Up", "up")
map("terminal", "normal", "Right", "right")
map("terminal", "normal", "w", "word")
map("terminal", "normal", "b", "back_word")
map("terminal", "normal", "e", "word_end")
map("terminal", "normal", "W", "big_word")
map("terminal", "normal", "B", "big_back_word")
map("terminal", "normal", "E", "big_word_end")
map("terminal", "normal", "Ctrl+Left", "word_left")
map("terminal", "normal", "Ctrl+Right", "word_right")
map("terminal", "normal", "0", "line_start")
map("terminal", "normal", "^", "line_text")
map("terminal", "normal", "$", "line_end")
map("terminal", "normal", "Home", "smart_home")
map("terminal", "normal", "End", "line_end")
map("terminal", "normal", "g,g", "first_line")
map("terminal", "normal", "G", "last_line")
map("terminal", "normal", "Ctrl+Home", "file_start")
map("terminal", "normal", "Ctrl+End", "file_end")
map("terminal", "normal", "H", "screen_top")
map("terminal", "normal", "L", "screen_bottom")
map("terminal", "normal", "Alt+d", "half_down")
map("terminal", "normal", "Alt+u", "half_up")
map("terminal", "normal", "PageDown", "half_down")
map("terminal", "normal", "PageUp", "half_up")
map("terminal", "normal", "Alt+z", "center_view")
map("terminal", "normal", "v", "visual")
map("terminal", "normal", "V", "visual_line")
map("terminal", "normal", "y", "yank")      -- copies the selection, or the line without one
map("terminal", "normal", "Y", "yank_line")

-- Search: current file, file finder and grep results.
map("search", "insert", "Escape", "cancel")
map("search", "insert", "Ctrl+c", "cancel")
map("search", "insert", "Return", "accept")
map("search", "insert", "Ctrl+Return", "open_right")
map("search", "insert", "Shift+Return", "open_tab")
map("search", "insert", "Up", "up")
map("search", "insert", "Ctrl+k", "up")
map("search", "insert", "Down", "down")
map("search", "insert", "Ctrl+j", "down")
map("search", "insert", "Backspace", "backspace")
map("search", "insert", "Ctrl+Backspace", "delete_word_back")
map("search", "insert", "Ctrl+w", "delete_word_back")
map("search", "insert", "Ctrl+u", "delete_to_line_start")
map("search", "insert", "Ctrl+v", "paste")

-- Command prompt.
map("command", "insert", "Escape", "cancel")
map("command", "insert", "Ctrl+c", "cancel")
map("command", "insert", "Backspace", "backspace")
map("command", "insert", "Ctrl+Backspace", "delete_word_back")
map("command", "insert", "Ctrl+w", "delete_word_back")
map("command", "insert", "Ctrl+u", "delete_to_line_start")
map("command", "insert", "Ctrl+v", "paste")
map("command", "insert", "Return", "accept")

-- File and folder name prompt.
map("filename", "insert", "Escape", "cancel")
map("filename", "insert", "Ctrl+c", "cancel")
map("filename", "insert", "Backspace", "backspace")
map("filename", "insert", "Ctrl+v", "paste")
map("filename", "insert", "Return", "accept")
map("filename", "insert", "Left", "left")
map("filename", "insert", "Right", "right")
map("filename", "insert", "Home", "line_start")
map("filename", "insert", "End", "line_end")
map("filename", "insert", "Delete", "delete_next")
map("filename", "insert", "Ctrl+Backspace", "delete_word_back")
map("filename", "insert", "Ctrl+w", "delete_word_back")
map("filename", "insert", "Ctrl+Delete", "delete_word")
map("filename", "insert", "Ctrl+u", "delete_to_line_start")
map("filename", "insert", "Ctrl+Left", "word_left")
map("filename", "insert", "Ctrl+Right", "word_right")

-- Explorer filter prompt.
map("filter", "insert", "Escape", "cancel")
map("filter", "insert", "Ctrl+c", "cancel")
map("filter", "insert", "Backspace", "backspace")
map("filter", "insert", "Ctrl+v", "paste")
map("filter", "insert", "Return", "accept")
map("filter", "insert", "Left", "left")
map("filter", "insert", "Right", "right")
map("filter", "insert", "Home", "line_start")
map("filter", "insert", "End", "line_end")
map("filter", "insert", "Delete", "delete_next")
map("filter", "insert", "Ctrl+Backspace", "delete_word_back")
map("filter", "insert", "Ctrl+w", "delete_word_back")
map("filter", "insert", "Ctrl+Delete", "delete_word")
map("filter", "insert", "Ctrl+u", "delete_to_line_start")
map("filter", "insert", "Ctrl+Left", "word_left")
map("filter", "insert", "Ctrl+Right", "word_right")

-- Pointer: select tabs or panes, drag dividers or terminal selections, and move panes.
map("global", "all", "Mouse1", "pointer_select")
map("global", "all", "Ctrl+Mouse1", "pointer_toggle")
map("global", "all", "Shift+Mouse1", "pointer_range")
map("global", "all", "Alt+Mouse1", "pointer_move")


map("explorer", "normal", "g,g", "first_line")
map("explorer", "normal", "G", "last_line")
map("explorer", "normal", "Home", "first_line")
map("explorer", "normal", "End", "last_line")
map("explorer", "normal", "Alt+d", "half_down")
map("explorer", "normal", "Alt+u", "half_up")
map("explorer", "normal", "PageDown", "half_down")
map("explorer", "normal", "PageUp", "half_up")
map("explorer", "normal", "f", "find_char")
map("explorer", "normal", "F", "find_back")
map("explorer", "normal", "n", "find_next")
map("explorer", "normal", "N", "find_prev")
map("explorer", "normal", "Alt+f", "filter")
map("filename", "insert", "Tab", "tab")

map("terminal", "insert", "Ctrl+b,[", "normal")
