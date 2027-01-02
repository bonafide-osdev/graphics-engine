//              ---- windows.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The windows of every session: what they look like, where they are, and which is in front

#include "stdlib.h"
#include "string.h"

#include "session.h"

#define DEEPEST 8 // how many menus can be on each other
#define SMALLEST 32 // for a window that's being resized
#define LARGEST 8192

static struct window *front = NULL;

struct window *window_find(const struct session *n, u32 id){
	struct window *w = n->windows;
	while(w != NULL && w->id != id){
		w = w->next;
	}
	return w;
}

// ---- Whose they are ----
struct window *window_whole(struct window *w){
	for(int deep = 0; w != NULL && w->parent != 0 && deep < DEEPEST; deep++){
		w = window_find(w->session, w->parent);
	}
	return (w != NULL && w->parent == 0) ? w : NULL;
}

static int share_of(const struct screen *s, const struct window *w, u32 user){
	int i = 0;
	while(i < w->share_count && (w->shares[i].screen != s->id || w->shares[i].user != user)){
		i++;
	}
	return i;
}

bool window_is_shared(const struct screen *s, struct window *w, u32 user){
	return share_of(s, w, user) < w->share_count;
}

bool window_lets(const struct screen *s, struct window *w, u32 user){
	struct window *all = window_whole(w); // (its menus go with it)
	return user != 0 && !screen_locked(s, user) && (w->session->user == user || (all != NULL && window_is_shared(s, all, user)));
}

void window_share(const struct screen *s, struct window *w, u32 user, bool use){
	const int i = share_of(s, w, user);
	if(use && user != 0 && i == w->share_count && i < (int)(sizeof(w->shares) / sizeof(w->shares[0]))){
		w->shares[w->share_count++] = (struct share){ s->id, user };
	}else if(!use && i < w->share_count){
		w->shares[i] = w->shares[--w->share_count];
	}
	window_changed(w); // (its title says who)
}

void windows_check_shares(void){
	for(struct window *w = front; w != NULL; w = w->behind){
		for(int i = w->share_count - 1; i >= 0; i--){
			const struct share share = w->shares[i];
			const struct screen *s = screen_find(share.screen);
			if(!screen_has(s, share.user) || !screen_has(s, w->session->user)){
				w->shares[i] = w->shares[--w->share_count];
				window_changed(w);
			}
		}
	}
}

// Is it to be seen there ? If it's locked for whoever's it is, that's only if someone else who's there can use it
static bool shows(const struct screen *s, struct window *w){
	if(!screen_has(s, w->session->user)){
		return false;
	}
	bool can = !screen_locked(s, w->session->user);
	for(int i = 0; i < w->share_count && !can; i++){
		can = w->shares[i].screen == s->id && screen_has(s, w->shares[i].user) && !screen_locked(s, w->shares[i].user);
	}
	return can;
}

static struct window *next_of(struct window *w, const struct screen *s, u32 user){
	while(w != NULL && (w->picture.pixels == NULL || !((user == EVERYONE) ? shows(s, w) : w->session->user == user))){
		w = w->behind;
	}
	return w;
}

struct window *window_front(const struct screen *s, u32 user){
	return next_of(front, s, user);
}

struct window *window_behind(const struct screen *s, u32 user, const struct window *w){
	return next_of(w->behind, s, user);
}

// (there are few enough of them)
struct window *window_back(const struct screen *s, u32 user){
	struct window *last = NULL;
	for(struct window *w = window_front(s, user); w != NULL; w = window_behind(s, user, w)){
		last = w;
	}
	return last;
}

struct window *window_before(const struct screen *s, u32 user, const struct window *w){
	struct window *last = NULL;
	for(struct window *each = window_front(s, user); each != NULL && each != w; each = window_behind(s, user, each)){
		last = each;
	}
	return last;
}

