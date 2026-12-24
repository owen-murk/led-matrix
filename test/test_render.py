"""Compare the firmware's drawing code with the Python simulator, pixel by pixel.
Run: .venv/bin/python test/test_render.py     (needs `pio pkg install` once)"""
import ctypes as C, io, pathlib, subprocess, sys, time, types, unittest
import numpy as np
from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tools/sim"))
import spotify_matrix as sim

LIB = ROOT / "build/libcore.dylib"
DEPS = ROOT / ".pio/libdeps/matrix"
LIB.parent.mkdir(exist_ok=True)
subprocess.run(["clang++", "-std=c++17", "-O2", "-w", "-shared", "-fPIC", "-o", LIB,
                "-I", ROOT / "test/host", "-I", DEPS / "Adafruit GFX Library/src", "-I", DEPS / "JPEGDEC/src",
                ROOT / "src/draw.cpp", ROOT / "src/palette.cpp", ROOT / "src/art.cpp",
                ROOT / "test/host/api.cpp", DEPS / "JPEGDEC/src/JPEGDEC.cpp"], check=True)
lib = C.CDLL(str(LIB))
lib.t_frame.argtypes = [C.c_void_p, C.c_int, C.c_int, C.c_int, C.c_int, C.c_void_p, C.c_void_p, C.c_int,
                        C.c_double, C.c_float, C.c_double]
lib.t_scroll.argtypes = [C.c_void_p, C.c_char_p, C.c_double]
lib.t_vinyl.argtypes = [C.c_void_p, C.c_int, C.c_float, C.c_double]
lib.t_updating.argtypes = [C.c_void_p, C.c_float]


def ptr(a): return a.ctypes.data_as(C.c_void_p)


def demo_art():
    a = np.zeros((32, 32, 3), np.uint8); lib.t_demo(ptr(a)); return a


def cover(seed, size=64):
    r = np.random.default_rng(seed)
    im = Image.fromarray(r.integers(0, 256, (5, 5, 3), dtype=np.uint8)).resize((size, size), Image.BICUBIC)
    return im


def fw(t, art, pal, *, idle=0, playing=1, hour=12, minute=45, frac=0.0, bright=0.7):
    b = np.zeros((64, 64, 3), np.uint8)
    p = np.ascontiguousarray(pal, np.float32)
    lib.t_frame(ptr(b), idle, playing, hour, minute, ptr(art), ptr(p), len(p), frac, bright, t)
    return b


def reference(t, art, pal, *, idle=0, playing=1, hour=12, minute=45, prog=0, bright=0.7):
    st = sim.State()
    st.art, st.palette, st.progress_ms, st.duration_ms = art.astype(float), pal, prog, 1000
    st.playing = bool(playing) and not idle
    now = 1000.0
    st.fetched_at = now
    st.last_playing_at = None if idle else now
    real = sim.time
    sim.time = types.SimpleNamespace(monotonic=lambda: now, localtime=lambda: time.struct_time(
        (2026, 1, 1, hour, minute, 0, 0, 1, 0)))
    try: return sim.build_frame(st, t, bright)
    finally: sim.time = real


