//              ---- login.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A small window of our own, for someone to log in at one seat. No program ever sees what's typed there. (A program could draw
// something like it, but it can't make one open: that's only alt and F6, or if it's locked.) When nobody has logged in, it's in the
// middle of the login screen. Programs never hear of alt and F8 or of F1, so those show if what's there is one of theirs

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "time.h"
#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"
#include "con/keys.h"

#include "session.h"

#define PAPER DRAW_RGB(0xE8, 0xE8, 0xE4)
#define BOX DRAW_RGB(0xFF, 0xFF, 0xFF)
#define BUTTON DRAW_RGB(0xC4, 0xC4, 0xC0)
#define INK DRAW_RGB(0x18, 0x18, 0x18)
#define TITLE_TEXT DRAW_RGB(0xF0, 0xF0, 0xF0)
#define COLUMNS 48
#define ROWS 7 // (with the title)
#define FIELD_AT 11 // which column they start at
#define FIELD 34 // and how much of them can be seen

struct login {
	u32 unlocks; // it's only for the password of this user, who's there (0: it's for anyone to log in)
	bool on_password; // which one is being typed
	bool on_other; // or it's "Someone else", when it's locked
	bool wrong; // the last was
	u64 again_at; // there have been a few, so auth says no to any for this name until then (100ths of a second)
	u32 wait; // and how many seconds that is, as far as they've been told
	bool pressing; // the mouse is, on the button
	char name[32];
	char password[64];
};

struct rect box_rect(const struct screen *s, const struct seat *seat){
	if(!seat_has_box(seat)){
		return (struct rect){ 0, 0, 0, 0 };
	}
	const int width = COLUMNS * s->font->width, height = ROWS * s->font->height;
	const int slot = (seat->id - 1) % 3; // (so each can be seen, if there are a few)
	if(seat->id == 1 && screen_is_login(s)){
		return (struct rect){ (s->width - width) / 2, (s->height - height) / 2, width, height };
	}
	return (struct rect){ (s->width - width) / 2, s->height / 8 + slot * (height + s->font->height), width, height };
}

// Where box_button draws one
static struct rect button_rect(const struct screen *s, int x, int y, const char *what){
	return (struct rect){ x, y - 3, ((int)strlen(what) + 2) * s->font->width, s->font->height + 6 };
}

bool box_button_has(const struct screen *s, int x, int y, const char *what, const struct seat *seat){
	return rect_has(button_rect(s, x, y, what), seat->x, seat->y);
}

bool box_at(const struct screen *s, int x, int y){
	const struct seat *seat = s->seats;
	while(seat != NULL && !rect_has(box_rect(s, seat), x, y)){
		seat = seat->next;
	}
	return seat != NULL;
}

void login_open(struct screen *s, struct seat *seat, bool unlocks){
	if(seat->login == NULL && (seat->login = calloc(1, sizeof(struct login))) != NULL){
		struct login *l = seat->login;
		l->unlocks = unlocks ? seat_user(s, seat) : 0;
		l->on_password = unlocks;
		if(unlocks){
			const char *name = screen_name_of(s, seat_user(s, seat));
			_Static_assert(sizeof(l->name) == sizeof(s->name) && sizeof(l->name) == sizeof(seat->name), "it fits");
			memcpy(l->name, name, strlen(name) + 1);
		}else if(seat->id == 1){ // (the last one who was there could well be back)
			memcpy(l->name, s->name, sizeof(l->name));
			l->on_password = l->name[0] != '\0';
		}
		screen_damage(s, box_rect(s, seat));
	}
}

void login_close(struct screen *s, struct seat *seat){
	if(seat->login != NULL){
		screen_damage(s, box_rect(s, seat));
		for(volatile char *c = seat->login->password; c < seat->login->password + sizeof(seat->login->password); c++){
			*c = '\0'; // (volatile, or the compiler can leave this out)
		}
		free(seat->login);
		seat->login = NULL;
	}
}