static void unlink_window(struct window *w){
	struct window **last = &front;
	while(*last != NULL && *last != w){
		last = &(*last)->behind;
	}
	if(*last != NULL){
		*last = w->behind;
	}
}

void window_raise(struct window *w){
	if(front != w){
		unlink_window(w);
		w->behind = front;
		front = w;
		window_changed(w);
	}
}

struct rect window_geometry(const struct window *w){
	return w->has_geometry ? w->geometry : (struct rect){ 0, 0, w->picture.width, w->picture.height };
}

bool window_place(const struct window *w, int *x, int *y){
	*x = *y = 0;
	for(int deep = 0; deep < DEEPEST && w != NULL && w->picture.pixels != NULL; deep++){
		*x += w->x;
		*y += w->y;
		if(w->parent == 0){
			const struct rect g = window_geometry(w);
			*x -= g.x;
			*y -= g.y;
			return true;
		}
		w = window_find(w->session, w->parent);
	}
	return false;
}

int window_title_height(const struct screen *s){
	return s->font->height + 8;
}

bool window_has_frame(const struct window *w){
	return w->framed && w->parent == 0 && w->space != space_screen;
}

bool window_can_close(const struct window *w){
	enum { has_close = 28 }; // (the first version of the protocol that does)
	return w->session->version >= has_close;
}

struct rect window_close_box(const struct screen *s, const struct window *w){
	const struct rect g = window_geometry(w);
	const int title = window_title_height(s);
	if(!window_has_frame(w) || !window_can_close(w) || g.width < 2 * title){ // (it has to be movable too)
		return (struct rect){ 0, 0, 0, 0 };
	}
	return (struct rect){ w->x + g.width - title, w->y - title, title, title };
}

struct rect window_outside(const struct screen *s, const struct window *w){
	int x, y;
	if(!window_place(w, &x, &y)){
		return (struct rect){ 0, 0, 0, 0 };
	}
	struct rect r = { x, y, w->picture.width, w->picture.height };
	if(w->space == space_screen){
		r = rect_join(r, (struct rect){ 0, 0, s->width, s->height });
	}else if(window_has_frame(w)){
		const struct rect g = window_geometry(w);
		const int title = window_title_height(s);
		r = rect_join(r, (struct rect){
			w->x - WINDOW_EDGE, w->y - title - WINDOW_EDGE, g.width + 2 * WINDOW_EDGE, g.height + title + 2 * WINDOW_EDGE,
		});
	}
	return r;
}

static void damage(struct screen *s, const struct window *w, int deep){
	screen_damage(s, window_outside(s, w));
	for(const struct window *part = w->session->windows; part != NULL && deep < DEEPEST; part = part->next){
		if(part->parent == w->id){
			damage(s, part, deep + 1);
		}
	}
}

void window_changed(const struct window *w){
	for(struct screen *s = NULL; (s = screen_of_user(s, w->session->user)) != NULL;){
		damage(s, w, 0);
	}
}

static void set_picture(struct window *w, draw_picture picture, bool see_through){
	w->session->pixels -= (size_t)w->picture.width * w->picture.height * sizeof(draw_colour);
	free(w->picture.pixels);
	w->picture = picture;
	w->see_through = see_through;
}

static void drop_next(struct window *w){
	w->session->pixels -= (size_t)w->next_picture.width * w->next_picture.height * sizeof(draw_colour);
	free(w->next_picture.pixels);
	w->next_picture = (draw_picture){ NULL, 0, 0, 0 };
}

static void window_gone(struct window *w){
	struct session *n = w->session;
	struct window **last = &n->windows;
	window_changed(w);
	while(*last != w){
		last = &(*last)->next;
	}
	*last = w->next;
	unlink_window(w);
	n->window_count--;
	drop_next(w);
	set_picture(w, (draw_picture){ NULL, 0, 0, 0 }, false);
	seats_forget(w);
	free(w);
}

void windows_gone(struct session *n){
	while(n->windows != NULL){
		window_gone(n->windows);
	}
}

