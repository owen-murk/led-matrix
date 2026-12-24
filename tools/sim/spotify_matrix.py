#!/usr/bin/env python3
"""
64x64 LED matrix: centered 32x32 Spotify album art + progress bar in a black box, palette plasma around it.

Desktop:  python spotify_matrix.py              -> pygame LED simulator window
Pi:       sudo -E python spotify_matrix.py --matrix   -> real HUB75 panel (hzeller rgbmatrix)

Logs API latency (p50/p95/max every 20 polls) and track-change detection lag.

Setup:
  pip install spotipy numpy pillow pygame
  export SPOTIPY_CLIENT_ID=...  SPOTIPY_CLIENT_SECRET=...
  Spotify app redirect URI must be exactly: http://127.0.0.1:8888/callback
"""
import argparse
import io
import statistics
import threading
import time
import urllib.request

import numpy as np
from PIL import Image
import spotipy
from spotipy.oauth2 import SpotifyOAuth

W, H = 64, 64
ART = 32                         # art size
B = 1                            # black border / gap
CLK_H = 5                        # clock strip height (3x5 font)
BAR_H = 1                        # progress bar height
BOX_W = ART + 2 * B              # black box: border, clock, gap, art, gap, bar, border
BOX_H = B + CLK_H + B + ART + B + BAR_H + B   # 42
BOX_X = (W - BOX_W) // 2         # 15
BOX_Y = (H - BOX_H) // 2         # 11
CLK_Y = BOX_Y + B                             # 12
ART_X, ART_Y = BOX_X + B, CLK_Y + CLK_H + B   # 16, 18
BAR_Y = ART_Y + ART + B                       # 51
BAR_X0, BAR_X1 = ART_X, ART_X + ART           # bar spans art width
IDLE_AFTER_S = 300               # paused this long -> idle screen
IDLE_CLOCK_SCALE = 2             # idle clock = 5x7 font at 2x (14px tall); 1 = 7px
IDLE_PAD = 1                     # black padding around idle clock
CLOCK_COLOR = [255, 230, 140]          # matches progress bar
GRAY_PAL = np.array([[0, 0, 0], [18, 18, 20], [45, 45, 50], [85, 85, 90]], float)

# Glyphs: (width, rows as bitmasks). Strip = wide rounded 4x5, idle = classic 5x7.
FONT_STRIP = {'0': (4, [6, 9, 9, 9, 6]), '1': (4, [2, 6, 2, 2, 7]), '2': (4, [14, 1, 6, 8, 15]),
              '3': (4, [14, 1, 6, 1, 14]), '4': (4, [9, 9, 15, 1, 1]), '5': (4, [15, 8, 14, 1, 14]),
              '6': (4, [6, 8, 14, 9, 6]), '7': (4, [15, 1, 2, 4, 4]), '8': (4, [6, 9, 6, 9, 6]),
              '9': (4, [6, 9, 7, 1, 6]), ':': (1, [0, 1, 0, 1, 0])}
FONT_IDLE = {'0': (5, [14, 17, 19, 21, 25, 17, 14]), '1': (5, [4, 12, 4, 4, 4, 4, 14]),
             '2': (5, [14, 17, 1, 2, 4, 8, 31]), '3': (5, [31, 2, 4, 2, 1, 17, 14]),
             '4': (5, [2, 6, 10, 18, 31, 2, 2]), '5': (5, [31, 16, 30, 1, 1, 17, 14]),
             '6': (5, [6, 8, 16, 30, 17, 17, 14]), '7': (5, [31, 1, 2, 4, 8, 8, 8]),
             '8': (5, [14, 17, 17, 14, 17, 17, 14]), '9': (5, [14, 17, 17, 15, 1, 2, 12]),
             ':': (1, [0, 0, 1, 0, 1, 0, 0])}
REDIRECT = "http://127.0.0.1:8888/callback"
SCOPE = "user-read-currently-playing user-read-playback-state"
DEFAULT_PAL = np.array([[40, 20, 90], [230, 80, 120], [255, 160, 60], [255, 230, 140]], float)


class State:
    def __init__(self):
        self.lock = threading.Lock()
        self.track_id = None
        self.art = None          # (30,30,3) float
        self.palette = DEFAULT_PAL
        self.spin = 0.0          # record position (turns), advances while playing
        self.spin_t = None
        self.progress_ms = 0
        self.duration_ms = 1
        self.playing = False
        self.fetched_at = time.monotonic()
        self.last_playing_at = None   # monotonic time music was last seen playing


# ---------- image + palette ----------

def load_art(url):
    t = time.perf_counter()
    data = urllib.request.urlopen(url, timeout=5).read()
    img = Image.open(io.BytesIO(data)).convert("RGB").resize((ART, ART), Image.LANCZOS)
    return np.asarray(img, float), (time.perf_counter() - t) * 1000