u32 login_unlocks(const struct seat *seat){
	return (seat->login != NULL) ? seat->login->unlocks : 0;
}

// Whoever it's locked for isn't here. They're logged out, and their windows stay open for them
static void someone_else(struct screen *s, struct seat *seat){
	login_close(s, seat);
	logout_close(s, seat); // (they could have been waiting for their windows to close)
	if(seat->id == 1){
		screen_logout(s, ""); // (that has somewhere to log in)
		return;
	}
	if(seat->user != 0){
		seat_user_is(s, seat, 0, "");
	}
	login_open(s, seat, false);
	seat_locked(s, seat);
}

static u64 time_now(void){
	u64 time = 0;
	get_time(&time);
	return time;
}

static void check(struct screen *s, struct seat *seat){
	struct login *l = seat->login;
	if(l->wait != 0){
		return; // (so they can go on typing it until then)
	}
	const u32 user = auth_try_user(l->name, l->password, &l->wait);
	if(user != 0 && user == l->unlocks){
		unlock_user(s, user); // (this closes, with those of their other seats)
		return;
	}
	if(user != 0 && l->unlocks == 0){
		char name[sizeof(l->name)];
		memcpy(name, l->name, sizeof(name));
		login_close(s, seat);
		if(seat->id == 1){
			screen_login(s, user, name);
			return;
		}
		seat_user_is(s, seat, user, name);
		unlock_user(s, user); // (if it was, at another seat)
		return;
	}
	memset(l->password, 0, sizeof(l->password));
	l->wrong = true;
	l->again_at = time_now() + l->wait * 100;
}

void logins_count_down(void){
	const u64 now = time_now();
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			struct login *l = seat->login;
			if(l != NULL && l->wait != 0){
				l->wait = (now < l->again_at) ? (l->again_at - now + 99) / 100 : 0;
				screen_damage(s, box_rect(s, seat));
			}
		}
	}
}

void login_key(struct screen *s, struct seat *seat, const console_keypress *key){
	struct login *l = seat->login;
	char *field = l->on_password ? l->password : l->name;
	const size_t length = strlen(field), most = (l->on_password ? sizeof(l->password) : sizeof(l->name)) - 1;
	const bool again = key->state == CONSOLE_KEY_AGAIN;
	screen_damage(s, box_rect(s, seat));
	if(l->unlocks != 0 && !again && ((key->key == KEY_F1 + 5 && (key->keymasks & CONSOLE_KP_ALT)) || (key->value == '\n' && l->on_other))){
		someone_else(s, seat); // (or alt and F6)
	}else if(l->unlocks != 0 && key->key == KEY_TAB && !again){
		l->on_other = !l->on_other;
	}else if(l->unlocks != 0 && key->key == KEY_ESCAPE){
		memset(l->password, 0, sizeof(l->password));
		l->on_other = false;
	}else if(l->on_other){
		return; // (what's typed isn't for the password)
	}else if(key->key == KEY_ESCAPE && seat->id == 1){ // (there's nothing to go back to)
		memset(l->name, 0, sizeof(l->name));
		memset(l->password, 0, sizeof(l->password));
		l->on_password = l->wrong = false;
		l->wait = 0;
	}else if(key->key == KEY_ESCAPE){
		login_close(s, seat);
		seat_user_is(s, seat, seat->user, seat->name);
	}else if((key->key == KEY_TAB || (key->value == '\n' && !l->on_password)) && !again){
		l->on_password = !l->on_password;
	}else if(key->value == '\n' && !again){
		check(s, seat);
	}else if(key->value == '\b'){
		l->wait = l->on_password ? l->wait : 0; // (that's for another name)
		field[(length > 0) ? length - 1 : 0] = '\0';
	}else if(key->value >= ' ' && key->value < 0x7F && length < most && !(key->keymasks & (CONSOLE_KP_CTRL | CONSOLE_KP_ALT))){
		field[length] = key->value;
		field[length + 1] = '\0';
		l->wrong = false;
		l->wait = l->on_password ? l->wait : 0;
	}
}