// ---- What we want of them ----
void window_configure(struct window *w){
	enum { maximised = 1, fullscreen = 2, resizing = 3, activated = 4 }; // (as xdg_toplevel has them)
	const struct rect g = window_geometry(w);
	const struct xwm_surface_configure m = {
		.surface_id = w->id,
		.width = (w->want_width != 0) ? w->want_width : g.width,
		.height = (w->want_height != 0) ? w->want_height : g.height,
		.state = ((w->space == space_room || w->space_before == space_room) ? xwm_configure_state_bit(maximised) : 0) |
			((w->space == space_screen) ? xwm_configure_state_bit(fullscreen) : 0) | (w->resizing ? xwm_configure_state_bit(resizing) : 0) |
			(w->active ? xwm_configure_state_bit(activated) : 0),
	};
	session_say(w->session, XWM_MSG_SURFACE_CONFIGURE, &m, sizeof(m), true);
}

void window_close(struct window *w){
	const struct xwm_surface_close m = { w->id };
	session_say(w->session, XWM_MSG_SURFACE_CLOSE, &m, sizeof(m), false);
}

void window_active(struct window *w, bool active){
	if(w->active != active){
		w->active = active;
		window_configure(w);
		window_changed(w);
	}
}

void window_move(struct window *w, int x, int y){
	if(w->x != x || w->y != y){
		window_changed(w);
		w->x = x;
		w->y = y;
		window_changed(w);
	}
}

static int between(int value, int least, int most){
	least = (least < SMALLEST) ? SMALLEST : (least > LARGEST) ? LARGEST : least;
	most = (most <= 0 || most > LARGEST) ? LARGEST : most;
	return (value < least) ? least : (value > most) ? most : value; // (if there's no such size, it's the least)
}

void window_resize(struct window *w, int width, int height){
	width = between(width, w->least_width, w->most_width);
	height = between(height, w->least_height, w->most_height);
	if(width != w->want_width || height != w->want_height){
		w->want_width = width;
		w->want_height = height;
		window_configure(w);
	}
}

// One that has all of the screen could still be smaller (or a program might not want to be any other size)
static void centre(const struct screen *s, struct window *w){
	if(w->space == space_screen && s != NULL){
		const struct rect g = window_geometry(w);
		w->x = (g.width < s->width) ? (s->width - g.width) / 2 : 0;
		w->y = (g.height < s->height) ? (s->height - g.height) / 2 : 0;
	}
}

// Make it as large as this screen
static void fit(const struct screen *s, struct window *w){
	const int title = window_has_frame(w) ? window_title_height(s) : 0;
	w->want_width = s->width;
	w->want_height = (w->space == space_screen) ? s->height : s->height - title - desktop_bar_height(s);
	w->x = 0;
	w->y = title;
	centre(s, w);
}

void windows_fit(const struct screen *s, u32 user){
	for(struct window *w = front; w != NULL; w = w->behind){
		if(w->session->user == user && w->space != space_own && w->picture.pixels != NULL){
			fit(s, w);
			window_configure(w);
		}
	}
}

void window_fill(const struct screen *s, struct window *w, enum window_space space){
	s = (s != NULL) ? s : screen_of_user(NULL, w->session->user);
	if(space != w->space && s != NULL && w->picture.pixels != NULL && w->parent == 0){
		const struct rect g = window_geometry(w);
		window_changed(w);
		if(w->space == space_own){
			w->small = (struct rect){ w->x, w->y, g.width, g.height };
		}
		w->space_before = (space == space_screen) ? w->space : space_own;
		w->space = space;
		w->resizing = w->hold_right = w->hold_bottom = false;
		if(space == space_own){
			w->want_width = w->small.width;
			w->want_height = w->small.height;
			w->x = w->small.x;
			w->y = w->small.y;
		}else{
			fit(s, w);
		}
		window_changed(w);
	}
	window_configure(w); // (it's always answered)
}

