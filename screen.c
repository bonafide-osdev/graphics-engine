//              ---- screen.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Getting what's drawn onto a screen. We share memory with its driver, in strips, and say which parts to show. Nothing's
// drawn while the driver's doing that, so what changes until it's done is all drawn together, and we can't get ahead of it

#include "stdio.h"
#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"

#include "session.h"

#define SIZE_MAX_HERE 0x4000 // (libdraw's most, in either direction)

static struct screen *screens = NULL;

struct screen *screen_find(u32 id){
	struct screen *s = screens;
	while(s != NULL && s->id != id){
		s = s->next;
	}
	return s;
}

struct screen *screen_of_driver(cap_id driver){
	struct screen *s = screens;
	while(s != NULL && (s->driver.id == 0 || s->driver.id != driver.id)){
		s = s->next;
	}
	return s;
}

bool screen_has(const struct screen *s, u32 user){
	const struct seat *seat = s->seats;
	if(!s->used || user == 0){ // (nobody isn't someone who's there)
		return false;
	}
	while(s->user != user && seat != NULL && seat->user != user){
		seat = seat->next;
	}
	return s->user == user || seat != NULL;
}

u32 screen_user(const struct screen *s, int which){
	if(s->user != 0 && which-- == 0){
		return s->user;
	}
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		const struct seat *before = s->seats; // (someone can be at a few of them)
		while(before != seat && seat_user(s, before) != seat->user){
			before = before->next;
		}
		if(before == seat && seat->user != 0 && seat->user != s->user && which-- == 0){
			return seat->user;
		}
	}
	return 0;
}

const char *screen_name_of(const struct screen *s, u32 user){
	const struct seat *seat = s->seats;
	while(user != s->user && seat != NULL && seat->user != user){
		seat = seat->next;
	}
	return (user == s->user || seat == NULL) ? s->name : seat->name;
}

bool screen_is_shared(const struct screen *s){
	return screen_user(s, 1) != 0;
}

struct screen *screen_of_user(struct screen *after, u32 user){
	struct screen *s = (after == NULL) ? screens : after->next;
	while(s != NULL && !screen_has(s, user)){
		s = s->next;
	}
	return s;
}

struct screen *screen_next(struct screen *after){
	return (after == NULL) ? screens : after->next;
}

void screen_driver_gone(struct screen *s){
	for(int i = 0; i < s->strip_count; i++){
		cap_destroy(s->strips[i].cap);
	}
	free(s->strips);
	s->strips = NULL;
	s->strip_count = 0;
	if(s->driver.id != 0){
		cap_destroy(s->driver);
		s->driver.id = 0;
	}
	s->busy = false;
}

static bool make_strip(struct screen *s, int i){
	cap_id caps[2]; // (ours, and the driver's)
	pointer address;
	size_t size;
	bool endian;
	if(!ipmm_create(s->driver, caps, GRAPHICS_STRIP_SIZE)){
		return false;
	}
	s->strips[s->strip_count++] = (struct strip){ .cap = caps[0] };
	if(!ipmm_details(caps[0], &address, &size, &endian) || size < GRAPHICS_STRIP_SIZE){
		return false;
	}
	s->strips[i].pixels = (draw_colour *)address;
	graphics_strip gs = {
		.header = { GRAPHICS_STRIP, sizeof(gs) - sizeof(graphics_packet) },
		.strip = i,
		.cap = caps[1],
	};
	return ipc_reply(s->driver, &gs, sizeof(gs), NULL, 0);
}

void screen_add(const graphics_screen *gs, cap_id driver){
	struct screen *s = screen_find(gs->screen);
	if(gs->width == 0 || gs->width > SIZE_MAX_HERE || gs->height == 0 || gs->height > SIZE_MAX_HERE){
		cap_destroy(driver);
		return;
	}
	if(s == NULL){
		if((s = calloc(1, sizeof(struct screen))) == NULL){
			printf("GE: no memory for a screen\n");
			cap_destroy(driver);
			return;
		}
		s->id = gs->screen;
		s->next = screens;
		screens = s;
	}
	screen_driver_gone(s); // (if it had one)
	s->driver = driver;
	s->width = gs->width;
	s->height = gs->height;
	s->font = draw_font_for(s->width);
	s->strip_rows = GRAPHICS_STRIP_ROWS(s->width);
	const int strips = GRAPHICS_STRIPS(s->width, s->height);
	s->strips = calloc(strips, sizeof(struct strip));
	bool ok = s->strips != NULL;
	for(int i = 0; i < strips && ok; i++){
		ok = make_strip(s, i);
	}
	if(!ok){
		printf("GE: can't share memory for screen %u\n", (unsigned)s->id);
		screen_driver_gone(s);
		return;
	}
	printf("GE: screen %u is %i by %i\n", (unsigned)s->id, s->width, s->height);
	screen_damage_all(s);
}

