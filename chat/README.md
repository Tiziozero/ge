# Local chat for ge

Extract the update into the ge directory containing Makefile. Rebuild the editor with
`make -B` on Windows, or `make clean && make` on Linux. The Windows build adds
Winsock. Both builds use the project's SDL3 and cJSON. The archive contains source
changes only. Run the bridge separately with Python 3.9+ and no pip dependencies.

## Start on Windows

Start Ollama and use an installed chat model from `ollama list`. If needed,
`ollama pull qwen2.5-coder:7b` downloads the default. From ge in PowerShell run

```powershell
$env:GE_MODEL = "qwen2.5-coder:7b"
$env:GE_HISTORY_LIMIT = "40"
py -3 chat/server.py
```

Leave that terminal running and launch the rebuilt ge.exe. On Linux use
`GE_MODEL=qwen2.5-coder:7b python3 chat/server.py`. Stop the server with Ctrl+C.

## Dock

- Alt+' opens or focuses the right dock. In Visual or Visual Line mode the selected
  text is copied into the prompt. A different selection appends to an existing draft.
  Nothing is sent to the model until Enter.
- Enter sends. Shift+Enter inserts a newline. Arrow keys edit the draft.
  Ctrl+V pastes, Ctrl+Z undoes and Ctrl+U clears the draft.
- Esc, Alt+H or Alt+' returns focus to the editor. The dock stays across tabs.
  Click inside it to focus again. Ctrl+W while focused hides it and keeps the draft.
- Scroll with the wheel or Page Up/Down. Ctrl+C copies the last response.
  Ctrl+R reloads history. Send `/clear` by itself to erase saved conversation history.
- The submitted prompt is locked while waiting. You can edit files in the meantime.
  Failed sends leave the prompt editable. After an interrupted connection, refresh
  before retrying in case the bridge finished the turn.

## Server

| Environment variable | Default | Meaning |
| --- | --- | --- |
| GE_MODEL | qwen2.5-coder:7b | Ollama model tag |
| GE_OLLAMA | http://127.0.0.1:11434 | Ollama base URL |
| GE_SYSTEM | Built-in coding instruction | System message, empty to omit |
| GE_HISTORY_LIMIT | 40 | Positive number of prior messages |
| GE_HISTORY_FILE | ~/.ge/chat.json | Plaintext JSON, under the user's home by default |

Settings take effect at server startup. Each request sends the optional system
instruction, all retained prior messages in order, then the new user message once.
After a successful reply the server saves the newest N individual messages.
A reduced limit also trims the file on startup. Choose an even limit to retain pairs.
One conversation is shared by all editor windows and projects. Other local processes
can access this unauthenticated loopback API. Avoid submitting secrets.

| Request on http://127.0.0.1:8765 | Response |
| --- | --- |
| POST /chat with `{"message":"Hello"}` | `{"reply":"…"}` |
| GET /history | `{"history":[{"role":"user","content":"Hello"},{"role":"assistant","content":"…"}]}` |
| POST /clear | `{"ok":true}` |

The bridge accepts up to 4 MiB per chat request and the dock reads responses under
64 MiB. Errors use an HTTP error status and a JSON error string. Tests run against a
simulated Ollama endpoint with `python -m unittest discover -s chat`.
