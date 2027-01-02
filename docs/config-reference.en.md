# Configure pix68k on Raspberry Pi

[English quick start](../README.en.md) · [Full reference in Japanese](config-reference.md)

Create `/pix68k/pix68k.cfg` on the SD card to override the defaults.
Leave the Pi firmware settings in `/config.txt` alone for these examples.
Use one `key = value` per line. A `#` starts a comment. Use plain numbers
for sizes and clock speeds, such as `ram = 8`. pix68k logs a warning and
ignores unknown keys and invalid values such as `ram = 8MB`.

## Disk images

For a two-disk game, put the images in `/pix68k/games/` and adjust the
filenames in this example. The last line keeps both original images intact.

```ini
fd0 = games/Disk1.xdf
fd1 = games/Disk2.xdf
write_back = off
```

Relative disk paths start in `/pix68k/`. A leading slash starts at the root
of the boot drive. For example, `fd0 = /games/Disk1.xdf` looks **outside**
the pix68k folder. Keep each path within 127 bytes.

| Key | How it works |
| --- | --- |
| `fd0`, `fd1` | If you omit the key, pix68k looks for `fd0.xdf`, `fd0.dim`, then `fd0.d88` (or the same names with `fd1`). Set `fd0 =` to leave drive 0 empty. |
| `hd0` | Defaults to `hd0.hdf` for SASI ID 0 (up to 48 MB). Use `.hds` here for an SxSI disk on the SASI port. |
| `sc0` … `sc6` | Attach an HDS image at the corresponding SCSI ID. |
| `cd`, `cd_id` | Attach an ISO or CUE image. ID 6 is the default. Leave that ID free or change it. |
| `write_back` | Defaults to `on`. With `off`, writes stay in memory and are lost when you swap or eject the floppy, restart pix68k or turn off the power. Large images that cannot be loaded in full become read-only. |
| `write_protect` | Use `write_protect = fd1,sc0` to make selected drives read-only to the emulated computer. |

For SCSI disks and CDs, the X68030 and 060turbo have built-in SCSI.
On a 68000, supply `/pix68k/SCSIEXROM.DAT` and set `scsi_ex = on` for the
external board. See [disks and SCSI](disks-and-scsi.md) (Japanese).

## CPU and memory

Use the row for your machine. All models also need `CGROM.DAT`.
If you change CPU, remove any previous `clock` line to use the new default.

| Machine | CPU setting | Clock in MHz | Boot ROM in `/pix68k/` |
| --- | --- | --- | --- |
| X68000 (default) | `cpu = 68000` | 10, 16 (default) or 24 | `IPLROM.DAT` |
| X68030 | `cpu = 68030` | 25 | `IPLROM30.DAT` |
| 060turbo | `cpu = 68060` | 25–196 (default 50) | `IPLROM060.DAT` if available, otherwise pix68k adapts `IPLROM30.DAT` |

Set `ram` to 1–12 MB of main memory (default 4). For example, to run
an X68030 with 8 MB of main memory and 16 MB of high memory, use

```ini
cpu = 68030
ram = 8
high_mem = 16
```

On the 060turbo, `local_mem` sets local memory in MB (0–256, default 128).
Pi 2 supports only the 68000 and cannot use the optional FPU board.

## Keyboard, display and sound

| Setting | Effect |
| --- | --- |
| `keyboard = auto` | Detect the keyboard. Override with `usb`, `pi400us`, `pi400jp` or `zuiki`. |
| `cursor_numpad = on` | Map up, down, left and right to keypad 8, 2, 4 and 6. Default: `off`. |
| `video_scale = aspect` | Keep a 4:3 picture. Pi 2 defaults to `integer` for whole-number scaling. Use `off` for original size or `full` to fill the screen. |
| `video_filter = scanline,curve,mask` | Combine CRT effects or choose a subset. Use `none` to disable them. Default: `none`. Pi 2 and Pi 3 cannot use `curve`. They also cannot combine `mask` with `video_scale = full`. |
| `osd = off` | Hide the frame rate, speed, temperature and network address overlay. Default: `on`. |
| `usb_audio = on` | Use a connected USB DAC on Pi 4, 400 or 5. Default: `off`. |