class Render(unittest.TestCase):
    def check(self, a, b):
        d = np.abs(a.astype(int) - b.astype(int))
        self.assertLessEqual(d.max(), 1)              # float vs double rounding only
        self.assertGreater((d == 0).mean(), 0.995)

    def test_frames_match_simulator(self):
        art = demo_art()
        pal = sim.kmeans_palette(art.astype(float))
        for t in (0, 0.5, 12.34, 61.7, 3600.1, 86400.3, 2_592_000.9):   # up to 30 days of uptime
            for hour, minute in ((1, 8), (12, 45), (0, 0), (23, 59), (13, 11)):
                self.check(fw(t, art, pal, idle=1, hour=hour, minute=minute),
                           reference(t, art, pal, idle=1, hour=hour, minute=minute))
                for playing in (0, 1):
                    self.check(fw(t, art, pal, playing=playing, hour=hour, minute=minute, frac=.5),
                               reference(t, art, pal, playing=playing, hour=hour, minute=minute, prog=500))

    def test_every_clock_and_bar_position(self):
        art, pal = demo_art(), sim.DEFAULT_PAL
        for m in range(0, 1440, 7):
            h, mi = divmod(m, 60); p = m * 1000 // 1440
            self.check(fw(3, art, pal, hour=h, minute=mi, frac=p / 1000), reference(3, art, pal, hour=h, minute=mi, prog=p))

    def test_missing_art_shows_record(self):
        seen = set()
        for playing in (0, 1):
            for spin in (0, .06, .1, .3, .37, .55, .8, .99):
                b = np.zeros((64, 64, 3), np.uint8); lib.t_vinyl(ptr(b), playing, spin, 12.34)
                art = sim.vinyl(spin)
                self.check(b, reference(12.34, art, sim.DEFAULT_PAL, playing=playing, prog=400))
                seen.add(b[18:50, 16:48].tobytes())
        self.assertEqual(len(seen), 8)                 # turning is visible; pausing does not change the record

    def test_palette(self):
        for s in range(40):
            art = np.asarray(cover(s, 32))
            out = np.zeros((5, 3), np.float32); lib.t_palette(ptr(art.copy()), ptr(out))
            np.testing.assert_allclose(out, sim.kmeans_palette(art.astype(float)), atol=0.05)
        for flat in (0, 255):                          # solid covers must not crash
            art = np.full((32, 32, 3), flat, np.uint8)
            out = np.zeros((5, 3), np.float32); lib.t_palette(ptr(art), ptr(out))
            np.testing.assert_allclose(out, sim.kmeans_palette(art.astype(float)), atol=0.05)

    def decode(self, im, **kw):
        f = io.BytesIO(); im.save(f, "JPEG", quality=92, **kw)
        raw = np.frombuffer(f.getvalue(), np.uint8).copy(); out = np.zeros((32, 32, 3), np.uint8)
        return lib.t_art(ptr(raw), len(raw), ptr(out)), out

    def test_art_decode(self):
        for size in (64, 300, 640):
            for sub in (0, 2):                         # 4:4:4 and 4:2:0
                im = cover(size, size); ok, out = self.decode(im, subsampling=sub)
                self.assertTrue(ok)
                want = np.asarray(im.resize((32, 32), Image.BOX), int)
                err = np.abs(out.astype(int) - want).mean()
                self.assertLess(err, 5, f"size {size} subsampling {sub}")

    def test_progressive_art(self):
        im = cover(3, 640); ok, out = self.decode(im, progressive=True)
        self.assertTrue(ok)
        self.assertLess(np.abs(out.astype(int) - np.asarray(im.resize((32, 32), Image.BOX), int)).mean(), 8)

    def test_bad_art_fails_cleanly(self):
        for raw in (b"", b"not a jpeg", b"\xff\xd8\xff\xe0" + b"\0" * 50):
            a = np.frombuffer(raw + b"\0", np.uint8).copy(); out = np.zeros((32, 32, 3), np.uint8)
            self.assertFalse(lib.t_art(ptr(a), len(raw), ptr(out)))

    def test_no_clock_before_time_sync(self):
        b = fw(5, demo_art(), sim.DEFAULT_PAL, idle=1, hour=-1)
        self.assertLess(b.max(), 91)                   # gray plasma only, no cream pixels

    def test_patterns_and_preview(self):
        b = np.zeros((64, 64, 3), np.uint8); shots = []
        art = demo_art(); pal = sim.kmeans_palette(art.astype(float))
        shots += [fw(12.34, art, pal, frac=.4), fw(12.34, art, pal, playing=0, frac=.4), fw(12.34, art, pal, idle=1)]
        lib.t_scroll(ptr(b), b"JOIN WIFI LED-SETUP", 4.0); shots.append(b.copy())
        lib.t_updating(ptr(b), .6); shots.append(b.copy())
        lib.t_vinyl(ptr(b), 1, .1, 12.34); shots.append(b.copy())
        n = 0
        while lib.t_pattern(ptr(b), n): shots.append(b.copy()); n += 1
        self.assertEqual(n, 6)
        sheet = np.full((64 * 2 + 6, 70 * 6, 3), 60, np.uint8)
        for i, s in enumerate(shots):
            y, x = divmod(i, 6); sheet[y * 70:y * 70 + 64, x * 70:x * 70 + 64] = s
        Image.fromarray(sheet).resize((70 * 6 * 4, 134 * 4), Image.NEAREST).save(ROOT / "build/preview.png")


if __name__ == "__main__":
    unittest.main()
