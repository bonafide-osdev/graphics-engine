//              ---- ge.h ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

#ifndef ge_h
#define ge_h

#include <time.h>

#include "sys/types.h"
#include "sys/cap.h"
#include "draw/draw.h"
#include "graphics/engine.h"

struct rect {
	int x, y, width, height;
};
// The smallest that has all of both
struct rect rect_join(struct rect a, struct rect b);
bool rect_overlap(struct rect a, struct rect b);
bool rect_has(struct rect r, int x, int y);
// Can this be used with others without its numbers getting too large ?
bool rect_sane(struct rect r);

struct screen;
struct window;

// ---- seat.c: a keyboard and mouse that someone uses together ----
struct seat {
	struct seat *next;
	u32 id; // the console's
	int x, y; // where its pointer is
	u32 buttons;
	u8 held[256 / 8]; // which keys are (a bit for each)
	u8 sent[256 / 8]; // and which of those its window knows about
	u32 locks; // CONSOLE_KP_CAPS_LOCK and CONSOLE_KP_NUM_LOCK
	struct window *focus; // its keys are for this (NULL: nothing)
	struct window *over; // its pointer's in this (or it was, and a button that was pressed there still is)
	u32 pressed; // which buttons that knows about
	int press_x, press_y; // where the first of those was pressed
	struct window *drag; // it's moving this, or changing its size
	u32 drag_edges; // (0: moving)
	int drag_x, drag_y; // where the pointer was when that started
	struct rect drag_from; // and where the window was
	bool waiting; // it hasn't got a mouse yet
	struct window *closing; // its close box was pressed, and the button still is
	u32 user; // who logged in here (0: nobody, so it's whoever the screen is for)
	char name[32];
	struct login *login; // someone is (NULL: no)
	struct sharing *sharing; // someone's saying who can use a window (NULL: no)
	struct leaving *leaving; // someone's logging out, and has windows (NULL: no)
	u32 turn; // it goes up each time that any of the screen's seats do something, so the latest has the most
	u64 used_at; // when that was
	bool locked; // (if someone logged in here) see lock.c
};

// (NULL: no memory)
struct seat *seat_find(struct screen *s, u32 id);
// The console says that there's another, or not (GRAPHICS_SEAT_*)
void seat_state(struct screen *s, u32 id, u32 state);
// Its colour, for its pointer and the window that its keys are for. (The first's are what they'd be if there was only that)
draw_colour seat_colour(const struct seat *seat);
void seat_key(struct screen *s, struct seat *seat, const console_keypress *key);
void seat_pointer(struct screen *s, struct seat *seat, const console_pointer *pointer);
// The console has the screen again, so nothing's held
void seat_leave(struct screen *s, struct seat *seat);
// Someone's looking at the screen. same: it's who it was before
void seats_enter(struct screen *s, bool same);
// This is who's logged in there now. (0: nobody is)
void seat_user_is(struct screen *s, struct seat *seat, u32 user, const char *name);
// Whose windows it can use
u32 seat_user(const struct screen *s, const struct seat *seat);
// The windows have changed (or whose they are), so it could be somewhere else
void seats_look(void);
// Is a window of ours open here (see below) ? What's typed is for that
bool seat_has_box(const struct seat *seat);
// Whoever's there has logged out. (Their windows stay open)
void seat_logout(struct screen *s, struct seat *seat);
// It's been locked, so what's held and what's typed isn't for its windows any more
void seat_locked(struct screen *s, struct seat *seat);
// They've finished with it, and with what's in it
void seat_box_done(struct screen *s, struct seat *seat);
// Where a pointer is drawn
struct rect seat_pointer_rect(const struct seat *seat);
// Draw that. at: where on the screen the picture's top left is
void seat_draw(const struct seat *seat, const draw_picture *on, int at_x, int at_y);

