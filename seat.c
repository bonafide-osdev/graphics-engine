//              ---- seat.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A keyboard and mouse that someone uses together. Where the pointer is and what's held belong to it, not to the screen, as
// there could be several at one screen

#include "stdlib.h"
#include "string.h"
#include "extra/diag.h"

#include "ge.h"

// The pointer: its top left is what it points at. (X: black, o: white)
static const char *const arrow[] = {
	"X",
	"XX",
	"XoX",
	"XooX",
	"XoooX",
	"XooooX",
	"XoooooX",
	"XooooooX",
	"XoooooooX",
	"XooooooooX",
	"XoooooXXXXX",
	"XooXooX",
	"XoX XooX",
	"XX  XooX",
	"X    XooX",
	"     XooX",
	"      XX",
};
#define ARROW_WIDTH 11
#define ARROW_HEIGHT ((int)(sizeof(arrow) / sizeof(arrow[0])))

struct seat *seat_find(struct screen *s, u32 id){
	struct seat **last = &s->seats;
	while(*last != NULL && (*last)->id != id){
		last = &(*last)->next;
	}
	if(*last == NULL && (*last = calloc(1, sizeof(struct seat))) != NULL){
		(*last)->id = id;
		(*last)->x = s->width / 2;
		(*last)->y = s->height / 2;
		screen_damage(s, seat_pointer_rect(*last));
	}
	return *last;
}

void seat_key(struct screen *s, struct seat *seat, const console_keypress *key){
	u8 *held = &seat->held[key->key / 8];
	const u8 bit = 1 << (key->key % 8);
	(void)s;
	if(key->state != CONSOLE_KEY_PRESSED && !(*held & bit)){
		return; // (it was pressed when the console had the screen, so it wasn't for us)
	}
	*held = (key->state == CONSOLE_KEY_RELEASED) ? (*held & ~bit) : (*held | bit);
}

static int within(int value, int size){
	return (value < 0) ? 0 : (value >= size) ? size - 1 : value;
}

void seat_pointer(struct screen *s, struct seat *seat, const console_pointer *pointer){
	const u32 pressed = pointer->buttons & ~seat->buttons;
	const struct rect before = seat_pointer_rect(seat);
	seat->buttons = pointer->buttons;
	// (each is only a little, but the sum has to fit)
	const int x = within(seat->x + within(pointer->x + s->width, 2 * s->width) - s->width, s->width);
	const int y = within(seat->y + within(pointer->y + s->height, 2 * s->height) - s->height, s->height);
	if(x != seat->x || y != seat->y){
		seat->x = x;
		seat->y = y;
		screen_damage(s, before);
		screen_damage(s, seat_pointer_rect(seat));
	}
	if(pressed != 0){
		printf("GE: button %u at %i, %i on screen %u\n", (unsigned)__builtin_ctz(pressed) + 1, x, y, (unsigned)s->id);
	}
}

void seat_leave(struct seat *seat){
	seat->buttons = 0;
	memset(seat->held, 0, sizeof(seat->held));
}

struct rect seat_pointer_rect(const struct seat *seat){
	return (struct rect){ seat->x, seat->y, ARROW_WIDTH, ARROW_HEIGHT };
}

void seat_draw(const struct seat *seat, const draw_picture *on, int at_x, int at_y){
	const int x = seat->x - at_x, y = seat->y - at_y;
	if(x >= (int)on->width || y >= (int)on->height || x + ARROW_WIDTH <= 0 || y + ARROW_HEIGHT <= 0){
		return;
	}
	for(int j = 0; j < ARROW_HEIGHT; j++){
		for(int i = 0; arrow[j][i] != '\0'; i++){
			if(arrow[j][i] != ' '){
				draw_fill(on, x + i, y + j, 1, 1, (arrow[j][i] == 'X') ? DRAW_RGB(0, 0, 0) : DRAW_RGB(255, 255, 255));
			}
		}
	}
}
