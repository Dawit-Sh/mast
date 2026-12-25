"""A local site for checking Mast's tab containers. Free, nothing leaves this PC.

Run:  python container-test-server.py        (then open http://localhost:8431)

What it shows, so two tabs of the same site can be told apart:
- who is signed in (a cookie set by the form),
- a note kept in the page's own storage (localStorage and IndexedDB),
- a token from the HTTP cache (the same in one container, different in another),
- links and pop-ups, to see that what a container tab opens stays in the container.

In a plain tab and in each container the page must show its own name, note and token.
"""

import html
import http.server
import secrets
import socket
import sys
import threading
import urllib.parse

PORT = 8431

PAGE = """<!doctype html>
<meta charset="utf-8">
<title>{title}</title>
<style>
  body {{ background:#000; color:#ededed; font:15px/1.5 Inter, "Segoe UI", sans-serif;
         max-width:640px; margin:40px auto; padding:0 20px; }}
  h1 {{ font-size:20px; font-weight:600; margin:0 0 4px; }}
  .who {{ font-size:34px; font-weight:600; margin:8px 0 20px; }}
  .box {{ border:1px solid #2a2a2a; border-radius:10px; padding:14px 16px; margin:12px 0;
          background:#070707; }}
  .k {{ color:#9a9a9a; font-size:12px; text-transform:uppercase; letter-spacing:.06em; }}
  .v {{ font-family:Consolas, monospace; word-break:break-all; }}
  input, button {{ font:inherit; color:#ededed; background:#141414; border:1px solid #2a2a2a;
                   border-radius:8px; padding:6px 10px; }}
  button {{ cursor:pointer; }}
  a {{ color:#ededed; }}
  .row {{ display:flex; gap:8px; flex-wrap:wrap; align-items:center; }}
</style>
<h1>Container test</h1>
<div class="k">Signed in as (cookie)</div>
<div class="who">{who}</div>

<form class="row" method="post" action="/login">
  <input name="name" placeholder="a name" autofocus>
  <button>Sign in</button>
  <a href="/logout">Sign out</a>
</form>

<div class="box">
  <div class="k">Note in this page's storage (localStorage)</div>
  <div class="v" id="ls">…</div>
  <div class="k" style="margin-top:8px">Same note in IndexedDB</div>
  <div class="v" id="idb">…</div>
  <div class="row" style="margin-top:10px">
    <input id="note" placeholder="a note">
    <button id="save">Save note</button>
  </div>
</div>

<div class="box">
  <div class="k">Token from the HTTP cache</div>
  <div class="v" id="token">…</div>
</div>

<div class="box">
  <div class="k">Opening things (each must show the same name as this tab)</div>
  <div class="row" style="margin-top:8px">
    <a href="/?from=link">Link, same tab</a>
    <a href="/?from=blank" target="_blank">Link, new tab</a>
    <a href="/?from=noopener" target="_blank" rel="noopener">Link, new tab, noopener</a>
    <button id="open">window.open</button>
    <button id="popup">Pop-up window</button>
  </div>
</div>

<script>
  const ls = document.getElementById('ls');
  const idbOut = document.getElementById('idb');
  ls.textContent = localStorage.getItem('note') || '(empty)';

  function db() {{
    return new Promise((ok, bad) => {{
      const open = indexedDB.open('container-test', 1);
      open.onupgradeneeded = () => open.result.createObjectStore('notes');
      open.onsuccess = () => ok(open.result);
      open.onerror = () => bad(open.error);
    }});
  }}
  async function readIdb() {{
    try {{
      const d = await db();
      const get = d.transaction('notes').objectStore('notes').get('note');
      get.onsuccess = () => {{ idbOut.textContent = get.result || '(empty)'; }};
    }} catch (e) {{ idbOut.textContent = 'error: ' + e; }}
  }}
  readIdb();

  document.getElementById('save').onclick = async () => {{
    const note = document.getElementById('note').value;
    localStorage.setItem('note', note);
    ls.textContent = note || '(empty)';
    const d = await db();
    d.transaction('notes', 'readwrite').objectStore('notes').put(note, 'note');
    readIdb();
  }};

  fetch('/cached').then(r => r.text()).then(t => {{
    document.getElementById('token').textContent = t;
  }});

  document.getElementById('open').onclick = () => window.open('/?from=window.open');
  document.getElementById('popup').onclick =
      () => window.open('/?from=popup', '_blank', 'popup,width=520,height=640');
</script>
"""


class Handler(http.server.BaseHTTPRequestHandler):
    def who(self):
        for part in self.headers.get("Cookie", "").split(";"):
            name, _, value = part.strip().partition("=")
            if name == "who":
                return urllib.parse.unquote(value)
        return ""

    def send(self, body, content_type="text/html; charset=utf-8", headers=()):
        data = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(len(data)))
        for name, value in headers:
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(data)

    def redirect(self, cookie=None):
        self.send_response(303)
        self.send_header("Location", "/")
        if cookie:
            self.send_header("Set-Cookie", cookie)
        self.end_headers()

    def do_GET(self):
        path = urllib.parse.urlparse(self.path).path
        if path == "/cached":
            # Kept by the browser for an hour: a second load in the same
            # container shows the same token without asking again.
            self.send(secrets.token_hex(8), "text/plain; charset=utf-8",
                      [("Cache-Control", "max-age=3600")])
        elif path == "/logout":
            self.redirect("who=; Path=/; Max-Age=0")
        elif path == "/":
            who = self.who()
            self.send(PAGE.format(
                title=(who or "nobody") + " - container test",
                who=html.escape(who) if who else "nobody"),
                headers=[("Cache-Control", "no-store")])
        else:
            self.send_error(404)

    def do_POST(self):
        length = int(self.headers.get("Content-Length", "0"))
        form = urllib.parse.parse_qs(self.rfile.read(length).decode("utf-8"))
        name = (form.get("name") or [""])[0].strip()[:40]
        if name:
            self.redirect("who=%s; Path=/; Max-Age=2592000; HttpOnly; SameSite=Lax"
                          % urllib.parse.quote(name))
        else:
            self.redirect()

    def log_message(self, fmt, *args):
        pass


class V6Server(http.server.ThreadingHTTPServer):
    address_family = socket.AF_INET6


def main():
    servers = [http.server.ThreadingHTTPServer(("127.0.0.1", PORT), Handler)]
    try:
        # "localhost" can mean ::1 first on Windows.
        servers.append(V6Server(("::1", PORT), Handler))
    except OSError:
        pass
    for server in servers[1:]:
        threading.Thread(target=server.serve_forever, daemon=True).start()
    print("Container test site on http://localhost:%d (Ctrl+C stops it)" % PORT)
    sys.stdout.flush()
    try:
        servers[0].serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
