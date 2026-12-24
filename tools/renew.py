#!/usr/bin/env python3
"""Spotify renewal links (the web page lives in renew/).

  tools/renew.py deploy         put the page online, or update it (asks for the Spotify client ID and secret)
  tools/renew.py add NAME       register a frame and print the link to text. Then run provision.py.
  tools/renew.py link NAME      print the link again
  tools/renew.py newlink NAME   replace the link; the old one stops working
  tools/renew.py status         who needs to renew, and when each frame last checked in
  tools/renew.py remove NAME    forget a frame

Keys live in dist/ (git-ignored). The page only ever sees their hashes.
"""
import getpass, hashlib, json, os, pathlib, re, secrets, subprocess, sys, tempfile, time, urllib.error, urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
sha = lambda s: hashlib.sha256(s.encode()).hexdigest()


def save(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump(data, f, indent=2)


class Renew:
    def __init__(self, dist=ROOT / "dist"):
        self.dist, self.path = dist, dist / "renew.json"
        self.conf = json.loads(self.path.read_text()) if self.path.exists() else {}

    def api(self, method, path="", body=None):
        if "url" not in self.conf:
            sys.exit("The page is not online yet. Run: tools/renew.py deploy")
        req = urllib.request.Request(self.conf["url"] + "/admin/frames" + path, json.dumps(body).encode() if body else None,
                                     {"Authorization": "Bearer " + self.conf["admin_key"], "User-Agent": "led-matrix",
                                      "Content-Type": "application/json"}, method=method)
        return urllib.request.urlopen(req, timeout=15).read()

    def meta(self, name):
        p = self.dist / name / "device.json"
        return p, json.loads(p.read_text()) if p.exists() else {"password": secrets.token_urlsafe(12)}

    def link(self, name):
        _, m = self.meta(name)
        if "renew_link" not in m:
            sys.exit(f"No link for {name!r}. Run: tools/renew.py add {name}")
        return f"{self.conf['url']}/f/{m['renew_link']}"

    def add(self, name, new_link=False):
        if not re.fullmatch(r"[a-z0-9-]{1,20}", name):
            sys.exit("name: use a-z, 0-9 and - only")
        p, m = self.meta(name)
        if new_link and "renew_key" not in m:
            sys.exit(f"No link for {name!r}. Run: tools/renew.py add {name}")
        if new_link or "renew_link" not in m:
            m["renew_link"] = secrets.token_urlsafe(24)
        m.setdefault("renew_key", secrets.token_urlsafe(24))
        save(p, m)                       # first, so a key the page knows is never lost
        self.api("PUT", "/" + name, {"link_hash": sha(m["renew_link"]), "key_hash": sha(m["renew_key"])})
        return self.link(name)

    def status(self):
        def ago(t):
            h = (time.time() - t) / 3600
            return "never" if not t else "just now" if h < 1 else f"{h:.0f} h ago" if h < 48 else f"{h / 24:.0f} days ago"
        for f in json.loads(self.api("GET")):
            left = 180 - int(time.time() - f["auth_at"]) // 86400
            state = ("not signed in yet" if not f["auth_at"] else "EXPIRED: text the link" if left <= 0
                     else f"{left} days left" + (": text the link soon" if left <= 21 else ""))
            wait = " (frame has not collected it yet)" if f["waiting"] else ""
            print(f"{f['name']:<20} {state}{wait}; frame last checked in {ago(f['seen_at'])}")

    def deploy(self):
        self.conf.setdefault("admin_key", secrets.token_urlsafe(32))
        save(self.path, self.conf)
        cid = input("Spotify client ID: ").strip()
        sec = getpass.getpass("Spotify client secret (hidden): ").strip()
        fd, tmp = tempfile.mkstemp(suffix=".json")      # mkstemp: only this user can read it
        try:
            with os.fdopen(fd, "w") as f:
                json.dump({"ADMIN_KEY": self.conf["admin_key"], "SPOTIFY_CLIENT_ID": cid, "SPOTIFY_CLIENT_SECRET": sec}, f)
            r = subprocess.run(["npx", "cf", "deploy", "--secrets-file", tmp], cwd=ROOT / "renew", text=True,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        finally:
            os.unlink(tmp)
        print(r.stdout)
        if r.returncode:
            sys.exit("Not deployed. If it says you are not signed in: cd renew && npx cf auth login")
        found = re.search(r"https://led-renew\.[\w.-]+\.workers\.dev", r.stdout)
        self.conf["url"] = found.group(0) if found else input("Page address shown above (https://...): ").strip().rstrip("/")
        save(self.path, self.conf)
        print(f"Online. In the Spotify dashboard, add this redirect URI exactly:\n  {self.conf['url']}/callback")


def main():
    a = sys.argv[1:]
    r = Renew()
    try:
        if a == ["deploy"]: r.deploy()
        elif a == ["status"]: r.status()
        elif len(a) == 2 and a[0] in ("add", "newlink"): print(r.add(a[1], a[0] == "newlink"))
        elif len(a) == 2 and a[0] == "link": print(r.link(a[1]))
        elif len(a) == 2 and a[0] == "remove": print(r.api("DELETE", "/" + a[1]).decode().strip())
        else: sys.exit(__doc__)
    except urllib.error.HTTPError as e:
        sys.exit(f"The page answered {e.code}.")
    except OSError as e:
        sys.exit(f"Cannot reach the page: {e}")


if __name__ == "__main__":
    main()
