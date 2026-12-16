# ge • controls

## Three ways to run or open things

| Shortcut | What opens | How to leave |
|---|---|---|
| `:` in Normal | A temporary command overlay across the bottom of the window | Escape or Ctrl+C hides it |
| Alt+T | A persistent shell in a new pane below | Alt+Q closes the pane |
| Alt+E | A file explorer in a new pane to the right | Enter opens a file in that pane, Alt+Q closes it |

The overlay leaves your layout alone. Type `:dir` on Windows or `:ls` on Unix and press Enter. ge runs one command in a fresh shell, shows the last eight lines and the exit code, then returns keyboard control to your editor. Hiding output leaves the process running. Type `:` again during execution to reveal it. Shell built-ins and available programs depend on your OS.

Terminal panes use Windows ConPTY or a Unix PTY with libvterm. PowerShell is the Windows default. GE_SHELL selects a different shell. Enter restarts a shell after it exits.

- Ctrl+R goes directly to the shell. PowerShell with PSReadLine and Bash normally use it for reverse history search. Type part of a command, then press Enter to run it. Ctrl+C cancels or interrupts in the terminal.
- Up and Down navigate shell history. Left, Right, Home, End, Backspace, Tab and Escape also go to the terminal. The running shell or application decides their behaviour. Alt pane shortcuts and Alt+N remain editor shortcuts.
- Drag across visible terminal text and press Ctrl+Shift+C to copy. Ctrl+Shift+V pastes. In editor panes these use the Visual selection or, for copy without a selection, the current line. Vim y and p still use the internal register.
- The terminal grid resizes with the pane and supports ANSI colours and alternate-screen applications. Only the current screen is selectable. Scrollback navigation, mouse reporting and complete terminal key coverage are still pending. Closing a pane ends its shell.

The explorer starts in ge's working directory. Use j/k or arrows to select, l or Enter to open, h or Backspace for the parent and R to refresh. Directories appear first with a trailing slash. Opening a file replaces the explorer with a text or image pane.

## Explorer file actions

| Key | Action |
|---|---|
| Enter | Open the selected item here |
| Ctrl+Enter | Open it in a new right split |
| Shift+Enter | Open it in a new tab |
| a / Shift+A | Create a file / folder in this directory |
| r | Rename the selected file |
| Delete | Confirm permanent deletion of the selected file |
| Shift+R | Refresh |
| / | Filter this directory by name |

With the filter open, type a case-insensitive part of a filename or folder name. Results update as you type. Enter keeps the filter, Escape cancels the edit, and Escape in the explorer clears it. Each explorer pane remembers its own filter.

Type the new file or folder name in the footer. Enter applies it and Escape cancels. Existing names are protected. Renaming a file updates its open panes. Deleting an open text file keeps its buffer available to save under a new name. The two modified Enter shortcuts also open file-finder and grep results, including the matched line for grep.

## Image viewer

Open a PNG or BMP through the explorer, Alt+P file finder, Ctrl+Shift+O file dialog, or a command-line path. The image opens read-only, centred at its original size or scaled down to fit. The footer shows its pixel dimensions. PNG requires SDL 3.4 or later, included in the Windows build.

| Keys in an image pane | Action |
|---|---|
| Ctrl++ / Ctrl+- | Zoom in / out |
| Ctrl+0 | Fit the image again |
| Arrow keys or h/j/k/l | Pan a zoomed image |

## Fonts and zoom

Edit the settings at the top of config and press F5. Paths may be absolute or relative to ge.exe. Use an unquoted monospace font path, even with spaces. For example:

```text
@font C:/Windows/Fonts/consola.ttf
@font_size 18
@resize_step 24
```

Use `@font auto` for GE_FONT and platform fallbacks. Font size accepts 8–48. The resize step accepts 1–256 pixels. Invalid settings leave the current font and bindings in place during reload.

Ctrl++ or Ctrl+= increases the size and Ctrl+- reduces it. Ctrl+0 restores the configured size. The numeric keypad also works. From a text pane, zoom changes the session font size. F5 reloads the configured size.

## Layout

| Keys | Action |
|---|---|
| Alt+V / Alt+S | Split right / below into a new blank editor |
| Alt+H / J / K / L | Focus left / down / up / right |
| Alt+Left / Right / Up / Down | Swap with the adjacent pane, keeping focus on the moved pane |
| Left Alt + mouse drag | Drop a pane on another pane to swap them |
| Alt+Shift+H / L | Narrow / widen by the configured step |
| Alt+Shift+K / J | Shorten / lengthen by the configured step |
| Alt+W | Cycle panes |
| Alt+Q | Close this pane. Closing the only pane closes its tab |
| Alt+N / Alt+Shift+Q | New tab / close tab |
| Alt+1 through Alt+9 | Select a tab |

Hold Alt for each directional shortcut. Resize adjusts the nearest split on that axis. You can also drag a divider.

## Motions

- `gg` jumps to the first line and `G` to the last. Both land on the first nonblank character. Prefix either with a line number, as in `12G` or `12gg`.
- These jumps extend a Visual selection and work as linewise operator motions. Use `dG` to delete through the last line or `ygg` to yank through the first.

- `w` and `b` move between word starts. `e` moves to the end of a word. Try `2e` or `de`.
- `f` followed by a character lands on its next occurrence on this line. `F` searches backwards.
- `t` stops one character before the target. `T` searches backwards and stops just to its right.
- `cfa` changes through the next a. `dt'` deletes up to the next apostrophe, preserving it. `d2f,` deletes through the second comma. A failed search leaves the text and cursor alone.
- Use the same motions with Visual selections and yank. Escape or Ctrl+C cancels a pending command.

## Mapping sequences

Edit config beside the executable, then press F5. Commas separate successive tokens, with no spaces inside the sequence. For example, these optional bindings let you type g followed by e or t in Normal mode.

```text
keymap file normal g,e explorer
keymap file normal g,t terminal
```

Choose a prefix with no direct binding. Exact bindings win. The default Mouse1 binding selects tabs and panes and starts divider or terminal-selection drags. Alt+Mouse1 starts a pane move. Escape cancels a partial sequence. To change the shortcuts, edit the matching lines in config. Ctrl+W has no default binding.
