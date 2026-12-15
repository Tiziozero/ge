# ge • controls

## Three ways to run or open things

| Shortcut | What opens | How to leave |
|---|---|---|
| `:` in Normal | A temporary command overlay across the bottom of the window | Escape or Ctrl+C hides it |
| Alt+T or `g` then `t` | A persistent shell in a new pane below | Alt+Q closes the pane |
| Alt+E or `g` then `e` | A file explorer in a new pane to the right | Enter opens a file in that pane, Alt+Q closes it |

The overlay leaves your layout alone. Type `:dir` on Windows or `:ls` on Unix and press Enter. ge runs one command in a fresh shell, shows the last eight lines and the exit code, then returns keyboard control to your editor. Hiding output leaves the process running. Type `:` again during execution to reveal it. Shell built-ins and available programs depend on your OS.

Terminal panes use Windows ConPTY or a Unix PTY with libvterm. Alt+G followed by t also opens a terminal from Normal mode. PowerShell is the Windows default. GE_SHELL selects a different shell. Enter restarts a shell after it exits.

- Ctrl+R goes directly to the shell. PowerShell with PSReadLine and Bash normally use it for reverse history search. Type part of a command, then press Enter to run it. Ctrl+C cancels or interrupts in the terminal.
- Up and Down navigate shell history. Left, Right, Home, End, Backspace, Tab and Escape also go to the terminal. The running shell or application decides their behaviour. Alt pane shortcuts and Ctrl+T remain editor shortcuts.
- Drag across visible terminal text and press Ctrl+Shift+C to copy. Ctrl+Shift+V pastes. In editor panes these use the Visual selection or, for copy without a selection, the current line. Vim y and p still use the internal register.
- The terminal grid resizes with the pane and supports ANSI colours and alternate-screen applications. Only the current screen is selectable. Scrollback navigation, mouse reporting and complete terminal key coverage are still pending. Closing a pane ends its shell.

The explorer starts in ge's working directory. Use j/k or arrows to select, l or Enter to open, h or Backspace for the parent and r to refresh. Directories appear first with a trailing slash. Opening a file converts the explorer to an independent editor and keeps your original pane intact.

## Fonts and zoom

Edit the settings at the top of keys.map and press F5. Paths may be absolute or relative to ge.exe. Use an unquoted monospace font path, even with spaces. For example:

```text
@font C:/Windows/Fonts/consola.ttf
@font_size 18
@resize_step 24
```

Use `@font auto` for GE_FONT and platform fallbacks. Font size accepts 8–48. The resize step accepts 1–256 pixels. Invalid settings leave the current font and bindings in place during reload.

Ctrl++ or Ctrl+= increases the size and Ctrl+- reduces it. Ctrl+0 restores the configured size. The numeric keypad also works. Zoom applies to all panes for the current session. F5 reloads the configured size.

## Layout

| Keys | Action |
|---|---|
| Alt+V / Alt+S | Split right / below into a new blank editor |
| Alt+H / J / K / L | Focus left / down / up / right |
| Alt+Left / Right / Up / Down | Swap with the adjacent pane, keeping focus on the moved pane |
| Left Alt + mouse drag | Drop a pane on another pane to swap them |
| Alt+Shift+H / L | Narrow / widen by the configured step |
| Alt+Shift+K / J | Shorten / lengthen by the configured step |
| Ctrl+Tab | Cycle panes |
| Alt+Q | Close this pane. Closing the only pane closes its tab |
| Ctrl+T / Ctrl+Shift+W | New tab / close tab |
| Alt+1 through Alt+9 | Select a tab |

Hold Alt for each directional shortcut. Resize adjusts the nearest split on that axis. You can also drag a divider. Ctrl+Backslash and Ctrl+Shift+Backslash remain available for splits.

## Motions

- `w` and `b` move between word starts. `e` moves to the end of a word. Try `2e` or `de`.
- `f` followed by a character lands on its next occurrence on this line. `F` searches backwards.
- `t` stops one character before the target. `T` searches backwards and stops just to its right.
- `cfa` changes through the next a. `dt'` deletes up to the next apostrophe, preserving it. `d2f,` deletes through the second comma. A failed search leaves the text and cursor alone.
- Use the same motions with Visual selections and yank. Escape or Ctrl+C cancels a pending command.

## Mapping sequences

Edit keys.map beside the executable, then press F5. Commas separate successive tokens, with no spaces inside the sequence. For example, these defaults let you type g followed by e or t in Normal mode.

```text
normal g,e explorer
normal g,t terminal
```

Choose a prefix with no direct binding. Exact bindings win. Escape cancels a partial sequence. To change the shortcuts, edit the matching lines in keys.map. Ctrl+W has no default binding.