def kmeans_palette(img, k=5, iters=12):
    px = img.reshape(-1, 3)
    c = px[np.random.default_rng(0).choice(len(px), k, replace=False)].copy()
    for _ in range(iters):
        lab = ((px[:, None, :] - c[None]) ** 2).sum(-1).argmin(1)
        for j in range(k):
            m = px[lab == j]
            if len(m):
                c[j] = m.mean(0)
    # dark colors crush to black on HUB75 panels; lift them
    mx = c.max(1, keepdims=True).clip(1)
    c = np.where(mx < 80, c * (80 / mx), c)
    lum = c @ np.array([0.299, 0.587, 0.114])
    return c[np.argsort(lum)]


def pick_image(item):
    imgs = (item.get("album") or {}).get("images") or item.get("images") or []
    if not imgs:
        return None
    imgs = sorted(imgs, key=lambda i: i.get("width") or 9999)
    for i in imgs:
        if (i.get("width") or 0) >= ART:
            return i["url"]
    return imgs[-1]["url"]


# ---------- Spotify poller ----------

def poller(sp, st, interval):
    lat = []
    while True:
        t = time.perf_counter()
        try:
            cur = sp.current_user_playing_track()
        except spotipy.SpotifyException as e:
            if e.http_status == 429:
                wait = int((e.headers or {}).get("Retry-After", 5))
                print(f"[429] rate limited, backing off {wait}s")
                time.sleep(wait)
                continue
            print(f"[api error] {e.http_status} {e.msg}")
            time.sleep(interval)
            continue
        except Exception as e:
            print(f"[error] {e}")
            time.sleep(interval)
            continue

        ms = (time.perf_counter() - t) * 1000
        lat.append(ms)
        if len(lat) % 20 == 0:
            w = lat[-100:]
            p95 = sorted(w)[int(len(w) * 0.95) - 1]
            print(f"[latency] last {len(w)}: p50 {statistics.median(w):.0f}ms  p95 {p95:.0f}ms  max {max(w):.0f}ms")

        item = cur.get("item") if cur else None
        now = time.monotonic()
        if not item:
            with st.lock:
                st.playing = False
            time.sleep(interval)
            continue

        if item["id"] != st.track_id:
            artist = ", ".join(a["name"] for a in item.get("artists", [])) or item.get("show", {}).get("name", "")
            url = pick_image(item)
            art, pal, art_ms = None, DEFAULT_PAL, 0
            if url:
                try:
                    art, art_ms = load_art(url)
                    pal = kmeans_palette(art)
                except Exception as e:
                    print(f"[art error] {e}")
            print(f"[track] {artist} - {item['name']} | detected {cur['progress_ms']/1000:.1f}s into track "
                  f"| api {ms:.0f}ms | art {art_ms:.0f}ms")
            with st.lock:
                st.track_id, st.art, st.palette = item["id"], art, pal

        with st.lock:
            st.progress_ms = cur.get("progress_ms") or 0
            st.duration_ms = item.get("duration_ms") or 1
            st.playing = bool(cur.get("is_playing"))
            st.fetched_at = now
            if st.playing:
                st.last_playing_at = now
        time.sleep(max(0, interval - (time.perf_counter() - t)))


# ---------- rendering ----------

SPIN_S = 4                       # seconds per turn of the record


def vinyl(spin, n=4):
    """Shown when a song has no album art: only the label turns, the reflection stays still."""
    g = (np.arange(ART * n) + 0.5) / n - ART / 2
    x, y = np.meshgrid(g, g)
    r = np.hypot(x, y)
    a = np.zeros(x.shape + (3,))
    a[r <= 15.8] = [34, 32, 42]
    a[(r <= 15.8) & (r % 3 < 1)] = [62, 58, 74]
    a[(np.abs(x + y) * 0.70710678 < 0.22 * r)] *= 1.6
    lab, ang = r <= 6, spin * 2 * np.pi
    a[lab] = DEFAULT_PAL[1]
    a[lab & (y * np.cos(ang) - x * np.sin(ang) > 0)] = DEFAULT_PAL[2]
    a[r < 1] = 0
    return a.reshape(ART, n, ART, n, 3).mean((1, 3)) + 0.01

YS, XS = np.mgrid[0:H, 0:W]


def text_width(txt, font, k=1):
    return sum((font[c][0] + 1) * k for c in txt) - k


def draw_text(buf, txt, x, y, col, font, k=1):
    for c in txt:
        w, rows = font[c]
        for r, bits in enumerate(rows):
            for cc in range(w):
                if bits >> (w - 1 - cc) & 1:
                    buf[y + r * k:y + (r + 1) * k, x + cc * k:x + (cc + 1) * k] = col
        x += (w + 1) * k


def clock_str():
    lt = time.localtime()
    return f"{lt.tm_hour % 12 or 12}:{lt.tm_min:02d}"


def plasma(pal, t):
    s = np.sin(XS * 0.16 + t) + np.sin(YS * 0.28 - t * 0.7) + np.sin((XS + YS) * 0.11 + t * 0.5)
    v = ((s + 3) / 6 * 0.9 + t * 0.03) % 1.0
    v = np.abs((v * 2) % 2 - 1)                      # ping-pong: no seam at palette wrap
    n = len(pal) - 1
    f = v * n
    i = np.floor(f).astype(int).clip(0, n - 1)
    fr = (f - i)[..., None]
    return pal[i] * (1 - fr) + pal[i + 1] * fr