// A program wants this. (If it has all of the screen, it's for when it doesn't any more)
static void maximise(struct window *w, bool most){
	const enum window_space space = most ? space_room : space_own;
	if(w->space == space_screen){
		w->space_before = space;
		window_configure(w);
	}else{
		window_fill(NULL, w, space);
	}
}

// ---- What they tell us ----
static int near(int at){
	const int most = 1 << 20;
	return (at < -most) ? -most : (at > most) ? most : at;
}

static bool window_new(struct session *n, const struct xwm_surface_new *m){
	struct window *w = window_find(n, m->surface_id);
	if(w != NULL){
		window_gone(w);
	}
	if(m->surface_id == 0 || n->window_count == SESSION_WINDOWS){
		return session_bad(n, "has too many windows");
	}
	if((w = calloc(1, sizeof(struct window))) == NULL){
		return session_bad(n, "needs more memory than there is");
	}
	w->session = n;
	w->id = m->surface_id;
	struct window **last = &n->windows; // (a part that's newer is in front of the others)
	while(*last != NULL){
		last = &(*last)->next;
	}
	*last = w;
	n->window_count++;
	if(m->role == XWM_SURFACE_ROLE_POPUP){
		w->parent = m->parent_id;
		w->x = near(m->popup_x);
		w->y = near(m->popup_y);
		return m->parent_id != 0 || session_bad(n, "has a part of a window that there isn't");
	}
	const int step = 32 * (n->placed++ % 8);
	w->x = 48 + step;
	w->y = 64 + step; // (there's room above that for the title, whichever font a screen has)
	w->behind = front;
	front = w;
	return true;
}

// Only what the font has
static void set_title(struct window *w, const char *title, size_t size){
	size_t length = 0;
	for(size_t i = 0; i < size && title[i] != '\0' && length < sizeof(w->title) - 1; i++){
		const u8 c = title[i];
		if((c & 0xC0) != 0x80){ // (not the rest of a character of UTF-8)
			w->title[length++] = (c >= ' ' && c < 0x7F) ? c : '?';
		}
	}
	w->title[length] = '\0';
}

// Where a program takes the mouse is a rectangle around all of the parts that it says
static void set_input(struct window *w, const struct xwm_surface_input_region *m, size_t size){
	const struct xwm_region_rect *rects = (const struct xwm_region_rect *)(m + 1);
	size_t count = (size - sizeof(*m)) / sizeof(*rects);
	count = (m->num_rects < count) ? m->num_rects : count;
	w->has_input = !(m->flags & XWM_INPUT_REGION_ALL);
	w->input = (struct rect){ 0, 0, 0, 0 };
	for(size_t i = 0; i < count; i++){
		const struct rect r = { rects[i].x, rects[i].y, rects[i].w, rects[i].h };
		if(rect_sane(r)){
			w->input = (w->input.width == 0) ? r : rect_join(w->input, r);
		}
	}
}

