//              ---- desktop.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// What's on a screen, from the back to the front

#include "stdio.h"
#include "string.h"

#include "session.h"

#define BAR DRAW_RGB(0x20, 0x20, 0x20)
#define BAR_TEXT DRAW_RGB(0xE0, 0xE0, 0xE0)
#define BAR_SPACE 4 // (above and below its text)
#define FRAME DRAW_RGB(0x70, 0x70, 0x70)
#define TITLE_TEXT DRAW_RGB(0xF0, 0xF0, 0xF0)

int desktop_bar_height(const struct screen *s){
	return s->font->height + 2 * BAR_SPACE;
}

// (not if the window that's in front has all of the screen. But someone could need to know which mouse to click)
bool desktop_has_bar(const struct screen *s){
	const struct window *w = window_front(s, EVERYONE);
	const struct seat *waiting = s->seats;
	while(waiting != NULL && !waiting->waiting){
		waiting = waiting->next;
	}
	return w == NULL || w->space != space_screen || waiting != NULL;
}

// The bar at the bottom says who it's for
static void draw_bar(const struct screen *s, const draw_picture *on, int at_x, int at_y){
	static const char usual[] = "Alt-F8: lock   Alt-F6: log out   Alt-F2: start a program   F1: the console", mouse[] = "Click with the mouse that goes with that keyboard";
	static const char several[] = "Alt-F8: lock   Alt-F6: log in or out   Alt-F2: start a program   F1: the console";
	static const char shared[] = "Alt-F7: share   Alt-F6: log in or out   Alt-F2: start a program   F1: the console";
	static const char locked[] = "Locked. Someone else can have a seat of their own: Alt-F5";
	static const char login[] = "F1: text", login_mouse[] = "Press both buttons to use a mouse   F1: text";
	static const char leaving[] = "Logging out when these have closed   Alt-F6: don't";
	const struct seat *waiting = s->seats, *leaves = s->seats;
	while(waiting != NULL && !waiting->waiting){
		waiting = waiting->next;
	}
	while(leaves != NULL && !logout_waits(leaves)){
		leaves = leaves->next;
	}
	const bool keys = s->joined & GRAPHICS_HAS_KEYBOARD, has_mouse = s->joined & GRAPHICS_HAS_MOUSE;
	const char *help = (waiting != NULL) ? mouse : screen_is_login(s) ? (!keys ? "" : has_mouse ? login : login_mouse) : s->locked ? locked : (leaves != NULL) ? leaving : screen_is_shared(s) ? shared : (s->seats != NULL && s->seats->next != NULL) ? several : usual;
	const int height = desktop_bar_height(s), top = s->height - height - at_y, width = s->font->width;
	draw_fill(on, 0, top, on->width, height, BAR);
	const int length = strlen(help);
	draw_text(on, s->font, s->width - (length + 1) * width - at_x, top + BAR_SPACE, help, length, BAR_TEXT, BAR);
	int x = width - at_x;
	if(s->user != 0){
		draw_text(on, s->font, x, top + BAR_SPACE, s->name, strlen(s->name), BAR_TEXT, BAR);
		x += (strlen(s->name) + 2) * width;
	}
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(seat->user != 0){ // (each in its colour)
			draw_text(on, s->font, x, top + BAR_SPACE, seat->name, strlen(seat->name), DRAW_RGB(255, 255, 255), seat_colour(seat));
			x += (strlen(seat->name) + 2) * width;
		}
	}
}

// Which one's keys are for this window ? (NULL: nobody's)
static const struct seat *user_of(const struct screen *s, const struct window *w){
	const struct seat *seat = s->seats;
	while(seat != NULL && seat->focus != w){
		seat = seat->next;
	}
	return seat;
}

