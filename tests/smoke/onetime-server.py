#!/usr/bin/env python3
# A one-time link behind a redirect, for ci/smoke-test: /start on one site
# (127.0.0.1) redirects to /callback?code=1 on another (localhost), as an
# OAuth sign-in returns to a site with its one-time code. The callback page
# loads /after.js. Every request is logged as "PATH<TAB>USER-AGENT" to the
# file given, so the test sees how often the callback was asked for and
# with which user agent each request went out.
#
#   onetime-server.py PORT LOG
import http.server
import sys

port, log = int(sys.argv[1]), sys.argv[2]


class Handler(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        with open(log, "a") as out:
            out.write(f"{self.path}\t{self.headers.get('User-Agent', '')}\n")
        if self.path == "/start":
            self.send_response(302)
            self.send_header("Location", f"http://localhost:{port}/callback?code=1")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if self.path.startswith("/callback"):
            body = b'<!doctype html><title>Signed in</title><p>Signed in.</p><script src="/after.js"></script>'
            kind = "text/html"
        elif self.path == "/after.js":
            body = b"document.title = 'Signed in, script ran';"
            kind = "text/javascript"
        else:
            self.send_error(404)
            return
        self.send_response(200)
        self.send_header("Content-Type", kind)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def log_message(self, *args):
        pass


http.server.ThreadingHTTPServer(("127.0.0.1", port), Handler).serve_forever()