// Each of these is about a window, and starts with which
static bool about_window(struct session *n, u32 type, struct window *w, const u8 *message, size_t size){
	const union {
		struct xwm_popup_position position;
		struct xwm_popup_place place;
		struct xwm_surface_geometry geometry;
		struct xwm_surface_size_limits limits;
		struct xwm_surface_decoration decoration;
		struct xwm_surface_resize resize;
		struct xwm_surface_input_region region;
		struct xwm_surface_title title;
		struct xwm_surface_fullscreen fullscreen;
	} __attribute__((packed)) *m = (const void *)message;
	switch(type){
		case XWM_MSG_SURFACE_DEL:
			window_gone(w);
			break;
		case XWM_MSG_SURFACE_TITLE:
			set_title(w, m->title.title, sizeof(m->title.title));
			window_changed(w);
			break;
		case XWM_MSG_POPUP_POSITION:
			if(w->parent != 0){
				window_move(w, near(m->position.x), near(m->position.y));
			}
			break;
		case XWM_MSG_POPUP_PLACE: {
			// (we say that we can't, so it works out where)
			const struct xwm_popup_placed no = { .surface_id = w->id, .token = m->place.token, .status = XWM_POPUP_PLACED_DECLINED };
			session_say(n, XWM_MSG_POPUP_PLACED, &no, sizeof(no), false);
			break;
		}
		case XWM_MSG_SURFACE_GEOMETRY:
			w->next_geometry = (struct rect){ m->geometry.x, m->geometry.y, m->geometry.width, m->geometry.height };
			w->has_next_geometry = rect_sane(w->next_geometry) && w->next_geometry.width > 0 && w->next_geometry.height > 0;
			break;
		case XWM_MSG_SURFACE_SIZE_LIMITS:
			w->least_width = m->limits.min_width;
			w->least_height = m->limits.min_height;
			w->most_width = m->limits.max_width;
			w->most_height = m->limits.max_height;
			break;
		case XWM_MSG_SURFACE_DECORATION:
			window_changed(w);
			w->framed = m->decoration.mode == XWM_DECORATION_SERVER_SIDE;
			window_changed(w);
			break;
		case XWM_MSG_SURFACE_INPUT_REGION:
			set_input(w, &m->region, size);
			break;
		case XWM_MSG_SURFACE_MOVE:
			seats_drag(w, 0);
			break;
		case XWM_MSG_SURFACE_RESIZE:
			seats_drag(w, m->resize.edges & 0xF);
			break;
		case XWM_MSG_SURFACE_MAXIMIZE:
			maximise(w, true);
			break;
		case XWM_MSG_SURFACE_UNMAXIMIZE:
			maximise(w, false);
			break;
		case XWM_MSG_SURFACE_FULLSCREEN:
			window_fill(NULL, w, m->fullscreen.fullscreen ? space_screen : (w->space == space_screen) ? w->space_before : w->space);
			break;
	}
	return true;
}

bool window_message(struct session *n, u32 type, const u8 *message, size_t size, u32 whole){
	static const struct {
		u16 type, size;
	} known[] = {
		{ XWM_MSG_HELLO, sizeof(struct xwm_hello) },
		{ XWM_MSG_SURFACE_NEW, sizeof(struct xwm_surface_new) },
		{ XWM_MSG_SURFACE_DEL, sizeof(struct xwm_surface_del) },
		{ XWM_MSG_SURFACE_TITLE, sizeof(struct xwm_surface_title) },
		{ XWM_MSG_POPUP_POSITION, sizeof(struct xwm_popup_position) },
		{ XWM_MSG_POPUP_PLACE, sizeof(struct xwm_popup_place) },
		{ XWM_MSG_SURFACE_GEOMETRY, sizeof(struct xwm_surface_geometry) },
		{ XWM_MSG_SURFACE_SIZE_LIMITS, sizeof(struct xwm_surface_size_limits) },
		{ XWM_MSG_SURFACE_DECORATION, sizeof(struct xwm_surface_decoration) },
		{ XWM_MSG_SURFACE_INPUT_REGION, sizeof(struct xwm_surface_input_region) },
		{ XWM_MSG_SURFACE_MOVE, sizeof(struct xwm_surface_move) },
		{ XWM_MSG_SURFACE_RESIZE, sizeof(struct xwm_surface_resize) },
		{ XWM_MSG_SURFACE_MAXIMIZE, sizeof(struct xwm_surface_maximize) },
		{ XWM_MSG_SURFACE_UNMAXIMIZE, sizeof(struct xwm_surface_unmaximize) },
		{ XWM_MSG_SURFACE_FULLSCREEN, sizeof(struct xwm_surface_fullscreen) },
	};
	size_t i = 0;
	while(i < sizeof(known) / sizeof(known[0]) && known[i].type != type){
		i++;
	}
	if(i == sizeof(known) / sizeof(known[0])){
		return true; // (it could be newer than we are, or something that we don't do)
	}
	if(whole < known[i].size){
		return session_bad(n, "sent a message that's too short");
	}
	if(type == XWM_MSG_HELLO){
		return session_hello(n, (const struct xwm_hello *)message);
	}
	if(!n->attached){
		return session_bad(n, "didn't say hello");
	}
	if(type == XWM_MSG_SURFACE_NEW){
		return window_new(n, (const struct xwm_surface_new *)message);
	}
	u32 id;
	memcpy(&id, message, sizeof(id));
	struct window *w = window_find(n, id);
	return w == NULL || about_window(n, type, w, message, size);
}