// The button, at the end of the last line
static const char *button_name(const struct login *l){
	return (l->unlocks != 0) ? "Someone else" : "Log in";
}

static int button_x(const struct screen *s, const struct login *l, struct rect r){
	return r.x + r.width - ((int)strlen(button_name(l)) + 3) * s->font->width;
}

static int button_y(const struct screen *s, struct rect r){
	return r.y + 5 * s->font->height + s->font->height / 4;
}

static bool on_button(const struct screen *s, const struct seat *seat){
	const struct rect r = box_rect(s, seat);
	return box_button_has(s, button_x(s, seat->login, r), button_y(s, r), button_name(seat->login), seat);
}

// Nobody could type in it, so it isn't there
static bool is_hidden(const struct screen *s, const struct seat *seat){
	return seat->id == 1 && screen_is_login(s) && !(s->joined & GRAPHICS_HAS_KEYBOARD);
}

static bool on_field(const struct screen *s, const struct seat *seat, int y){
	const struct rect r = box_rect(s, seat);
	return rect_has((struct rect){ r.x, r.y + y - 3, r.width, s->font->height + 6 }, seat->x, seat->y); // (or what it's called)
}

void login_press(struct screen *s, struct seat *seat){
	struct login *l = seat->login;
	const int height = s->font->height;
	if(is_hidden(s, seat)){
		return;
	}
	if(on_button(s, seat)){
		l->pressing = true;
	}else if(on_field(s, seat, 3 * height + height / 2)){
		l->on_password = true;
		l->on_other = false;
	}else if(l->unlocks == 0 && on_field(s, seat, 2 * height)){
		l->on_password = false;
	}
	screen_damage(s, box_rect(s, seat));
}

void login_release(struct screen *s, struct seat *seat){
	struct login *l = seat->login;
	const bool pressed = l->pressing && on_button(s, seat);
	l->pressing = false;
	screen_damage(s, box_rect(s, seat));
	if(!pressed){
		return; // (moving away from it first is a way not to)
	}
	if(l->unlocks != 0){
		someone_else(s, seat);
	}else if(l->name[0] == '\0'){
		l->on_password = false; // (that's what's missing)
	}else{
		check(s, seat);
	}
}

static void text(const struct screen *s, const draw_picture *on, int x, int y, const char *what, draw_colour colour, draw_colour behind){
	draw_text(on, s->font, x, y, what, strlen(what), colour, behind);
}

static void draw_field(const struct screen *s, const draw_picture *on, int x, int y, const char *what, bool hide, bool typing){
	const int width = s->font->width, height = s->font->height;
	const size_t length = strlen(what), from = (length < FIELD) ? 0 : length - FIELD + 1; // (the end's what matters)
	char seen[FIELD + 1];
	strcpy(seen, what + from);
	if(hide){
		memset(seen, '*', length - from);
	}
	draw_fill(on, x - 3, y - 3, FIELD * width + 6, height + 6, BOX);
	text(s, on, x, y, seen, INK, BOX);
	if(typing){
		draw_fill(on, x + (int)(length - from) * width, y, 2, height, INK);
	}
}

int box_button(const struct screen *s, const draw_picture *on, int x, int y, const char *what, bool chosen, draw_colour colour){
	const struct rect r = button_rect(s, x, y, what);
	draw_fill(on, r.x, r.y, r.width, r.height, chosen ? colour : BUTTON);
	draw_text(on, s->font, x + s->font->width, y, what, strlen(what), chosen ? TITLE_TEXT : INK, chosen ? colour : BUTTON);
	return r.width;
}

// ---- The clock, on the login screen ----
static char clock_says[48]; // (there are no time zones)

static struct rect clock_rect(const struct screen *s){
	const int height = s->font->height;
	return (struct rect){ 0, (s->height - ROWS * height) / 2 - 2 * height, s->width, height };
}

