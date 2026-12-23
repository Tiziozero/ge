import json
import tempfile
import threading
import unittest
from concurrent.futures import ThreadPoolExecutor
from http.client import HTTPConnection
from pathlib import Path
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
import server


class FakeOllama(BaseHTTPRequestHandler):
    def do_POST(self):
        payload = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        self.server.calls.append((self.path, payload))
        text = payload["messages"][-1]["content"]
        if text == "fail":
            self.send_error(500)
            return
        self.send_response(200)
        self.end_headers()
        self.wfile.write(json.dumps({"message": {"role": "assistant", "content": "ok " + text}}).encode())


def serve(handler, port=0):
    httpd = ThreadingHTTPServer(("127.0.0.1", port), handler)
    threading.Thread(target=httpd.serve_forever, kwargs={"poll_interval": .02}, daemon=True).start()
    return httpd


class ChatTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.path = Path(tmp.name) / "chat.json"
        self.fake = serve(FakeOllama)
        self.fake.calls = []
        self.addCleanup(self.fake.server_close)
        self.addCleanup(self.fake.shutdown)
        self.addCleanup(setattr, server, "OLLAMA", server.OLLAMA)
        server.OLLAMA = f"http://127.0.0.1:{self.fake.server_port}"
        self.api = serve(server.Handler)
        self.addCleanup(self.api.server_close)
        self.addCleanup(self.api.shutdown)
        self.api.chat = server.Conversation(self.path, 4)

    def call(self, path, data=None, status=200):
        conn = HTTPConnection("127.0.0.1", self.api.server_port, timeout=5)
        try:
            conn.request("GET" if path == "/history" else "POST", path,
                         json.dumps(data) if data is not None else None)
            res = conn.getresponse()
            self.assertEqual(status, res.status)
            return json.loads(res.read())
        finally:
            conn.close()

    def test_context_restart_trim_clear(self):
        rows = []
        for text in ("  α\n", "two", "three", "four"):
            self.api.chat = server.Conversation(self.path, 4)
            self.assertEqual(self.call("/chat", {"message": text}), {"reply": "ok " + text})
            path, payload = self.fake.calls[-1]
            self.assertEqual(path, "/api/chat")
            self.assertFalse(payload["stream"])
            rows.append({"role": "user", "content": text})
            system = [{"role": "system", "content": server.SYSTEM}] if server.SYSTEM else []
            self.assertEqual(payload["messages"], system + rows)
            rows.append({"role": "assistant", "content": "ok " + text})
            rows = rows[-4:]
            self.assertEqual(self.call("/history"), {"history": rows})
            self.assertEqual(json.loads(self.path.read_text(encoding="utf8")), rows)
        self.assertEqual(self.call("/clear"), {"ok": True})
        self.assertEqual(server.Conversation(self.path, 4).history, [])

    def test_errors(self):
        for bad in ([], {}, {"message": " "}, {"message": 1}):
            self.call("/chat", bad, 400)
        self.call("/unknown", {}, 404)
        self.call("/chat", {"message": "fail"}, 502)
        self.assertEqual(self.call("/history"), {"history": []})

    def test_serialized_turns(self):
        with ThreadPoolExecutor(2) as pool:
            list(pool.map(lambda text: self.call("/chat", {"message": text}), ["a", "b"]))
        rows = self.call("/history")["history"]
        self.assertEqual([r["role"] for r in rows], ["user", "assistant"] * 2)
        self.assertEqual(self.fake.calls[-1][1]["messages"][-3:], rows[:3])


if __name__ == "__main__":
    unittest.main()
