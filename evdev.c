//              ---- evdev.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Linux's numbers for the keys, which is what a session wants

#include "con/evdev.h"

#include "session.h"

u32 evdev_key(u8 key){
	return evdev_numbers[key];
}