static void draw_frame(const struct screen *s, const struct window *w, const draw_picture *on, int at_x, int at_y){
	const struct rect g = window_geometry(w);
	const int title = window_title_height(s), edge = (w->space == space_own) ? WINDOW_EDGE : 0;
	const int x = w->x - at_x, y = w->y - at_y, width = s->font->width;
	const struct seat *seat = user_of(s, w);
	const draw_colour colour = (seat != NULL) ? seat_colour(seat) : FRAME;
	draw_fill(on, x - edge, y - title - edge, g.width + 2 * edge, title + edge, colour);
	draw_fill(on, x - edge, y, edge, g.height + edge, colour);
	draw_fill(on, x + g.width, y, edge, g.height + edge, colour);
	draw_fill(on, x, y + g.height, g.width, edge, colour);
	const struct rect box = window_close_box(s, w);
	const int margin = title / 3, size = title - 2 * margin; // (of the cross in that)
	for(int i = 0; i < size && box.width != 0; i++){
		const int left = box.x - at_x + margin, top = box.y - at_y + margin + i;
		draw_fill(on, left + i, top, 2, 1, TITLE_TEXT);
		draw_fill(on, left + size - 1 - i, top, 2, 1, TITLE_TEXT);
	}
	char text[256];
	size_t used = 0;
	if(screen_is_shared(s)){ // whose it is, and everyone else who can use it
		used += snprintf(text, sizeof(text), "%s", screen_name_of(s, w->session->user));
		for(int i = 0; i < w->share_count && used < sizeof(text); i++){
			if(w->shares[i].screen == s->id){
				used += snprintf(text + used, sizeof(text) - used, ", %s", screen_name_of(s, w->shares[i].user));
			}
		}
	}
	if(used < sizeof(text)){
		snprintf(text + used, sizeof(text) - used, "%s%s", (used > 0) ? ": " : "", w->title);
	}
	const int room = (g.width - box.width) / width - 1, length = strlen(text);
	if(room > 0){
		draw_text(on, s->font, x + width / 2, y - title + 4, text, (length < room) ? length : room, TITLE_TEXT, colour);
	}
}

static void draw_parts(const struct window *w, const draw_picture *on, int at_x, int at_y, int deep){
	int x, y;
	if(!window_place(w, &x, &y)){
		return;
	}
	if(w->see_through){
		draw_blend(on, x - at_x, y - at_y, &w->picture, 0, 0, w->picture.width, w->picture.height);
	}else{
		draw_copy(on, x - at_x, y - at_y, &w->picture, 0, 0, w->picture.width, w->picture.height);
	}
	for(const struct window *part = w->session->windows; part != NULL && deep < 8; part = part->next){
		if(part->parent == w->id){
			draw_parts(part, on, at_x, at_y, deep + 1);
		}
	}
}

// Is this window all that can be seen there (but for its parts) ?
static bool covers(const struct window *w, struct rect r){
	int x, y;
	if(w->space == space_screen){
		return true; // (it's black around it)
	}
	return !w->see_through && window_place(w, &x, &y) && r.x >= x && r.y >= y &&
		r.x + r.width <= x + (int)w->picture.width && r.y + r.height <= y + (int)w->picture.height;
}

void desktop_draw(const struct screen *s, const draw_picture *on, int at_x, int at_y){
	const struct rect all = { at_x, at_y, on->width, on->height };
	const struct window *from = window_front(s, EVERYONE);
	while(from != NULL && !covers(from, all)){
		from = window_behind(s, EVERYONE, from);
	}
	if(from == NULL){
		draw_fill(on, 0, 0, on->width, on->height, DESKTOP_BACKGROUND);
	}
	for(const struct window *w = (from != NULL) ? from : window_back(s, EVERYONE); w != NULL; w = window_before(s, EVERYONE, w)){
		if(w->space == space_screen){
			draw_fill(on, 0, 0, on->width, on->height, DRAW_RGB(0, 0, 0));
		}else if(window_has_frame(w)){
			draw_frame(s, w, on, at_x, at_y);
		}
		draw_parts(w, on, at_x, at_y, 0);
	}
	if(desktop_has_bar(s)){
		draw_bar(s, on, at_x, at_y);
	}
	if(screen_is_login(s)){
		login_screen_draw(s, on, at_x, at_y);
	}
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		login_draw(s, seat, on, at_x, at_y);
		share_draw(s, seat, on, at_x, at_y);
		logout_draw(s, seat, on, at_x, at_y);
	}
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(!screen_is_login(s) || (s->joined & GRAPHICS_HAS_MOUSE)){
			seat_draw(seat, on, at_x, at_y);
		}
	}
}
