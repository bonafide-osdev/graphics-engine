//              ---- ge.h ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

#ifndef ge_h
#define ge_h

#include "sys/types.h"
#include "sys/cap.h"
#include "draw/draw.h"
#include "graphics/engine.h"

struct rect {
	int x, y, width, height;
};

struct screen;

// ---- seat.c: a keyboard and mouse that someone uses together ----
struct seat {
	struct seat *next;
	u32 id; // the console's
	int x, y; // where its pointer is
	u32 buttons;
	u8 held[256 / 8]; // which keys are (a bit for each)
};

// (NULL: no memory)
struct seat *seat_find(struct screen *s, u32 id);
void seat_key(struct screen *s, struct seat *seat, const console_keypress *key);
void seat_pointer(struct screen *s, struct seat *seat, const console_pointer *pointer);
// The console has the screen again, so nothing's held
void seat_leave(struct seat *seat);
// Where a pointer is drawn
struct rect seat_pointer_rect(const struct seat *seat);
// Draw that. at: where on the screen the picture's top left is
void seat_draw(const struct seat *seat, const draw_picture *on, int at_x, int at_y);

// ---- screen.c: getting what's drawn onto a screen ----
struct screen {
	struct screen *next;
	u32 id; // the console's
	int width, height;
	const draw_font *font;
	cap_id driver; // (0: it has ended)
	struct strip {
		cap_id cap;
		draw_colour *pixels;
	} *strips; // the memory that we share with it
	int strip_count, strip_rows;
	bool shown; // or the console has it
	bool busy; // the driver hasn't shown the last yet
	struct rect damage[GRAPHICS_RECTS]; // what has to be drawn again
	int damage_count;
	struct seat *seats;
	u32 user; // who's looking at it
	char name[32];
};

struct screen *screen_find(u32 id);
struct screen *screen_of_driver(cap_id driver);
void screen_add(const graphics_screen *gs, cap_id driver);
void screen_driver_gone(struct screen *s);
void screen_enter(struct screen *s, const graphics_enter *enter);
void screen_leave(struct screen *s);
// Something here has changed
void screen_damage(struct screen *s, struct rect r);
void screen_damage_all(struct screen *s);
// The driver has shown the last
void screen_done(struct screen *s);
// Draw what has changed, on every screen that's ready for it
void screens_draw(void);

// ---- desktop.c: what's on it ----
// Draw all that's in this part of the screen: the picture's top left is there
void desktop_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y);

#endif
