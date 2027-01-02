//              ---- logout.c ----
// this source code (making up part of the graphics engine)
// is copyright 2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A small window of our own, for what to do with someone's windows when they log out. They can stay as they are for when they're back,
// or each is asked to close, as its close box does. Then a program can still ask about something, so there isn't any hurry

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "con/keys.h"

#include "session.h"

#define PAPER DRAW_RGB(0xE8, 0xE8, 0xE4)
#define INK DRAW_RGB(0x18, 0x18, 0x18)
#define TITLE_TEXT DRAW_RGB(0xF0, 0xF0, 0xF0)

enum choice { keep, close, cancel, choices };
static const struct {
	const char *name, *help;
} choice[choices] = {
	[keep] = { "Keep them open", "They'll still be there when you're back" },
	[close] = { "Close them", "They can ask about what isn't saved" },
	[cancel] = { "Cancel", "You stay logged in" },
};

struct leaving {
	u32 user; // who is
	int chosen;
	bool pressing; // the mouse is, on the one that's chosen
	bool waiting; // they've answered, and it's once their windows have closed
};

// Are they still here after they've left this one ?
static bool has_another(const struct screen *s, const struct seat *seat, u32 user){
	const struct seat *each = s->seats;
	while(each != NULL && !(each != seat && each->user == user)){
		each = each->next;
	}
	return each != NULL || (seat->id != 1 && s->user == user);
}

// (can_close: only those that can be asked to)
static int count_windows(const struct screen *s, u32 user, bool can_close){
	int count = 0;
	for(const struct window *w = window_front(s, user); w != NULL; w = window_behind(s, user, w)){
		count += !can_close || window_can_close(w);
	}
	return count;
}

void logout_ask(struct screen *s, struct seat *seat){
	const u32 user = seat_user(s, seat);
	if(user == 0){
		return;
	}
	if(count_windows(s, user, false) > 0 && !has_another(s, seat, user) && (seat->leaving = calloc(1, sizeof(struct leaving))) != NULL){
		seat->leaving->user = user;
		screen_damage(s, box_rect(s, seat));
		return;
	}
	seat_logout(s, seat);
}

void logout_close(struct screen *s, struct seat *seat){
	if(seat->leaving != NULL){
		screen_damage_all(s); // (the bar could say that it's waiting)
		free(seat->leaving);
		seat->leaving = NULL;
	}
}

bool logout_asks(const struct seat *seat){
	return seat->leaving != NULL && !seat->leaving->waiting;
}

bool logout_waits(const struct seat *seat){
	return seat->leaving != NULL && seat->leaving->waiting;
}

void logouts_check(void){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(seat->leaving != NULL && seat->leaving->user != seat_user(s, seat)){ // (it's someone else's now)
				logout_close(s, seat);
				seat_box_done(s, seat);
			}else if(logout_waits(seat) && count_windows(s, seat->leaving->user, true) == 0){
				seat_logout(s, seat);
			}
		}
	}
}

static void choose(struct screen *s, struct seat *seat){
	struct leaving *l = seat->leaving;
	if(l->chosen == keep){
		seat_logout(s, seat);
		return;
	}
	if(l->chosen == close){
		for(struct window *w = window_front(s, l->user); w != NULL; w = window_behind(s, l->user, w)){
			if(window_can_close(w)){
				window_close(w);
			}
		}
		l->waiting = true;
		screen_damage_all(s);
	}
	seat_box_done(s, seat);
}

void logout_key(struct screen *s, struct seat *seat, const console_keypress *key){
	struct leaving *l = seat->leaving;
	screen_damage(s, box_rect(s, seat));
	if(key->key == KEY_RIGHT || key->key == KEY_TAB){
		l->chosen = (l->chosen + 1) % choices;
	}else if(key->key == KEY_LEFT){
		l->chosen = (l->chosen + choices - 1) % choices;
	}else if(key->state == CONSOLE_KEY_AGAIN){
		return; // (the rest are only once for each time that they're pressed)
	}else if(key->key == KEY_ESCAPE){
		seat_box_done(s, seat);
	}else if(key->value == '\n'){
		choose(s, seat);
	}
}

// Which one is the pointer on ? (choices: none)
static int pointed_at(const struct screen *s, const struct seat *seat){
	const struct rect r = box_rect(s, seat);
	const int width = s->font->width, height = s->font->height;
	int i = 0;
	for(int x = r.x + width; i < choices && !box_button_has(s, x, r.y + 3 * height + height / 2, choice[i].name, seat); i++){
		x += (strlen(choice[i].name) + 3) * width;
	}
	return i;
}

void logout_press(struct screen *s, struct seat *seat){
	const int at = pointed_at(s, seat);
	if(at != choices){
		seat->leaving->chosen = at;
		seat->leaving->pressing = true;
		screen_damage(s, box_rect(s, seat));
	}
}

void logout_release(struct screen *s, struct seat *seat){
	struct leaving *l = seat->leaving;
	const bool pressed = l->pressing && pointed_at(s, seat) == l->chosen;
	l->pressing = false;
	if(pressed){
		choose(s, seat);
	}
}

static void text(const struct screen *s, const draw_picture *on, int x, int y, const char *what, draw_colour colour, draw_colour behind){
	draw_text(on, s->font, x, y, what, strlen(what), colour, behind);
}

void logout_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y){
	if(!logout_asks(seat)){
		return;
	}
	const struct leaving *l = seat->leaving;
	const struct rect r = box_rect(s, seat);
	const int width = s->font->width, height = s->font->height, x = r.x - at_x, y = r.y - at_y, count = count_windows(s, l->user, false);
	const draw_colour colour = seat_colour(seat);
	char line[48];
	draw_fill(on, x, y, r.width, r.height, colour);
	draw_fill(on, x + 2, y + height + 4, r.width - 4, r.height - height - 6, PAPER);
	snprintf(line, sizeof(line), "Log out %s", screen_name_of(s, l->user));
	text(s, on, x + width, y + 2, line, TITLE_TEXT, colour);
	snprintf(line, sizeof(line), "You have %d window%s open", count, (count == 1) ? "" : "s");
	text(s, on, x + width, y + 2 * height, line, INK, PAPER);
	for(int i = 0, at = x + width; i < choices; i++){
		at += box_button(s, on, at, y + 3 * height + height / 2, choice[i].name, i == l->chosen, colour) + width;
	}
	text(s, on, x + width, y + 5 * height + height / 4, choice[l->chosen].help, INK, PAPER);
}
