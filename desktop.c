//              ---- desktop.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// What's on a screen, from the back to the front

#include "string.h"

#include "ge.h"

#define BACKGROUND DRAW_RGB(0x2B, 0x4C, 0x6F)
#define BAR DRAW_RGB(0x20, 0x20, 0x20)
#define BAR_TEXT DRAW_RGB(0xE0, 0xE0, 0xE0)
#define BAR_SPACE 4 // (above and below its text)

// The bar at the bottom says who it's for
static void draw_bar(const struct screen *s, const draw_picture *on, int at_x, int at_y){
	static const char help[] = "F1: the console";
	const int height = s->font->height + 2 * BAR_SPACE, top = s->height - height - at_y, width = s->font->width;
	draw_fill(on, 0, top, on->width, height, BAR);
	draw_text(on, s->font, width - at_x, top + BAR_SPACE, s->name, strlen(s->name), BAR_TEXT, BAR);
	const int length = sizeof(help) - 1;
	draw_text(on, s->font, s->width - (length + 1) * width - at_x, top + BAR_SPACE, help, length, BAR_TEXT, BAR);
}

void desktop_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y){
	draw_fill(on, 0, 0, on->width, on->height, BACKGROUND);
	draw_bar(s, on, at_x, at_y);
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		seat_draw(seat, on, at_x, at_y);
	}
}
