#!/usr/bin/env python3
"""One-page setup sheet with the frame's sign-in QR code: .venv/bin/python tools/setup_pdf.py NAME
Needs segno and Google Chrome. The QR code is that frame's private link, so each frame gets its own sheet."""
import pathlib, subprocess, sys, tempfile
import segno
from renew import Renew

CHROME = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"
PAGE = """<!doctype html><meta charset="utf-8"><title>Setup</title><style>
@page{size:letter;margin:0.7in 0.9in}
body{font:16pt/1.45 Helvetica,Arial,sans-serif;color:#000;margin:0}
h1{font-size:28pt;margin:0 0 14pt} h2{font-size:18pt;margin:18pt 0 4pt} p{margin:0 0 6pt}
svg{display:block;margin:12pt 0;width:2in;height:2in} .n{margin-top:18pt;padding-top:12pt;border-top:1pt solid #999;font-size:13pt}
</style><h1>Setup</h1>
<h2>1. Plug it in</h2><p>Wait for it to say JOIN WIFI.</p>
<h2>2. Connect it to Wi-Fi</h2>
<p>On your phone, open Wi-Fi settings and join <b>LED-Setup</b>.</p>
<p>A page will pop up. Tap <b>Configure WiFi</b>, pick your home Wi-Fi, type the password, choose your time zone, and save.</p>
<h2>3. Sign in to Spotify</h2><p>Switch your phone back to your normal Wi-Fi, then scan this:</p>%s
<p>Play a song. The album cover should show up in a minute or two.</p>
<div class="n"><p><b>Red dot in the corner?</b> Scan the code and sign in again. You'll need to do this about every 6 months.</p>
<p><b>Page didn't pop up?</b> While on LED-Setup, go to 192.168.4.1 in your browser.</p>
<p><b>Taking it somewhere new?</b> Plug it in there and do step 2 again. Pick the new time zone too.</p></div>"""

r = Renew()
name = sys.argv[1] if len(sys.argv) == 2 else sys.exit(__doc__)
out = r.dist / name / "setup.pdf"
with tempfile.TemporaryDirectory() as d:
    html = pathlib.Path(d, "s.html")
    html.write_text(PAGE % segno.make(r.link(name), error="m").svg_inline(border=0, omitsize=True))
    try:
        subprocess.run([CHROME, "--headless=new", "--disable-gpu", f"--user-data-dir={d}/c", "--no-pdf-header-footer",
                        f"--print-to-pdf={out}", html.as_uri()], capture_output=True, timeout=30)
    except subprocess.TimeoutExpired:
        pass
print(out if out.exists() else "Chrome did not make the PDF.")