def build_frame(st, t, bright):
    with st.lock:
        art, pal, prog, dur, playing, fa, lp = (st.art, st.palette, st.progress_ms, st.duration_ms,
                                                st.playing, st.fetched_at, st.last_playing_at)
    now = time.monotonic()
    clk = clock_str()
    idle = not playing and (lp is None or now - lp > IDLE_AFTER_S)
    if playing and st.spin_t is not None:
        st.spin = (st.spin + (t - st.spin_t) / SPIN_S) % 1
    st.spin_t = t

    if idle:                                         # startup / paused 5+ min: gray plasma + big clock
        buf = plasma(GRAY_PAL, t * 0.5)
        k = IDLE_CLOCK_SCALE
        tw, th = text_width(clk, FONT_IDLE, k), len(FONT_IDLE['0'][1]) * k
        x, y = (W - tw) // 2, (H - th) // 2
        buf[y - IDLE_PAD:y + th + IDLE_PAD, x - IDLE_PAD:x + tw + IDLE_PAD] = 0
        draw_text(buf, clk, x, y, CLOCK_COLOR, FONT_IDLE, k)
        return buf.clip(0, 255).astype(np.uint8)

    buf = plasma(pal, t) * (bright if playing else bright * 0.35)
    buf[BOX_Y:BOX_Y + BOX_H, BOX_X:BOX_X + BOX_W] = 0   # black box: clock + art + bar
    draw_text(buf, clk, ART_X + (ART - text_width(clk, FONT_STRIP)) // 2, CLK_Y, CLOCK_COLOR, FONT_STRIP)
    buf[ART_Y:ART_Y + ART, ART_X:ART_X + ART] = vinyl(st.spin) if art is None else art

    p = prog + ((now - fa) * 1000 if playing else 0)
    frac = min(p / dur, 1.0)
    n_bar = BAR_X1 - BAR_X0
    buf[BAR_Y:BAR_Y + BAR_H, BAR_X0:BAR_X1] = [45, 30, 55]
    buf[BAR_Y:BAR_Y + BAR_H, BAR_X0:BAR_X0 + int(n_bar * frac)] = [255, 230, 140]
    return buf.clip(0, 255).astype(np.uint8)


def run_sim(st, args):
    import pygame
    S = args.scale
    pygame.init()
    screen = pygame.display.set_mode((W * S, H * S))
    pygame.display.set_caption("64x64 LED sim")
    clock = pygame.time.Clock()
    r = int(S * 0.42)
    t0 = time.monotonic()
    while True:
        for e in pygame.event.get():
            if e.type == pygame.QUIT or (e.type == pygame.KEYDOWN and e.key == pygame.K_ESCAPE):
                return
        buf = build_frame(st, time.monotonic() - t0, args.brightness)
        screen.fill((5, 5, 5))
        for y in range(H):
            for x in range(W):
                c = buf[y, x]
                col = (22, 22, 22) if not c.any() else tuple(int(q) for q in c)
                pygame.draw.circle(screen, col, (x * S + S // 2, y * S + S // 2), r)
        pygame.display.flip()
        clock.tick(args.fps)


def run_matrix(st, args):
    from rgbmatrix import RGBMatrix, RGBMatrixOptions
    o = RGBMatrixOptions()
    o.rows, o.cols = H, W
    o.hardware_mapping = args.mapping
    o.gpio_slowdown = args.slowdown
    o.brightness = 100
    m = RGBMatrix(options=o)
    canvas = m.CreateFrameCanvas()
    t0 = time.monotonic()
    while True:
        canvas.SetImage(Image.fromarray(build_frame(st, time.monotonic() - t0, args.brightness)))
        canvas = m.SwapOnVSync(canvas)
        time.sleep(1 / args.fps)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--poll", type=float, default=1.0, help="seconds between API polls")
    ap.add_argument("--brightness", type=float, default=0.7, help="plasma brightness 0-1")
    ap.add_argument("--fps", type=int, default=60)
    ap.add_argument("--scale", type=int, default=12, help="sim pixel size")
    ap.add_argument("--matrix", action="store_true", help="drive real panel")
    ap.add_argument("--mapping", default="adafruit-hat-pwm")
    ap.add_argument("--slowdown", type=int, default=4, help="gpio_slowdown (Pi 4: 3-4)")
    args = ap.parse_args()

    sp = spotipy.Spotify(
        auth_manager=SpotifyOAuth(redirect_uri=REDIRECT, scope=SCOPE, open_browser=True),
        requests_timeout=5, retries=0, status_retries=0,
    )
    st = State()
    threading.Thread(target=poller, args=(sp, st, args.poll), daemon=True).start()
    (run_matrix if args.matrix else run_sim)(st, args)


if __name__ == "__main__":
    main()
