"""provision.py image layout, and device.py against a digest-checking fake frame."""
import hashlib, http.server, json, pathlib, re, sys, threading, unittest
ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools"))
import device, provision


class Image(unittest.TestCase):
    @unittest.skipUnless(provision.FACTORY.exists(), "build the firmware first")
    def test_layout(self):
        v = {"tz": "CST6CDT,M3.2.0,M11.1.0", "con_pass": "pw-123", "sp_refresh": "T" * 400}
        img, plain = provision.build_image(v), provision.FACTORY.read_bytes()
        self.assertEqual(img[:0x9000], plain[:0x9000])
        self.assertEqual(img[0xE000:], plain[0xE000:])
        for s in ("cfg\0", *v.values()): self.assertIn(s.encode(), img[0x9000:0xE000])
        self.assertEqual(img[0], 0xE9); self.assertEqual(img[0x20000], 0xE9)     # valid boot images
        self.assertEqual(img[3] >> 4, 5)                                         # header says 32 MB flash
        parts = {l.split(",")[0]: int(l.split(",")[3], 16) for l in (ROOT / "partitions.csv").read_text().splitlines() if l and l[0] != "#"}
        self.assertEqual((parts["nvs"], parts["app0"]), (provision.NVS_AT, 0x20000))


class Names(unittest.TestCase):
    def test_setting_names_fit_nvs(self):
        src = (ROOT / "src/config.cpp").read_text().split("KEYS[] = {")[1].split("\n};")[0]
        known = re.findall(r'\{"(\w+)",', src)
        self.assertGreater(len(known), 15)
        self.assertEqual([k for k in known if len(k) > 15], [])
        used = set(re.findall(r'cfg(?:Set)?\("(\w+)"', "".join(p.read_text() for p in (ROOT / "src").glob("*.cpp"))))
        used |= set(re.findall(r'"((?:sp|renew|wifi|con|ota|webhook)_\w+|tz)":', (ROOT / "tools/provision.py").read_text()))
        self.assertEqual(used - set(known), set())


class Client(unittest.TestCase):
    def test_digest_and_upload(self):
        seen = []

        class H(http.server.BaseHTTPRequestHandler):
            def handle_one(self):
                body = self.rfile.read(int(self.headers.get("Content-Length") or 0))
                a = dict(re.findall(r'(\w+)="?([^",]+)', self.headers.get("Authorization", "")))
                h = lambda s: hashlib.md5(s.encode()).hexdigest()
                ok = a and a["response"] == h(":".join([h("led:led:pw"), "N", a["nc"], a["cnonce"], "auth", h(f"{self.command}:{self.path}")]))
                self.send_response(200 if ok else 401)
                if not ok: self.send_header("WWW-Authenticate", 'Digest realm="led", qop="auth", nonce="N", opaque="O"')
                self.end_headers(); self.wfile.write(b"ok"); seen.append((self.path, bool(ok), body))
            do_GET = do_POST = handle_one
            def log_message(self, *a): pass

        srv = http.server.HTTPServer(("127.0.0.1", 0), H)
        threading.Thread(target=srv.serve_forever, daemon=True).start()
        d = device.Device.__new__(device.Device)
        d.base, d.pw, d.challenge = f"http://127.0.0.1:{srv.server_port}", "pw", None
        d.get("/log"); d.post("/set", key="tz", value="A,B"); d.update(b"\xe9FW")
        srv.shutdown(); srv.server_close()
        self.assertEqual([(p, ok) for p, ok, _ in seen], [("/status", False), ("/log", True), ("/set", True), ("/update", True)])
        self.assertEqual(seen[2][2], b"key=tz&value=A%2CB"); self.assertIn(b"\r\n\r\n\xe9FW\r\n--", seen[3][2])

    def test_png(self):
        self.assertTrue(device.png(bytes(64 * 64 * 3)).startswith(b"\x89PNG"))


if __name__ == "__main__":
    unittest.main()