The volume keys on a keyboard change the volume of the sound output (0 to
-50 dB, then mute), not the Master volume in the mixer. For a USB audio
device, pix68k moves the volume of the device itself. The volume of each
output is kept in `/pix68k/volume.txt`, separate from `pix68k.cfg` and the
boot profiles. Delete that file to go back to the default (0 dB). If pix68k
cannot read the file at startup, it uses the default volumes and does not
write the file until it can read it again.

## Expansion boards and MIDI

- `fpu030 = off` removes the X68030's built-in 68882. The separate
  `fpu_board = on` option adds an expansion board.
- `mercury = on` enables the Mercury Unit. Put YMF288 rhythm WAV files
  in `/pix68k/` or set `mercury_rhythm` to their directory.
- `neptune = on` adds a Neptune-X network board to the emulated X68000.
  The Pi's own network services use the separate `net` setting. By default,
  Neptune-X takes over the Pi's Ethernet port, so the HTTP API and syslog do not
  run even with `net = on`.

For experimental CZ-6BM1 MIDI playback, copy your own SoundFont to
`/pix68k/piano.sf2` and add these lines. Select MIDI output in the game
or application as well.

```ini
midi = on
midi_out = sf2
midi_sf2 = piano.sf2
```

For an external USB MIDI device on Pi 4 or 5, replace the last two lines
with `midi_out = usb`. See [MIDI](midi.md) and [expansion boards](expansion.md)
for more options (Japanese).

## Networking and Wi-Fi

Networking is off by default. Use it only on a trusted LAN, because HTTP and
syslog are unencrypted. With `net = on` alone, any device on the LAN can
download your files, including ROMs and disk images. Set a token to protect
them, and use `net_allow` to limit which devices can connect.

```ini
net = on
net_token = REPLACE_WITH_YOUR_OWN_TOKEN
net_allow = 192.168.1.10
```

Replace the placeholder with a long random string, and set `net_allow` to the
IP address of your trusted computer. Separate multiple addresses with commas.
Anyone at an allowed address can view logs and screenshots without the token.
If you omit `net_allow`, that means every device on the network. See the
[network API](network-api.md) (Japanese) for details.

These settings are all you need for Ethernet. For experimental Wi-Fi on Pi 3, 4, 400 or 5,
follow these steps before booting.

1. Copy the matching Wi-Fi firmware files to `/pix68k/wifi/`. The release
   ZIP omits them. You can obtain them by running `make` in Circle's
   [`addon/wlan/firmware`](https://github.com/rsta2/circle/tree/master/addon/wlan/firmware)
   directory on a computer with `make`, `wget` and an internet connection.

   | Pi | Firmware files |
   | --- | --- |
   | 3B | `brcmfmac43430-sdio.*` |
   | 3B+, 4, 5, CM5 | `brcmfmac43455-sdio.*` |
   | 400 | `brcmfmac43456-sdio.*` |

2. Add the following to `pix68k.cfg`. Replace the token and address
   as described above. Without a token, pix68k stays on Ethernet.

   ```ini
   net = on
   net_token = REPLACE_WITH_YOUR_OWN_TOKEN
   net_allow = 192.168.1.10
   wifi = on
   ```

3. Create `/pix68k/wifi.cfg` with a `country=` line for your location
   (for example, `country=US` in the United States). If pix68k creates
   this file itself, it defaults to `country=JP`.
4. Unplug any Ethernet cable, boot the Pi and open **System → Wi-Fi → Find networks** in the settings
   menu. Choose your network and enter its password. Check the Wi-Fi page
   for the connected network name and IP address. If the page says that pix68k is
   using the Ethernet, choose **Restart** to try Wi-Fi again.

pix68k connects to WPA2-PSK and open networks. It cannot join networks that
accept only WPA3, require Protected Management Frames (PMF), or use WEP or
802.1X. Only WPA2-PSK has been tested on hardware, and Wi-Fi on
the Pi 3B and 3B+ has not been tested.

Keep both configuration files private. The Wi-Fi password goes in
`wifi.cfg` and the API token goes in `pix68k.cfg`.