// ---- login.c: a window of ours for someone to log in at a seat, and the login screen ----
// (unlocks: it's only for whoever's there already, to have their windows back)
void login_open(struct screen *s, struct seat *seat, bool unlocks);
u32 login_unlocks(const struct seat *seat); // who it's open for, if it's for that (or 0)
void login_close(struct screen *s, struct seat *seat);
void login_key(struct screen *s, struct seat *seat, const console_keypress *key);
// The mouse's left button is pressed somewhere, and then it isn't any more
void login_press(struct screen *s, struct seat *seat);
void login_release(struct screen *s, struct seat *seat);
// Some could be waiting until they can have another go
void logins_count_down(void);
// What the time is, for the login screen
void login_clock(time_t now);
// What's around that on the login screen
void login_screen_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y);
void login_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y);
// Where that is, or one of those below. (A seat only has one of them at a time)
struct rect box_rect(const struct screen *s, const struct seat *seat);
// Draw something in one that can be chosen. Returns how wide it is
int box_button(const struct screen *s, const draw_picture *on, int x, int y, const char *what, bool chosen, draw_colour colour);
// Is this seat's pointer on that ?
bool box_button_has(const struct screen *s, int x, int y, const char *what, const struct seat *seat);
// Is any of them here ?
bool box_at(const struct screen *s, int x, int y);

// ---- share.c: and one to say who else can use a window ----
void share_open(struct screen *s, struct seat *seat, struct window *w);
void share_close(struct screen *s, struct seat *seat);
struct window *share_window(const struct seat *seat);
void share_key(struct screen *s, struct seat *seat, const console_keypress *key);
void share_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y);

// ---- logout.c: and one for what happens to someone's windows when they log out ----
// They want to. (If they have no windows, or have another seat here, there's nothing to ask)
void logout_ask(struct screen *s, struct seat *seat);
void logout_close(struct screen *s, struct seat *seat); // or not any more
bool logout_asks(const struct seat *seat); // it's open
bool logout_waits(const struct seat *seat); // and now their windows are closing
// Those that have finished waiting are logged out
void logouts_check(void);
void logout_key(struct screen *s, struct seat *seat, const console_keypress *key);
void logout_press(struct screen *s, struct seat *seat); // (the same as for logging in)
void logout_release(struct screen *s, struct seat *seat);
void logout_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y);

// ---- lock.c: when someone's gone away ----
// Is it, for this user ?
bool screen_locked(const struct screen *s, u32 user);
void lock_user(struct screen *s, u32 user);
// They've given their password
void unlock_user(struct screen *s, u32 user);
void seat_used(struct seat *seat);
// The console says that its user's here (and knows if they still have to do that)
void screen_entered(struct screen *s, bool locked);
void locks_check_time(void);
// Each seat that's locked has the window for that, and the others don't
void locks_update(void);

// ---- main.c ----
void console_say(void *packet, size_t size);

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
	bool has_bar; // when it was last drawn
	struct seat *seats;
	u32 turn; // (for the next seat that does something)
	bool used; // has anyone looked at it ?
	u32 user; // who's looking at it. (Others can be too: see seat.user)
	bool locked; // that one has to give their password
	u64 used_at; // when they got here
	char name[32]; // (if nobody is, the last one's)
	u32 joined; // GRAPHICS_HAS_*
};

struct screen *screen_find(u32 id);
struct screen *screen_of_driver(cap_id driver);
// Every one. after: NULL for the first
struct screen *screen_next(struct screen *after);
// Is this one of those who are looking at it (or were the last to) ?
bool screen_has(const struct screen *s, u32 user);
// Each of them, from 0. (0: there aren't that many)
u32 screen_user(const struct screen *s, int which);
const char *screen_name_of(const struct screen *s, u32 user);
// Is there more than one ?
bool screen_is_shared(const struct screen *s);
// Those that this user is
struct screen *screen_of_user(struct screen *after, u32 user);
void screen_add(const graphics_screen *gs, cap_id driver);
void screen_driver_gone(struct screen *s);
void screen_enter(struct screen *s, const graphics_enter *enter);
// Has nobody logged in, at any of its seats ? Then it's the login screen
bool screen_is_login(const struct screen *s);
// Someone has, at the first
void screen_login(struct screen *s, u32 user, const char *name);
// And now they've logged out. name: who's most likely to be next
void screen_logout(struct screen *s, const char *name);
void screen_joined(struct screen *s, u32 what);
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
int desktop_bar_height(const struct screen *s);
bool desktop_has_bar(const struct screen *s);
void desktop_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y);

#endif
