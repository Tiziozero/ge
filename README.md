# ge • modal editor

See [CONTROLS.md](CONTROLS.md) for the pane, overlay, motion and sequence guide.

## Windows with Clang x64

Back up any customised config and merge the new bindings in the supplied file. Keep your existing include/SDL3 and include/SDL3_ttf directories and working x64 DLLs. Copy engine/, frontend/, vendor/, config and build.bat into the project. The batch file compiles the bundled MIT-licensed libvterm 0.3.3 sources directly. Keep vendor/vterm/LICENSE with redistributions. ConPTY requires Windows 10 version 1809 or newer and a matching or newer Windows SDK. From PowerShell run

    .\build.bat
    .\ge.exe main.gala

You can also double-click ge.exe. Keep config next to ge.exe. The batch script needs clang, Windows SDK/CRT and LLVM or Visual Studio tools for creating import libraries.

On Linux with SDL3 and SDL3_ttf development packages installed, from this directory run

    cc -std=c11 -Ivendor/vterm/include engine/*.c frontend/*.c vendor/vterm/src/*.c -lSDL3_ttf -lSDL3 -lutil -o ge
    ./ge main.gala

With @font auto, GE_FONT overrides the default monospace font. Use a full path. The optional CMake build copies the mapping file and bundled font on build. Edit the source copy too if you want to keep customisations across CMake rebuilds.

## Interactive terminals

Open a pane with Alt+T. The Windows backend attaches PowerShell directly to ConPTY. For PowerShell 7, set $env:GE_SHELL = 'pwsh.exe -NoLogo' before launching ge. A custom Windows command line may include arguments. Quote executable paths containing spaces. On Linux and macOS GE_SHELL takes an executable path, falling back to SHELL and then Bash or sh.

Ctrl+Shift+C copies the Visual selection or the current editor line. In a terminal, drag across visible cells and use Ctrl+Shift+C. Ctrl+Shift+V pastes from the OS clipboard. See CONTROLS.md for terminal key routing and limitations.

## Fonts and pane movement

The first lines in config configure @font, @font_size and @resize_step. Press F5 to reload. Ctrl++ and Ctrl+- zoom, and Ctrl+0 resets. Alt+Arrow or left Alt+drag swaps panes within the active tab. See CONTROLS.md for examples.

## Mapping

Settings use `@name value`. Shortcuts use `keymap <scope> <mode> <keybinding> <action>`. Only the configured filename `config` is loaded, from beside the executable. To migrate custom shortcuts, copy the corresponding scoped line from the supplied config and change its key. For example:

    keymap file normal q cut
    keymap explorer normal r rename
    keymap explorer normal / filter

Scopes are global, file, explorer, image, terminal, search, command, filename and filter. The file scope follows the modal editor. Visual Line shares Visual mappings. Explorer, image and terminal use normal mode. Text-entry prompts use insert mode. The mode all works across modes. A matching scope takes priority over global, then an exact mode takes priority over all. Prompts accept their own editing actions. The supplied config lists the keyboard actions and defaults.

Use lowercase letters with modifiers (such as Ctrl+Shift+s), uppercase printable letters for shifted text, and comma-separated tokens for sequences (such as g,g). Space and Comma name the literal characters. Exact shortcuts win over longer sequences. Unbound text types normally in an input field, and unbound terminal input goes to the shell. Press F5 to reload. A malformed line, unknown scope, mode or action, or duplicate shortcut within a scope and mode leaves the active settings in place.

## Default controls

- Start in Normal. Press i to type and Escape to return. I inserts before the first nonblank. a appends after the cursor and A appends at line end.
- h j k l move left, down, up and right. w and b move by word. 0 and $ go to line boundaries.
- x deletes at the cursor, X deletes backwards. s substitutes and S changes the line.
- d and c wait for a movement. Try dw, cw, d$, 2dd or 2d2w. dd deletes a line and cc changes one. D and C act to the end of the line.
- v starts character selection and V selects whole lines. Move to extend and press d or x to delete, c or s to replace. Uppercase X, D, C and S act on whole selected lines. Repeat v or V to leave its mode.
- Ctrl+Shift+O opens, Ctrl+Shift+S saves, Ctrl+Shift+A saves as, Ctrl+Shift+V pastes. PNG and BMP files open in a read-only viewer. See CONTROLS.md for image zoom and pan.
## Tabs and panes

- Alt+N creates a blank tab. Use Ctrl+Shift+O there to open another file. Click a tab or use Alt+1 through Alt+9 to select it. Each tab owns a layout and an active pane. Each editor pane has its own document, search query, cursor and undo tree. Splits start blank. Ctrl+Shift+O, Alt+P and Alt+G open files in the focused pane. The yank register is shared.
- Alt+V splits right, Alt+S splits below and Alt+Q closes the focused pane. Alt+E opens an explorer. Alt+T opens a persistent shell.
- Alt+h/j/k/l focuses the adjacent pane left/down/up/right. Alt+W cycles panes. Drag a divider to resize.
- Alt+Shift+Q closes the current tab. Closing its only pane also closes the tab. Closing the last tab leaves an empty editor. Discard confirmation protects unsaved changes.
- Alt+D and Alt+U move the cursor and viewport down and up by half of the focused pane's visible rows. Visual mode extends the selection.
- Ctrl+C or Escape cancels a shell prompt or dismisses output. A launched process continues running when hidden.

## Search

- Alt+F previews literal, case-sensitive matches in the active buffer. Type a query and press Enter. Normal n repeats forward, ? or N backward. Search wraps. Each pane remembers its last accepted query.
- Alt+P filters relative file paths by case-insensitive substring. Alt+G searches file contents by case-sensitive literal text. Both start at the working directory that ge inherited when launched. Grep searches saved files and lists the first hit on each matching line.
- Up/Down or Ctrl+K/J moves between matches or results. Enter opens the selected file or jumps to the matching line. Escape or Ctrl+C cancels. Ctrl+V pastes a single line into the query.
- Directory searches return up to 256 results. Narrow the query to see other matches. The scanner skips links, .git, node_modules and paths deeper than 48 directories. Grep skips unreadable files, files containing NUL and files over 8 MiB.

## Register and history

- o opens below and O above. Escape ends the Insert session.
- yy or Y copies a line, yw copies to the next word, and Visual y copies the selection. Counts work with yanks and puts. The internal register also receives deletions and changes. Ctrl+Shift+V uses the system clipboard.
- p puts after the cursor, P before. Linewise puts go below or above. Visual p replaces the selection.
- u undoes one change. Ctrl+R redoes the preferred branch. Ctrl+Shift+R at a fork rotates to the next branch and redoes its first step. For example, type iOLD then Escape, u, iNEW, Escape, u, Ctrl+Shift+R to recover OLD.
- History is kept in memory for the open document. A save marks the current node and starts a fresh undo group. Opening another file clears history and preserves the register.

## One-shot shell overlay

Press : in Normal mode, type a command, then Return. For example use :dir on Windows or :ls on Linux. Commands use cmd.exe on Windows and /bin/sh on Unix. They inherit the editor process working directory and environment. Each command runs in a fresh shell without interactive input. These are shell commands, including any file operations they perform. There are no built-in Ex commands.

Backspace edits the prompt. Ctrl+V pastes the first clipboard line. Escape cancels before execution or hides output while a running process continues. Press : during execution to show it again. The bottom overlay shows the last eight output lines, clipped to window width, and exit status. One command can run at a time.

## Scope

Up to nine tabs each support up to sixteen independent panes, subject to available space. The layout indexes panel slots. Each slot holds an editor, explorer or PTY-backed terminal. Switching tabs returns to Normal. The engine owns editing, motion, selection and mapping logic. The SDL frontend supplies key tokens, file dialogs, clipboard and drawing.

This is a Vim-style subset. Text objects and full Vim compatibility are outside this version. Use a scratch file for experiments. UTF-8 movement works by code point with one display cell per code point and four-column tab stops. Saving replaces the destination, can break links and does not detect external changes.