// ---- Frames ----
static bool make_next(struct window *w, const struct xwm_frame *f){
	const size_t bytes = (size_t)f->width * f->height * sizeof(draw_colour); // (that's at most 256 MB)
	drop_next(w);
	if(bytes > SESSION_PIXELS || w->session->pixels > SESSION_PIXELS - bytes){
		return session_bad(w->session, "has windows that are too large");
	}
	draw_colour *pixels = malloc(bytes);
	if(pixels == NULL){
		return session_bad(w->session, "needs more memory than there is");
	}
	w->next_picture = (draw_picture){ pixels, f->width, f->height, f->width };
	w->session->pixels += bytes;
	return true;
}

static bool same_size(const draw_picture *p, const struct xwm_frame *f){
	return p->pixels != NULL && p->width == f->width && p->height == f->height;
}

bool window_frame(struct session *n, const struct xwm_frame *f, const struct xwm_rect *rects, const draw_picture **to){
	struct window *w = window_find(n, f->surface_id);
	const bool bands = f->encoding & XWM_FRAME_BAND;
	*to = NULL;
	if(w == NULL){
		return true;
	}
	if(bands && (f->num_rects != 1 || rects[0].x != 0 || rects[0].w != f->width)){
		return session_bad(n, "sent part of a window that isn't whole rows");
	}
	if(f->num_rects != 0 && !bands){
		*to = &w->picture;
		return same_size(&w->picture, f) || session_bad(n, "sent part of a window of another size");
	}
	// It's all of the window, or it will be
	const u32 y = bands ? rects[0].y : 0;
	const bool see_through = f->format == 0; // (WL_SHM_FORMAT_ARGB8888)
	if(y == 0){
		w->next_rows = 0;
		w->next_see_through = see_through;
		drop_next(w);
		if(!bands && same_size(&w->picture, f) && w->see_through == see_through){
			*to = &w->picture;
			return true;
		}
		if(!make_next(w, f)){
			return false;
		}
	}else if(!same_size(&w->next_picture, f) || w->next_rows != y){
		return session_bad(n, "sent part of a window without the rest");
	}
	*to = &w->next_picture;
	return true;
}

static bool same_rect(struct rect a, struct rect b){
	return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
}

// All of the next picture has come, or something else about it is new
static void show_next(struct window *w){
	const bool first = w->picture.pixels == NULL;
	const struct rect before = window_geometry(w);
	window_changed(w);
	if(w->next_picture.pixels != NULL){
		set_picture(w, w->next_picture, w->next_see_through);
		w->next_picture = (draw_picture){ NULL, 0, 0, 0 };
	}
	w->has_geometry = w->has_next_geometry;
	w->geometry = w->next_geometry;
	const struct rect after = window_geometry(w);
	if(!first && w->parent == 0 && (before.width != after.width || before.height != after.height)){
		w->x += w->hold_right ? before.width - after.width : 0;
		w->y += w->hold_bottom ? before.height - after.height : 0;
		if(!w->resizing && w->space == space_own){
			w->want_width = w->want_height = 0;
		}
	}
	centre(screen_of_user(NULL, w->session->user), w);
	window_changed(w);
	if(first && w->parent == 0){
		window_raise(w);
		seats_new_window(w);
	}
}

