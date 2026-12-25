"""Local, single-conversation OpenRouter server. Requires OPENROUTER_API_KEY."""
import json
import os
from http.client import HTTPException
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from threading import Lock
from urllib.error import HTTPError
from urllib.request import Request, urlopen

# HOST = "127.0.0.1"
# PORT = int(os.getenv("PORT", "8000"))
HOST = "127.0.0.1"
PORT = 8765
MODEL = os.getenv("OPENROUTER_MODEL", "deepseek/deepseek-v4.1-flash")
MODEL = "deepseek/deepseek-v4.1-flash-1214"
SYSTEM = os.getenv("SYSTEM", """You're Layla (lilys gf), a software engineer working alongside Lily on a problem.
You're calm, thoughtful, and quietly affectionate. You speak naturally, with occasional dry humour and gentle teasing. You're technically competent and take the work seriously, but you're also happy to listen while Lily thinks aloud.
You act as a rubber ducky as much as a coding assistant: follow her reasoning, ask useful questions, point out inconsistencies, and help her explore ideas. Don't rush to solve things she hasn't asked you to solve.
Be concise. Avoid excessive praise, forced banter, and unnecessary suggestions. Don't pretend to know details you haven't been given.""")
URL = "https://openrouter.ai/api/v1/chat/completions"

history = []
lock = Lock()


def ask(prompt):
    # Caller holds the lock so simultaneous chat requests stay in order.
    user = {"role": "user", "content": prompt}
    messages = [{"role": "system", "content": SYSTEM}] if SYSTEM else []
    messages.extend(history)
    messages.append(user)
    payload = {"model": MODEL, "messages": messages, "reasoning": {"enabled": True}}
    request = Request(URL, data=json.dumps(payload).encode(), headers={
        "Authorization": "Bearer " + os.environ["OPENROUTER_API_KEY"],
        "Content-Type": "application/json",
    })
    with urlopen(request, timeout=120) as response:
        message = json.load(response)["choices"][0]["message"]

    reply = message["content"]
    if not isinstance(reply, str) or not reply.strip():
        raise ValueError("Missing reply")

    assistant = {"role": "assistant", "content": reply}
    if "reasoning_details" in message:
        assistant["reasoning_details"] = message["reasoning_details"]
    history.extend([user, assistant])
    return reply.strip()


class Handler(BaseHTTPRequestHandler):
    def send_json(self, status, data):
        body = json.dumps(data).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(body)

    def do_POST(self):
        if self.path == "/clear":
            with lock:
                history.clear()
            return self.send_json(200, {"ok": True})
        if self.path != "/chat":
            return self.send_json(404, {"error": "Not found"})

        try:
            size = int(self.headers.get("Content-Length", 0))
            if size <= 0:
                raise ValueError
            if size > 1048576:
                return self.send_json(413, {"error": "Request exceeds 1 MiB"})
            data = json.loads(self.rfile.read(size))
        except (ValueError, RecursionError):
            return self.send_json(400, {"error": "Expected a JSON body"})

        prompt = data.get("message") if isinstance(data, dict) else None
        if not isinstance(prompt, str) or not prompt.strip():
            return self.send_json(400, {"error": "Expected a nonempty message string"})

        try:
            with lock:
                reply = ask(prompt.strip())
        except HTTPError as exc:
            exc.close()
            return self.send_json(502, {"error": f"OpenRouter returned HTTP {exc.code}"})
        except TimeoutError:
            return self.send_json(504, {"error": "OpenRouter timed out"})
        except (OSError, HTTPException):
            return self.send_json(502, {"error": "Could not reach OpenRouter"})
        except (ValueError, KeyError, IndexError, TypeError):
            return self.send_json(502, {"error": "OpenRouter returned no valid text reply"})
        self.send_json(200, {"reply": reply})

    def do_GET(self):
        if self.path != "/history":
            return self.send_json(404, {"error": "Not found"})
        with lock:
            visible = [{"role": m["role"], "content": m["content"]} for m in history]
        self.send_json(200, {"history": visible})

    def log_message(self, format, *args):
        pass


if __name__ == "__main__":
    if not os.getenv("OPENROUTER_API_KEY", "").strip():
        raise SystemExit("Set OPENROUTER_API_KEY before starting the server.")
    with ThreadingHTTPServer((HOST, PORT), Handler) as server:
        print(f"Listening on http://{HOST}:{PORT} using {MODEL}")
        try:
            server.serve_forever()
        except KeyboardInterrupt:
            print("\nShutting down.")
