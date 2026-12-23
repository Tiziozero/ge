"""One private, persistent conversation for ge. Python standard library only."""
import json
import os
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from tempfile import NamedTemporaryFile
from threading import Lock
from urllib.error import HTTPError, URLError
from urllib.request import Request, ProxyHandler, build_opener

HOST, PORT = "127.0.0.1", 8765
MODEL = os.getenv("GE_MODEL", "qwen2.5-coder:7b")
SYSTEM = os.getenv("GE_SYSTEM", "You are a coding assistant. Give concise, practical answers.")
OLLAMA = os.getenv("GE_OLLAMA", "http://127.0.0.1:11434").rstrip("/")
LIMIT = int(os.getenv("GE_HISTORY_LIMIT", "40"))
FILE = Path(os.getenv("GE_HISTORY_FILE", "~/.ge/chat.json")).expanduser()
MAX_BODY = 4 << 20


def ask(messages):
    context = ([{"role": "system", "content": SYSTEM}] if SYSTEM else []) + messages
    payload = {"model": MODEL, "stream": False, "messages": context}
    req = Request(OLLAMA + "/api/chat", json.dumps(payload).encode(),
                  {"Content-Type": "application/json"})
    with build_opener(ProxyHandler({})).open(req, timeout=180) as response:
        message = json.load(response)["message"]
    reply = message["content"]
    if message["role"] != "assistant" or not isinstance(reply, str) or not reply.strip() or "\0" in reply:
        raise ValueError("Invalid reply")
    reply.encode()
    return reply


class Conversation:
    def __init__(self, path, limit):
        if limit < 1:
            raise ValueError("GE_HISTORY_LIMIT must be positive")
        self.path, self.limit = path, limit
        self.lock = Lock()
        self.history = []
        if path.exists():
            rows = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(rows, list) or not all(
                isinstance(row, dict) and row.get("role") in ("user", "assistant")
                and isinstance(row.get("content"), str) for row in rows
            ):
                raise ValueError(f"Invalid chat history in {path}")
            self.history = rows
            if len(rows) > limit:
                self.commit(rows)

    def commit(self, rows):
        kept = rows[-self.limit:]
        self.path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        temp = NamedTemporaryFile(dir=self.path.parent, delete=False)
        try:
            with temp:
                temp.write(json.dumps(kept, ensure_ascii=False).encode())
                temp.flush()
                os.fsync(temp.fileno())
            os.replace(temp.name, self.path)
        finally:
            Path(temp.name).unlink(missing_ok=True)
        self.history = kept


class Handler(BaseHTTPRequestHandler):
    def send_json(self, status, data):
        body = json.dumps(data, ensure_ascii=False).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def error(self, status, reason):
        self.send_json(status, {"error": reason})

    def allowed(self):
        if self.headers.get("Origin") or self.headers.get("Host") not in (
                f"127.0.0.1:{self.server.server_port}", f"localhost:{self.server.server_port}"):
            self.error(403, "Local editor requests only")
            return False
        return True

    def do_GET(self):
        if not self.allowed():
            return
        if self.path != "/history":
            return self.error(404, "Not found")
        # Commits replace the list, so readers see a complete snapshot even during inference.
        self.send_json(200, {"history": self.server.chat.history})

    def do_POST(self):
        if not self.allowed():
            return
        chat = self.server.chat
        if self.path == "/clear":
            try:
                with chat.lock:
                    chat.commit([])
            except OSError:
                return self.error(500, "Cannot clear history file")
            return self.send_json(200, {"ok": True})
        if self.path != "/chat":
            return self.error(404, "Not found")
        try:
            size = int(self.headers.get("Content-Length", "0"))
            if size > MAX_BODY:
                return self.error(413, "Message exceeds 4 MiB")
            if size <= 0:
                raise ValueError()
            data = json.loads(self.rfile.read(size).decode())
            prompt = data.get("message") if isinstance(data, dict) else None
            if not isinstance(prompt, str) or not prompt.strip() or "\0" in prompt:
                raise ValueError()
            prompt.encode()
        except (ValueError, RecursionError):
            return self.error(400, "Expected a non-empty message string")
        with chat.lock:
            messages = chat.history + [{"role": "user", "content": prompt}]
            try:
                reply = ask(messages)
            except HTTPError as exc:
                return self.error(502, f"Ollama HTTP {exc.code}. Check model {MODEL}")
            except TimeoutError:
                return self.error(504, "Ollama timed out")
            except (URLError, OSError, ValueError, KeyError, TypeError, RecursionError):
                return self.error(502, "Check Ollama connection and reply")
            try:
                chat.commit(messages + [{"role": "assistant", "content": reply}])
            except OSError:
                return self.error(500, "Cannot save history file")
        self.send_json(200, {"reply": reply})


if __name__ == "__main__":
    with ThreadingHTTPServer((HOST, PORT), Handler) as server:
        server.chat = Conversation(FILE, LIMIT)
        print(f"ge chat on http://{HOST}:{PORT} using {MODEL}")
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            pass
