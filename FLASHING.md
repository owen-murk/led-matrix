# Flashing a frame from another computer

You need: the `led-<name>.bin` file, Chrome or Edge, and a USB-C **data** cable.
Nothing to install.

1. With everything unplugged, connect the panel's ribbon cable, and its power lead to the board's **5V output** (match + and -).
   USB-C then powers both. If the panel flickers or the board restarts, use a stronger 5V USB-C charger (3A).
2. Plug the board into the computer with USB-C.
3. Open https://espressif.github.io/esptool-js/ and click **Connect** under Program.
   Pick the port named "USB JTAG/serial debug unit" (or similar).
   No port, or it will not connect? Hold **BOOT**, tap **RST**, release **BOOT**, try again.
4. Set Flash Address to `0x0`, choose the `.bin` file, click **Program**. About a minute.
5. Tap **RST**. The panel shows a gray moving background, then scrolls `JOIN WIFI LED-SETUP`.
6. Delete the `.bin` from this computer: it contains this frame's password, and its Spotify login if it has one.

With Python instead: `pip install esptool`, then `esptool --chip esp32s3 write-flash 0x0 led-<name>.bin`

Flashing this file resets everything on the frame, including Wi-Fi. Later updates go over Wi-Fi and keep settings.

## Check the panel (no Wi-Fi needed)

Tap **BOOT** to step through the test screens:

| Tap | Screen | What to look for |
|---|---|---|
| 1 | White edge, colored corners | Red top left, green top right, blue bottom left, cream bottom right |
| 2-4 | Solid red, green, blue | One even color, in that order |
| 5 | Diagonal lines | Clean lines, no faint copies |
| 6 | Color bars | Smooth fades, no flicker |
| 7-9 | Playing, paused, idle | The real layouts, frozen |
| 10 | Spinning record (songs with no album art) | Turns smoothly; can you see the dark grooves? |
| 11 | Back to normal | |

Take a photo of screens 1 and 5, and short videos of screen 10 and the normal screen.

## Join Wi-Fi

On a phone, join the open network **LED-Setup**. A page opens: pick the Wi-Fi, time zone and brightness, and save.
It must be a 2.4 GHz network. To reopen this page later, hold **BOOT** for 5 seconds.
