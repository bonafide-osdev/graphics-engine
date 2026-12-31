//              ---- share.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A small window of our own, for someone to let others who are logged in at the screen use one of theirs. Everyone there can see
// it anyway. Only alt and F7 opens one, so a program can't share a window by itself

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "con/keys.h"

#include "session.h"

#define PAPER DRAW_RGB(0xE8, 0xE8, 0xE4)
#define INK DRAW_RGB(0x18, 0x18, 0x18)
#define TITLE_TEXT DRAW_RGB(0xF0, 0xF0, 0xF0)
#define COLUMNS 48
#define ROWS 7 // (as many as logging in has)
#define PEOPLE 3 // how many can be seen at once

struct sharing {
	struct window *window;
	int chosen; // which of the others
};

// The others who are here, from 0. (0: there's no such one)
static u32 other(const struct screen *s, const struct seat *seat, int which){
	const u32 self = seat_user(s, seat);
	int at = 0;
	for(u32 user; (user = screen_user(s, at)) != 0 && which >= 0; at++){
		if(user != self && which-- == 0){
			return user;
		}
	}
	return 0;
}

void share_open(struct screen *s, struct seat *seat, struct window *w){
	if((seat->sharing = calloc(1, sizeof(struct sharing))) != NULL){
		seat->sharing->window = w;
		screen_damage(s, box_rect(s, seat));
	}
}

void share_close(struct screen *s, struct seat *seat){
	if(seat->sharing != NULL){
		screen_damage(s, box_rect(s, seat));
		free(seat->sharing);
		seat->sharing = NULL;
	}
}

struct window *share_window(const struct seat *seat){
	return (seat->sharing != NULL) ? seat->sharing->window : NULL;
}

void share_key(struct screen *s, struct seat *seat, const console_keypress *key){
	struct sharing *h = seat->sharing;
	const u32 user = other(s, seat, h->chosen);
	screen_damage(s, box_rect(s, seat));
	if(key->key == KEY_DOWN && other(s, seat, h->chosen + 1) != 0){
		h->chosen++;
	}else if(key->key == KEY_UP && h->chosen > 0){
		h->chosen--;
	}else if(key->state == CONSOLE_KEY_AGAIN){
		return; // (the rest are only once for each time that they're pressed)
	}else if(key->value == ' ' && user != 0){
		window_share(s, h->window, user, !window_is_shared(s, h->window, user));
	}else if(key->key == KEY_ESCAPE || key->value == '\n'){
		seat_box_done(s, seat);
	}
}

static void text(const struct screen *s, const draw_picture *on, int x, int y, const char *what, draw_colour colour, draw_colour behind){
	const int length = strlen(what);
	draw_text(on, s->font, x, y, what, (length < COLUMNS - 2) ? length : COLUMNS - 2, colour, behind);
}

void share_draw(const struct screen *s, const struct seat *seat, const draw_picture *on, int at_x, int at_y){
	const struct sharing *h = seat->sharing;
	if(h == NULL){
		return;
	}
	const struct rect r = box_rect(s, seat);
	const int width = s->font->width, height = s->font->height, x = r.x - at_x, y = r.y - at_y;
	const draw_colour colour = seat_colour(seat);
	char line[COLUMNS + 1];
	draw_fill(on, x, y, r.width, r.height, colour);
	draw_fill(on, x + 2, y + height + 4, r.width - 4, r.height - height - 6, PAPER);
	snprintf(line, sizeof(line), "Who can use: %.33s", h->window->title);
	text(s, on, x + width, y + 2, line, TITLE_TEXT, colour);
	// (they can leave while it's open)
	const int first = (h->chosen < PEOPLE) ? 0 : h->chosen - PEOPLE + 1;
	for(int i = 0; i < PEOPLE; i++){
		const u32 user = other(s, seat, first + i);
		const int top = y + (3 + 2 * i) * height / 2 + height / 2;
		const bool chosen = first + i == h->chosen;
		if(user != 0){
			snprintf(line, sizeof(line), " %-20.20s %s ", screen_name_of(s, user), window_is_shared(s, h->window, user) ? "can use it" : "only looks");
			text(s, on, x + width, top, line, chosen ? TITLE_TEXT : INK, chosen ? colour : PAPER);
		}else if(i == 0 && first == 0){
			text(s, on, x + width, top, "Nobody else is logged in here", INK, PAPER);
		}
	}
	text(s, on, x + width, y + 5 * height + height / 2, "Space changes it, and Enter closes this", INK, PAPER);
}
