# ge • controls

## Three ways to run or open things

| Shortcut | What opens | How to leave |
|---|---|---|
| `:` in Normal | A temporary command overlay across the bottom of the window | Escape or Ctrl+C hides it |
| Alt+T or `g` then `t` | A persistent shell in a new pane below | Alt+Q closes the pane |
| Alt+E or `g` then `e` | A file explorer in a new pane to the right | Enter opens a file in that pane, Alt+Q closes it |

The overlay leaves your layout alone. Type `:dir` on Windows or `:ls` on Unix and press Enter. ge runs one command in a fresh shell, shows the last eight lines and the exit code, then returns keyboard control to your editor. Hiding output leaves the process running. Type `:` again during execution to reveal it. Shell built-ins and available programs depend on your OS.

The terminal pane runs cmd.exe on Windows or /bin/sh on Unix. Commands share a working directory and shell variables. Type a line and press Enter. Backspace edits the end, Ctrl+V pastes a line, and Escape or Ctrl+C clears the input. After exit, press Enter to restart. Closing a live terminal ends its shell. This first version uses pipes and a 16 KiB output tail. It supports line commands. Interactive full-screen apps, ANSI emulation, scrollback navigation and interrupt signals require more work.

The explorer starts in ge's working directory. Use j/k or arrows to select, l or Enter to open, h or Backspace for the parent and r to refresh. Directories appear first with a trailing slash. Opening a file converts the explorer to an independent editor and keeps your original pane intact.

## Layout

| Keys | Action |
|---|---|
| Alt+V / Alt+S | Split right / below into a new blank editor |
| Alt+H / J / K / L | Focus left / down / up / right |
| Alt+Shift+H / L | Narrow / widen the active pane by 24 pixels |
| Alt+Shift+K / J | Shorten / lengthen the active pane by 24 pixels |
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