static void damage_rects(const struct window *w, const struct xwm_rect *rects, u32 count){
	int x, y;
	if(!window_place(w, &x, &y)){
		return;
	}
	for(struct screen *s = NULL; (s = screen_of_user(s, w->session->user)) != NULL;){
		for(u32 i = 0; i < count; i++){
			screen_damage(s, (struct rect){ x + rects[i].x, y + rects[i].y, rects[i].w, rects[i].h });
		}
	}
}

void window_frame_done(struct session *n, const struct xwm_frame *f, const struct xwm_rect *rects){
	const struct xwm_rect all = { 0, 0, f->width, f->height };
	struct window *w = window_find(n, f->surface_id);
	if(f->encoding & XWM_FRAME_BAND){
		w->next_rows += rects[0].h;
		if(w->next_rows < f->height){
			return;
		}
	}
	// (parts can come between a new picture's bands: that isn't ready yet)
	const bool part = f->num_rects != 0 && !(f->encoding & XWM_FRAME_BAND);
	if((!part && w->next_picture.pixels != NULL) || (w->next_picture.pixels == NULL &&
			(w->has_geometry != w->has_next_geometry || !same_rect(w->geometry, w->next_geometry)))){
		show_next(w);
	}else{
		damage_rects(w, part ? rects : &all, part ? f->num_rects : 1);
	}
}

// ---- What's where ----
static struct window *part_at(struct window *w, int x, int y, int deep){
	int px, py;
	struct window *found = NULL;
	if(deep == DEEPEST || !window_place(w, &px, &py)){
		return NULL;
	}
	for(struct window *part = w->session->windows; part != NULL; part = part->next){
		if(part->parent == w->id){
			struct window *in = part_at(part, x, y, deep + 1);
			found = (in != NULL) ? in : found; // (the last's in front)
		}
	}
	const struct rect all = { 0, 0, w->picture.width, w->picture.height };
	if(found == NULL && rect_has(all, x - px, y - py) && (!w->has_input || rect_has(w->input, x - px, y - py))){
		found = w;
	}
	return found;
}

struct hit window_at(const struct screen *s, int x, int y){
	if(box_at(s, x, y)){ // (they're in front of them all)
		return (struct hit){ NULL, hit_inside, 0 };
	}
	for(struct window *w = window_front(s, EVERYONE); w != NULL; w = window_behind(s, EVERYONE, w)){
		struct window *part = part_at(w, x, y, 0);
		if(part != NULL){
			return (struct hit){ part, hit_inside, 0 };
		}
		// (one that draws its own has nothing to see around it, but its size can still be changed from there)
		const struct rect g = window_geometry(w);
		const int title = window_has_frame(w) ? window_title_height(s) : 0;
		const struct rect bar = { w->x, w->y - title, g.width, title };
		if(rect_has(bar, x, y)){
			return (struct hit){ w, rect_has(window_close_box(s, w), x, y) ? hit_close : hit_title, 0 };
		}
		const struct rect all = {
			bar.x - WINDOW_EDGE, bar.y - WINDOW_EDGE, bar.width + 2 * WINDOW_EDGE, title + g.height + 2 * WINDOW_EDGE,
		};
		if(w->space == space_screen){
			return (struct hit){ NULL, hit_inside, 0 }; // (what's behind it can't be seen)
		}
		if(w->space == space_own && rect_has(all, x, y)){
			u32 edges = 0;
			edges |= (y < all.y + WINDOW_CORNER) ? EDGE_TOP : (y >= all.y + all.height - WINDOW_CORNER) ? EDGE_BOTTOM : 0;
			edges |= (x < all.x + WINDOW_CORNER) ? EDGE_LEFT : (x >= all.x + all.width - WINDOW_CORNER) ? EDGE_RIGHT : 0;
			return (struct hit){ w, hit_edge, edges };
		}
	}
	return (struct hit){ NULL, hit_inside, 0 };
}