static void is_for(struct screen *s, u32 user, const char *name, bool locked){
	const bool same = s->used && s->user == user;
	snprintf(s->name, sizeof(s->name), "%s", name);
	s->user = user;
	s->used = s->shown = true;
	screen_entered(s, locked);
	seat_find(s, 1); // (so there's a pointer before it's moved)
	seats_enter(s, same);
	sessions_output(s->user, s->width, s->height);
	windows_fit(s, s->user);
	screen_damage_all(s);
	if(user != 0){
		printf("GE: screen %u is for '%s'\n", (unsigned)s->id, s->name);
	}else{
		printf("GE: screen %u is for whoever logs in\n", (unsigned)s->id);
	}
}

void screen_enter(struct screen *s, const graphics_enter *enter){
	char name[sizeof(enter->name)];
	memcpy(name, enter->name, sizeof(name));
	name[sizeof(name) - 1] = '\0';
	is_for(s, enter->user, name, enter->locked != 0);
}

bool screen_is_login(const struct screen *s){
	return s->used && screen_user(s, 0) == 0;
}

void screen_login(struct screen *s, u32 user, const char *name){
	graphics_login gl = {
		.header = { GRAPHICS_LOGIN, sizeof(gl) - sizeof(graphics_packet) },
		.screen = s->id,
		.user = user,
	};
	snprintf(gl.name, sizeof(gl.name), "%s", name);
	console_say(&gl, sizeof(gl)); // (before anything about locking)
	is_for(s, user, name, false);
}

void screen_logout(struct screen *s, const char *name){
	graphics_login gl = { .header = { GRAPHICS_LOGIN, sizeof(gl) - sizeof(graphics_packet) }, .screen = s->id };
	console_say(&gl, sizeof(gl));
	is_for(s, 0, name, false);
}

void screen_joined(struct screen *s, u32 what){
	s->joined = what;
	screen_damage_all(s);
}

void screen_leave(struct screen *s){
	s->shown = false;
	for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(seat->id == 1){
			logout_close(s, seat); // (the console can do that now)
		}
		seat_leave(s, seat);
	}
}

// ---- What has changed ----
static int least(int a, int b){
	return (a < b) ? a : b;
}

static int most(int a, int b){
	return (a > b) ? a : b;
}

void screen_damage(struct screen *s, struct rect r){
	const int right = least(r.x + r.width, s->width), bottom = least(r.y + r.height, s->height);
	r.x = most(r.x, 0);
	r.y = most(r.y, 0);
	r.width = right - r.x;
	r.height = bottom - r.y;
	if(r.width <= 0 || r.height <= 0){
		return;
	}
	// (those that overlap go together, and then that could overlap another)
	for(int i = 0; i < s->damage_count; i++){
		if(rect_overlap(s->damage[i], r)){
			r = rect_join(s->damage[i], r);
			s->damage[i] = s->damage[--s->damage_count];
			i = -1;
		}
	}
	if(s->damage_count == GRAPHICS_RECTS){ // (it's a lot, so draw all that's between them too)
		while(s->damage_count > 0){
			r = rect_join(s->damage[--s->damage_count], r);
		}
	}
	s->damage[s->damage_count++] = r;
}

void screen_damage_all(struct screen *s){
	s->damage_count = 0;
	screen_damage(s, (struct rect){ 0, 0, s->width, s->height });
}

// ---- Drawing it ----
static void draw_rect(struct screen *s, struct rect r){
	const int end = r.y + r.height;
	while(r.y < end){ // (each strip's memory is somewhere else)
		const int strip = r.y / s->strip_rows, row = r.y % s->strip_rows;
		const draw_picture part = {
			.pixels = s->strips[strip].pixels + (size_t)row * s->width + r.x,
			.width = r.width,
			.height = least(end - r.y, s->strip_rows - row),
			.row = s->width,
		};
		desktop_draw(s, &part, r.x, r.y);
		r.y += part.height;
	}
}

static void draw(struct screen *s){
	graphics_show_packet show = {
		.header = { GRAPHICS_SHOW, sizeof(show) - sizeof(graphics_packet) },
		.count = s->damage_count,
	};
	for(int i = 0; i < s->damage_count; i++){
		const struct rect r = s->damage[i];
		draw_rect(s, r);
		show.rect[i] = (graphics_rect){ r.x, r.y, r.width, r.height };
	}
	s->damage_count = 0;
	s->busy = ipc_reply(s->driver, &show, sizeof(show), NULL, 0); // (if it's gone, we'll hear)
}

void screens_draw(void){
	for(struct screen *s = screens; s != NULL; s = s->next){
		if(s->has_bar != desktop_has_bar(s)){ // (another window's in front, or it's another size)
			s->has_bar = !s->has_bar;
			screen_damage(s, (struct rect){ 0, s->height - desktop_bar_height(s), s->width, desktop_bar_height(s) });
		}
		if(s->shown && !s->busy && s->damage_count > 0 && s->strips != NULL){
			draw(s);
		}
	}
}

void screen_done(struct screen *s){
	s->busy = false;
}
