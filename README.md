# Spotify LED matrix

Firmware for a 64x64 HUB75 panel on a Waveshare ESP32-S3-RGB-Matrix board.
Visual source of truth: `tools/sim/spotify_matrix.py`.

## Everyday commands

```sh
.venv-pio/bin/pio run                                        # build
test/run.sh                                                  # laptop tests
.venv-pio/bin/python tools/provision.py bench --no-spotify   # one-file image for a bare unit
.venv-pio/bin/python tools/provision.py mom --tz eastern     # same, with a Spotify sign-in
tools/device.py mom --host led-a1b2c3.local status           # first time: tell it the address
tools/device.py mom logs | screenshot | update               # then: just the name
.venv/bin/python tools/device.py mom verify                  # frame vs simulator, pixel by pixel
```

Images land in `dist/<name>/`; flash them with [FLASHING.md](FLASHING.md). `dist/` holds passwords and tokens and is git-ignored.

## No SSH

The ESP32 has no operating system to log in to. `tools/device.py` talks to a password-protected
web console on the frame instead. It only works on the same network as the frame, over plain HTTP, so do not
forward it through a router. Frames in other homes are updated through releases.

## Releases (frames far away)

Bump `version` in `platformio.ini`, build, commit and push, run `tools/release.py owen-murk/led-matrix`, and run the command it prints.
`provision.py` points frames here by default (`ota_url`). They check at boot and daily, verify the SHA-256, and install. A new build must draw frames
and get online within 60 seconds or the old one comes back. A build that fails 3 times is skipped.

## Spotify limits

- A sign-in lasts **180 days** and refreshing does not extend it. `device.py NAME status` shows the days left.
  Afterwards the frame shows the idle clock with a red dot, until they renew with their link (below).
- The app owner needs Premium. Add each recipient under User Management in the Spotify dashboard (5 at most).
- Request quota is shared by all frames on the owner's account.

## Renewing Spotify by text message

`renew/` is a small Cloudflare Worker. You text someone their link, they sign in, and the frame collects the new
login: within about a minute if it has a red dot, otherwise within 6 hours. The login is stored encrypted and deleted
once the frame confirms it. The frame also gets the client ID and secret, so it can be gifted with no sign-in at all.

```sh
cd renew && npx cf auth login                # once, with the personal Cloudflare account
tools/renew.py deploy                        # asks for the Spotify client ID and secret; prints a redirect URI
                                             # to add in the Spotify dashboard. Run again after rotating the secret.
tools/renew.py add mom                       # prints mom's link; do this before provision.py
.venv-pio/bin/python tools/provision.py mom --no-spotify --tz eastern
tools/renew.py status                        # days left for everyone
.venv/bin/python tools/setup_pdf.py mom      # printable setup sheet with their QR code
```

A link keeps working for later renewals. Anyone holding it could connect their own Spotify to that frame, but cannot
see anything; `tools/renew.py newlink mom` replaces it. `dist/renew.json` holds the admin key: keep it.
A rotated client secret reaches a frame only with its next sign-in.

## Board notes

- Pins are from Waveshare's demos. Flash and PSRAM are both octal (`opi_opi`), read from
  the board itself; Espressif's board definition says quad flash and is wrong for this unit.
- `backup-factory/` holds the demo the board shipped with; write it back at `0x0` to restore it.
- Wrong colors, ghosting or garbage: try `device.py NAME set panel_driver SHIFTREG` (also `FM6124`, `ICN2038S`,
  `MBI5124`, `DP3246`) or `set panel_clkph 1`, then `reboot`.
- Whites and grays turning orange means the 5V supply is sagging (blue and green LEDs fade first). Use a stronger
  charger or lower `panel_bright`.
- `panel_bright` (0-255, default 160) dims the whole panel; `brightness` (0-1) only the plasma.
- JPEGDEC 1.8.5 swaps red and blue on full-size 4:2:0 images, so `art.cpp` always decodes at reduced scale.
