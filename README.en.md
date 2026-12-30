<h1>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/logo/wordmark-dark.svg">
    <img src="assets/logo/wordmark.svg" alt="pix68k" height="80">
  </picture>
</h1>

[日本語](README.md) · [Configuration guide](docs/config-reference.en.md) · [Downloads](https://github.com/j3tm0t0/pix68k/releases)

pix68k emulates the Sharp X68000 on a Raspberry Pi. It boots directly from
an SD card using [Circle](https://github.com/rsta2/circle). pix68k runs from its
own SD card, so your Raspberry Pi OS card is not modified.

## Boot your first floppy

For a standard X68000 at 16 MHz, you only need the release files, two ROMs
and a bootable floppy image. You can skip the configuration file.

1. Download `pix68k-<version>.zip` from [Releases](https://github.com/j3tm0t0/pix68k/releases).
   Choose the packaged build under **Assets**. The source archives require a build.
2. Use a spare SD card with an MBR partition table and a FAT32
   (not exFAT) first partition.
   Back up anything you need before formatting. Extract the ZIP and copy **all**
   its contents to the card. Check that `config.txt` is at the root of the card.
   The firmware selects the right kernel for your Pi.
3. Add your own files to the `pix68k` folder on the card. The release contains
   no ROMs or disk images. Use a **copy** of your floppy image because pix68k
   saves disk writes back to the image by default.

   | File on the card | What to supply |
   | --- | --- |
   | `/pix68k/IPLROM.DAT` | X68000 boot ROM (128 KB) |
   | `/pix68k/CGROM.DAT` | Character ROM (768 KB) |
   | `/pix68k/fd0.xdf` | A bootable XDF floppy image, such as a Human68k system disk |

   For a DIM or D88 image, use `fd0.dim` or `fd0.d88` and keep the original format.
   To keep the original filename too, [set the drive path](docs/config-reference.en.md#disk-images).
4. Eject the card from your computer, insert it into the Pi, connect an HDMI
   display and a USB keyboard, then power on. The X68000 should boot from
   drive **FD0**. Audio goes to HDMI by default.

## Change disks and settings

Press **Left Windows + M** (Left Command + M on a Mac keyboard) or **Scroll Lock**.
On a Pi 400, press **Raspberry + M**. Use ↑/↓ to move, ←/→ to change a value,
Enter to select and Esc to go back.

- **Swap a floppy** by selecting **FD0** or **FD1** and choosing an image.
  The change takes effect immediately. Select **[Eject]** to empty the drive.
- **Boot the new disk** with **Reset**. If a running program asks for the next
  disk, swap it and close the menu to continue without resetting.
- **Save settings** remembers your choices for the next boot. For settings
  marked with an asterisk, **Restart** saves the settings and restarts pix68k.
- **Shift + Scroll Lock** opens the mixer while audio continues to play.

**Before turning off the power**, wait at least five seconds after the last disk write.
pix68k writes changes to the SD card once disk writes have stopped for about two
seconds. Opening the settings menu writes them without that wait.

## If startup stalls

| What you see | What to check |
| --- | --- |
| Color bars | For the default 68000, check the name, location and size of `IPLROM.DAT`. |
| Graphics but no text | Check `CGROM.DAT` against the table above. |
| A prompt to insert a disk | Open **FD0**, select a bootable image and choose **Reset**. An empty `fd0=` line disables automatic detection. |
| The arrow keys do nothing in a game | Try the numeric keypad or set `cursor_numpad=on` to send keypad directions. |

If you [report a problem](https://github.com/j3tm0t0/pix68k/issues), include
the release version, Pi model, emulated CPU, disk format and steps to reproduce it.
Remove passwords and tokens from any settings or logs you share.

## Hardware and other builds

- **Pi 2 Model B** runs 68000 models only. The BCM2836 revision has been tested.
- **Pi 3 Model B+, Pi 4 Model B and Pi 5** have been tested on hardware.
  The Pi 3 Model B uses the same kernel as the B+ but has not been tested
  on hardware.
- **Pi 400** uses the Pi 4 kernel. Boot, HDMI and Ethernet have been tested.
  Non-Japanese keyboard layouts use the US mapping.

USB keyboards use the Japanese (JIS) layout. Each key acts as the X68000 key in
the same position, so some symbols differ from the labels on a US keyboard.

On Pi 3 and later, you can also emulate an X68030 or a 060turbo.
See the [English configuration guide](docs/config-reference.en.md) for ROM
requirements, storage, display, expansion boards, MIDI and Wi-Fi.

The SDL2 host build for macOS and Linux is used for development and testing.
Further reading in Japanese includes the [build instructions](docs/build-and-test.md),
[menu reference](docs/settings-menu.md) and [compatibility notes](docs/compat.md).

## License

pix68k is licensed under [GPLv3](LICENSE). The [logo](assets/logo/) is licensed
under CC BY 4.0. See [NOTICE](NOTICE) for third-party credits.
