#!/usr/bin/env python3
"""The one way out of the loop's sandbox (tools/loop/sandbox.sh --net).

Usage: netproxy.py --socket <path> --allow <hosts file> --auth <Pi auth.json>
                   [--provider deepseek] [--upstream https://api.deepseek.com]

It listens on a Unix socket and answers two kinds of request, and nothing else:

  CONNECT <host>:443               a tunnel, if the host is in the allow-list file
  POST /model/chat/completions     the model API; the key is added here, so the sandbox has none

Every refusal is one line on stderr: "netproxy: STOP ...".
"""
import argparse
import http.client
import http.server
import json
import os
import select
import socket
import socketserver
import sys
import urllib.parse

MODEL_PATH = "/model/chat/completions"
# Headers that belong to one hop, and the ones this proxy sets itself.
DROP = {"host", "authorization", "connection", "keep-alive", "proxy-connection",
        "proxy-authorization", "transfer-encoding", "te", "upgrade", "expect"}


def read_hosts(path):
    """The host names of docs/reference/ALLOWED-HOSTS: one per line, # starts a comment."""
    with open(path, encoding="utf8") as f:
        lines = (line.split("#", 1)[0].strip().lower() for line in f)
        return {line for line in lines if line}


def tunnel_target(target, hosts):
    """(host, 443) for an allowed CONNECT target, else None."""
    host, sep, port = target.rpartition(":")
    host = host.lower()
    return (host, 443) if sep and port == "443" and host in hosts else None


class Handler(http.server.BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"
    timeout = 900

    def log_message(self, *args):
        pass

    def refuse(self, code, why):
        print(f"netproxy: STOP {why}", file=sys.stderr, flush=True)
        body = f"netproxy: STOP {why}\n".encode()
        self.close_connection = True
        self.send_response(code)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)

    def do_CONNECT(self):
        target = tunnel_target(self.path, self.server.hosts)
        if target is None:
            return self.refuse(403, f"host not allowed: {self.path[:200]!r}")
        try:
            remote = socket.create_connection(target, timeout=30)
        except OSError as e:
            return self.refuse(502, f"cannot reach {target[0]}: {e}")
        self.close_connection = True
        self.send_response(200)
        self.end_headers()
        with remote:
            ends = {self.connection: remote, remote: self.connection}
            while True:
                ready, _, _ = select.select(list(ends), [], [], self.timeout)
                if not ready:
                    return
                for end in ready:
                    data = end.recv(65536)
                    if not data:
                        return
                    ends[end].sendall(data)

    def do_POST(self):
        if self.path != MODEL_PATH:
            return self.refuse(403, f"path not allowed: {self.path[:200]!r}")
        length = self.headers.get("Content-Length", "")
        if not length.isdigit():
            return self.refuse(411, "model request without a Content-Length")
        body = self.rfile.read(int(length))
        up = self.server.upstream
        headers = {k: v for k, v in self.headers.items() if k.lower() not in DROP}
        headers["Authorization"] = f"Bearer {self.server.key}"
        kind = http.client.HTTPSConnection if up.scheme == "https" else http.client.HTTPConnection
        conn = kind(up.netloc, timeout=self.timeout)
        try:
            conn.request("POST", up.path.rstrip("/") + MODEL_PATH[len("/model"):], body, headers)
            answer = conn.getresponse()
        except OSError as e:
            conn.close()
            return self.refuse(502, f"model API: {e}")
        # The answer streams; its end is the end of the connection.
        self.close_connection = True
        self.send_response(answer.status)
        for k, v in answer.getheaders():
            if k.lower() not in DROP and k.lower() != "content-length":
                self.send_header(k, v)
        self.send_header("Connection", "close")
        self.end_headers()
        try:
            while data := answer.read1(65536):
                self.wfile.write(data)
                self.wfile.flush()
        finally:
            conn.close()


class Server(socketserver.ThreadingMixIn, socketserver.UnixStreamServer):
    daemon_threads = True

    def handle_error(self, request, client_address):
        # A client that goes away is normal; its traceback is noise.
        print(f"netproxy: connection ended: {sys.exc_info()[1]!r}", file=sys.stderr, flush=True)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--socket", required=True)
    p.add_argument("--allow", required=True)
    p.add_argument("--auth", required=True)
    p.add_argument("--provider", default="deepseek")
    p.add_argument("--upstream", default="https://api.deepseek.com")
    a = p.parse_args()
    with open(a.auth, encoding="utf8") as f:
        key = json.load(f).get(a.provider, {}).get("key", "")
    # Pi also accepts "$NAME" and "!command" here; this proxy takes a literal key only.
    if not key or key[0] in "$!":
        sys.exit(f"netproxy: STOP no literal key for {a.provider} in the auth file")
    os.umask(0o077)
    with Server(a.socket, Handler) as server:
        server.hosts = read_hosts(a.allow)
        server.key = key
        server.upstream = urllib.parse.urlsplit(a.upstream)
        server.serve_forever()


if __name__ == "__main__":
    main()
