"""The MCP server against a stand-in host."""
import json
import os
import subprocess
import sys
import tempfile
import threading
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

seen = []


class Host(BaseHTTPRequestHandler):
    def reply(self, status, value):
        data = json.dumps(value).encode()
        self.send_response(status)
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self):
        self.reply(200, {"sessions": []})

    def do_POST(self):
        body = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
        seen.append((self.path, body, self.headers["Origin"], self.headers["X-TailRemote"]))
        self.reply(409, {"error": "The agent is asking a question."})

    def log_message(self, *args):
        pass


server = ThreadingHTTPServer(("127.0.0.1", 0), Host)
threading.Thread(target=server.serve_forever, daemon=True).start()
url = f"http://127.0.0.1:{server.server_port}"
with tempfile.NamedTemporaryFile("w", suffix=".json") as config:
    json.dump({"box": url, "direct": "http://192.0.2.1:7443/?token=secret"}, config)
    config.flush()
    requests = [("initialize", {}), ("tools/list", {}),
                ("tools/call", {"name": "list_sessions", "arguments": {"host": "box"}}),
                ("tools/call", {"name": "send_message", "arguments": {"host": "box", "id": "a/b", "text": "hi"}}),
                ("tools/call", {"name": "list_agents", "arguments": {"host": "nope"}}),
                ("tools/call", {"name": "list_hosts", "arguments": {}})]
    run = subprocess.run(
        [sys.executable, str(Path(__file__).parents[1] / "clients/mcp/tailremote_mcp.py")],
        input="".join(json.dumps({"jsonrpc": "2.0", "id": i, "method": m, "params": p}) + "\n"
                      for i, (m, p) in enumerate(requests)),
        capture_output=True, text=True, timeout=30, env={**os.environ, "TAILREMOTE_HOSTS": config.name}, check=True)
results = [json.loads(line)["result"] for line in run.stdout.splitlines()]
assert results[0]["serverInfo"]["name"] == "tailremote"
assert len(results[1]["tools"]) == 8
assert results[2]["content"][0]["text"].startswith("The text below")
assert results[3]["isError"] and "asking" in results[3]["content"][0]["text"]
assert seen == [("/api/agents/sessions/a%2Fb/message", {"text": "hi"}, url, "1")]
assert results[4]["isError"] and "Unknown host" in results[4]["content"][0]["text"]
assert "192.0.2.1" in results[5]["content"][0]["text"] and "secret" not in run.stdout
print("test_agents_mcp: PASS")
