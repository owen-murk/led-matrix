#!/usr/bin/env python3
"""Prepare an update for frames that have ota_url set. Bump `version` in platformio.ini,
run `pio run`, then:  tools/release.py OWNER/REPO
Prints the publish command; it does not publish. The repo must be public, because the
frames download without a login. Firmware contains no secrets; never release dist/*/led-*.bin."""
import hashlib, json, pathlib, re, sys
ROOT = pathlib.Path(__file__).resolve().parent.parent
if len(sys.argv) != 2: sys.exit(__doc__)
ver = re.search(r"^version = (\S+)", (ROOT / "platformio.ini").read_text(), re.M)[1]
fw = (ROOT / ".pio/build/matrix/firmware.bin").read_bytes()
if ver.encode() + b"\0" not in fw: sys.exit(f"firmware.bin is not version {ver}: run pio run first")
out = ROOT / "dist/release"; out.mkdir(parents=True, exist_ok=True)
(out / "firmware.bin").write_bytes(fw)
(out / "manifest.json").write_text(json.dumps({
    "version": ver, "url": f"https://github.com/{sys.argv[1]}/releases/download/v{ver}/firmware.bin",
    "sha256": hashlib.sha256(fw).hexdigest()}, indent=2))
print(f"gh release create v{ver} {out}/firmware.bin {out}/manifest.json -R {sys.argv[1]} -t v{ver} -n ''")
print(f"ota_url for the frames: https://github.com/{sys.argv[1]}/releases/latest/download/manifest.json")
