// 設定メニューのアイコンの番号。絵は menu_outline.h (tools/gen_menu_outline.py が、この順に作る)
#pragma once

#include <stdint.h>

namespace platform {

enum class MenuIcon : uint8_t {
    NONE, FLOPPY, DISC, DRIVE, CPU, CLOCK, MEMORY, SPEED, JOYSTICK, BOARD, MONITOR, MIXER, SLOT, SAVE, LOAD, RESET, CHECK, POWER, CLOSE, BACK, CHEVRON, SCANLINE, CURVE, MASK, ARCADE, FRAME, OSD, SWAP, FOLDER, FILE, UP, EJECT, SOUND, WIFI, BLUETOOTH, UPDOWN, LEFTRIGHT, COUNT
};

} // namespace platform