void login_clock(time_t now){
	static const char *const days[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
	static const char *const months[] = {
		"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December",
	};
	char is[sizeof(clock_says)] = "";
	const struct tm *t = localtime(&now);
	if(t != NULL){
		snprintf(is, sizeof(is), "%s %d %s, %02d:%02d", days[t->tm_wday], t->tm_mday, months[t->tm_mon], t->tm_hour, t->tm_min);
	}
	if(strcmp(is, clock_says) == 0){
		return;
	}
	strcpy(clock_says, is);
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		if(screen_is_login(s)){
			screen_damage(s, clock_rect(s));
		}
	}
}

void login_screen_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y){
	static const char name[] = "BFOS", join[] = "Press ctrl-";
	const draw_font *large = draw_font_for(0xFFFF);
	const int middle = s->width / 2 - at_x, height = ROWS * s->font->height, top = (s->height - height) / 2 - at_y;
	const int clock_y = clock_rect(s).y - at_y, length = strlen(clock_says);
	draw_text(on, large, middle - (int)strlen(name) * large->width / 2, clock_y - large->height - s->font->height / 2, name, strlen(name), TITLE_TEXT, DESKTOP_BACKGROUND);
	draw_text(on, s->font, middle - length * s->font->width / 2, clock_y, clock_says, length, TITLE_TEXT, DESKTOP_BACKGROUND);
	if(!(s->joined & GRAPHICS_HAS_KEYBOARD) && s->id <= 9 + 26){ // (and each screen has its own key)
		char how[48];
		snprintf(how, sizeof(how), "%s%c to use this keyboard", join, (int)((s->id <= 9) ? '0' + s->id : 'a' + s->id - 10));
		const int width = strlen(how) * s->font->width;
		draw_text(on, s->font, middle - width / 2, top + height / 2, how, strlen(how), TITLE_TEXT, DESKTOP_BACKGROUND);
	}
}

void login_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y){
	const struct login *l = seat->login;
	const bool first = seat->id == 1;
	if(l == NULL || is_hidden(s, seat)){
		return;
	}
	const struct rect r = box_rect(s, seat);
	const int width = s->font->width, height = s->font->height, x = r.x - at_x, y = r.y - at_y;
	const draw_colour colour = seat_colour(seat);
	draw_fill(on, x, y, r.width, r.height, colour);
	draw_fill(on, x + 2, y + height + 4, r.width - 4, r.height - height - 6, PAPER);
	text(s, on, x + width, y + 2, (l->unlocks != 0) ? "Locked" : first ? "Log in" : "Log in, for this keyboard and mouse", TITLE_TEXT, colour);
	text(s, on, x + width, y + 2 * height, "Name:", INK, PAPER);
	draw_field(s, on, x + FIELD_AT * width, y + 2 * height, l->name, false, !l->on_password);
	text(s, on, x + width, y + 3 * height + height / 2, "Password:", INK, PAPER);
	draw_field(s, on, x + FIELD_AT * width, y + 3 * height + height / 2, l->password, true, l->on_password && !l->on_other);
	const bool caps = seat->locks & CONSOLE_KP_CAPS_LOCK;
	const char *help = caps ? "Caps lock is on" : (l->unlocks == 0) ? (first ? "Enter logs in" : "Enter logs in, and Escape closes this")
		: "Your windows are still there";
	char wait[48];
	if(caps){
		snprintf(wait, sizeof(wait), "Wait %u s. Caps lock is on", (unsigned)l->wait);
	}else{
		snprintf(wait, sizeof(wait), "Not right. Wait %u second%s", (unsigned)l->wait, (l->wait == 1) ? "" : "s");
	}
	help = (l->wait != 0) ? wait : !l->wrong ? help : caps ? "Not right. Caps lock is on" : "Sorry, that's not right";
	text(s, on, x + width, y + 5 * height + height / 4, help, INK, PAPER);
	box_button(s, on, button_x(s, l, r) - at_x, button_y(s, r) - at_y, button_name(l), l->on_other || l->pressing, colour);
}
