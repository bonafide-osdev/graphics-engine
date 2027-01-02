// SPDX-FileCopyrightText: 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// All of the graphics engine but main.c, with the kernel's part done here: some sessions say what's right and some don't, in
// pieces of any size, while someone uses the keyboard and mouse. What's right has to end up in the windows, and nothing can
// go wrong whatever they say. (It's built so that using the wrong memory stops it)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

#include "sys/os.h"
#include "session.h"
#include "libdraw.h"
#include "con/keys.h"

#define SCREENS 2
#define WIDTH 640
#define HEIGHT 480
#define SESSIONS 4
#define IDS 6

static const unsigned char dots[256 * 32 * 4];
const struct draw_font font_8x16 = { 8, 16, dots }, font_12x24 = { 12, 24, dots }, font_16x32 = { 16, 32, dots };

// What we think of a session
static struct model {
	u32 cap; // (0: there isn't one)
	bool damaged; // it's said something wrong, so it can be dropped at any time
	int waiting; // how many packets it has from them
	u8 *shared; // memory for its pixels
	bool asked;
	u32 slot;
	bool hello, answered;
	u32 version; // of the protocol
	struct {
		bool there;
		u32 width, height;
		draw_colour *pixels;
	} window[IDS + 1];
	u8 in[65536]; // what it's been told
	size_t in_size;
} models[SESSIONS];
static bool busy[SCREENS]; // the screens' drivers
static u32 next_cap = 1000;
static u32 messages_seen, frames_checked, closes_seen, slots_used;

static void failed(const char *why){
	printf("GE: FAIL: %s\n", why);
	exit(1);
}

static int between(int low, int high){
	return low + rand() % (high - low + 1);
}

static bool one_in(int times){
	return rand() % times == 0;
}

static struct model *model_of(u32 cap){
	for(int i = 0; i < SESSIONS; i++) if(cap != 0 && models[i].cap == cap) return &models[i];
	return NULL;
}

// ---- What the kernel does ----
static struct { u32 cap, theirs, screen; void *memory; } shared[64]; // (cap 0: it's not in use)

static u64 time_is = 0;
bool get_time(u64 *time){
	*time = time_is++;
	return true;
}

bool cap_destroy(cap_id cap){
	struct model *m = model_of(cap.id);
	for(int i = 0; i < 64; i++) if(cap.id != 0 && shared[i].cap == cap.id){
		if(shared[i].screen) failed("a screen's memory isn't shared any more");
		free(shared[i].memory);
		shared[i].cap = shared[i].theirs = 0;
	}
	if(m != NULL){
		if(!m->damaged) failed("a session was dropped, and it hadn't said anything wrong");
		m->cap = 0;
	}
	return true;
}


u32 process_move(cap_id cap, u32 machine){
	(void)machine;
	return (cap.id == 0 && one_in(6)) ? MOVE_NO_MACHINE : MOVE_FAILED;
}

bool ipmm_create(cap_id cap, cap_id *caps, size_t size){
	const bool screen = cap.id <= SCREENS;
	for(int i = 0; i < 64 && (screen || !one_in(6)); i++) if(shared[i].cap == 0){
		shared[i].cap = caps[0].id = next_cap++;
		shared[i].theirs = caps[1].id = next_cap++;
		shared[i].screen = screen;
		shared[i].memory = calloc(1, size);
		return true;
	}
	return false;
}

bool ipmm_details(cap_id cap, pointer *address, size_t *size, bool *endian){
	(void)endian;
	for(int i = 0; i < 64; i++) if(cap.id != 0 && (shared[i].cap == cap.id || shared[i].theirs == cap.id)){
		*address = (pointer)shared[i].memory;
		*size = shared[i].screen ? GRAPHICS_STRIP_SIZE : GRAPHICS_SLOT_SIZE * GRAPHICS_SLOTS;
		return true;
	}
	return false;
}

// Whatever they say has to be in the protocol
static void told(struct model *m){
	struct xwm_msg_header h;
	size_t at = 0;
	while(m->in_size - at >= sizeof(h)){
		memcpy(&h, m->in + at, sizeof(h));
		if(h.payload_length > 1024) failed("it said something that's too long");
		if(m->in_size - at - sizeof(h) < h.payload_length) break;
		size_t wanted = 0;
		switch(h.msg_type){
			case XWM_MSG_ATTACH_ACK: wanted = sizeof(struct xwm_attach_ack); m->answered = true; break;
			case XWM_MSG_VIEWER_FEATURES: wanted = sizeof(struct xwm_viewer_features); break;
			case XWM_MSG_VIEWER_OUTPUT: wanted = sizeof(struct xwm_viewer_output) + sizeof(struct xwm_viewer_output_fractional); break;
			case XWM_MSG_INPUT_KEY: wanted = sizeof(struct xwm_input_key); break;
			case XWM_MSG_POPUP_PLACED: wanted = sizeof(struct xwm_popup_placed); break;
			case XWM_MSG_SURFACE_CONFIGURE: wanted = sizeof(struct xwm_surface_configure); break;
			case XWM_MSG_SURFACE_CLOSE:
				wanted = sizeof(struct xwm_surface_close);
				if(m->version < 28 && !m->damaged) failed("it asked a session that's too old to close a window");
				closes_seen++;
				break;
			case XWM_MSG_INPUT_PTR: {
				struct xwm_input_ptr p;
				memcpy(&p, m->in + at + sizeof(h), sizeof(p));
				wanted = sizeof(p) + ((p.event_type == XWM_PTR_SCROLL) ? sizeof(struct xwm_ptr_scroll) : 0);
				break;
			}
			default: failed("it said something that isn't for a session");
		}
		if(h.payload_length != wanted) failed("it said something with the wrong length");
		if(!m->answered) failed("it said something before it answered");
		messages_seen++;
		at += sizeof(h) + h.payload_length;
	}
	m->in_size -= at;
	memmove(m->in, m->in + at, m->in_size);
}

unsigned launched = 0;

// (a name's as good as its number here)
static u32 asked = 0, waited_for = 0, gave = 0; // (the last of those waits)
u32 auth_try_user(const char *name, const char *pass, u32 *wait){
	const bool right = strcmp(pass, "right") == 0;
	*wait = (!right && one_in(3)) ? between(1, 30) : 0;
	gave = *wait;
	asked++;
	return right ? atoi(name) : 0;
}

static u32 logged_in[SCREENS + 1]; // who the console's been told has (0: nobody since it asked)
static bool locked_known[SCREENS + 1]; // what the console's been told
static u32 locks_seen = 0, unlocks = 0;

void console_say(void *packet, size_t size){
	const graphics_locked *gl = packet;
	const graphics_login *in = packet;
	if(size == sizeof(*in) && in->header.type == GRAPHICS_LOGIN){
		if(in->header.data_length != size - sizeof(in->header) || in->user > 3 || in->name[0] != (in->user == 0 ? '\0' : (char)('0' + in->user))) failed("the console was told that someone odd logged in");
		logged_in[in->screen] = in->user;
		locked_known[in->screen] = locked_known[in->screen] && in->user != 0;
		return;
	}
	if(size != sizeof(*gl) || gl->header.type != GRAPHICS_LOCKED || gl->header.data_length != size - sizeof(gl->header)) failed("the console was told something odd");
	locked_known[gl->screen] = gl->locked;
	locks_seen += gl->locked;
}

bool auth_get_lock_time(u32 user, u32 *seconds){
	*seconds = (user == 3) ? 0 : 5 * user; // (the third never is, by itself)
	return true;
}

bool program_ask(const char *name, u32 user){
	(void)name;
	if(user < 1 || user > 3) failed("a program was started for nobody");
	launched++;
	return true;
}

bool ipc_reply(cap_id cap, void *message, size_t size, cap_id *transfer, size_t transfer_max){
	const graphics_packet *p = message;
	struct model *m = model_of(cap.id);
	(void)transfer;
	(void)transfer_max;
	if(size != sizeof(*p) + p->data_length) failed("a packet has the wrong length");
	if(m == NULL){
		if(cap.id < 1 || cap.id > SCREENS) failed("it's talking to someone who's gone");
		if(p->type == GRAPHICS_SHOW){
			const graphics_show_packet *show = message;
			if(busy[cap.id - 1]) failed("a screen was drawn on before it was ready");
			for(u32 i = 0; i < show->count; i++){
				if(show->rect[i].x + show->rect[i].width > WIDTH || show->rect[i].y + show->rect[i].height > HEIGHT) failed("it's off the screen");
			}
			busy[cap.id - 1] = true;
		}
	}else if(p->type == GRAPHICS_SHARED){
		if(!m->asked) failed("it wants to share memory, and wasn't asked");
		m->shared = graphics_shared_memory(message);
	}else if(p->type == GRAPHICS_DATA){
		if(++m->waiting > GRAPHICS_DATA_WAITING) failed("a session has too many packets");
		if(m->in_size + p->data_length > sizeof(m->in)) failed("too much to say");
		memcpy(m->in + m->in_size, (const u8 *)message + sizeof(*p), p->data_length);
		m->in_size += p->data_length;
		told(m);
	}
	return true;
}

// ---- The sessions ----
static u8 out[8 * 1024 * 1024];
static size_t out_size;

static void add(const void *data, size_t size){
	if(size > sizeof(out) - out_size) failed("the test's too large");
	memcpy(out + out_size, data, size);
	out_size += size;
}

static void add_header(u32 type, size_t length){
	const struct xwm_msg_header h = { type, length };
	add(&h, sizeof(h));
}

static void add_message(u32 type, const void *payload, size_t size){
	add_header(type, size);
	add(payload, size);
}

// Send what's been added, in pieces
static void send_out(struct model *m){
	static union {
		graphics_data packet;
		u8 room[sizeof(graphics_data) + GRAPHICS_DATA_MAX];
	} p;
	for(size_t at = 0; at < out_size && m->cap != 0;){
		if(m->shared != NULL && !one_in(3)){
			const size_t some = one_in(3) ? between(0, 20) : between(1, GRAPHICS_SLOT_SIZE), length = (some < out_size - at) ? some : out_size - at;
			u8 *slot = m->shared + m->slot * GRAPHICS_SLOT_SIZE;
			graphics_data *d = malloc(sizeof(graphics_data_shared));
			const graphics_data_shared s = { { GRAPHICS_DATA_SHARED, sizeof(s) - sizeof(s.header) }, m->slot, length };
			memcpy(d, &s, sizeof(s));
			memcpy(slot, out + at, length);
			session_packet(session_find((cap_id){ m->cap }), d, sizeof(s));
			if(m->cap != 0 && session_find((cap_id){ m->cap })->shared != NULL) memset(slot, 0x55, length); // (it's ours again)
			free(d);
			m->slot = (m->slot + 1) % GRAPHICS_SLOTS;
			at += length;
			slots_used++;
			sessions_check();
			continue;
		}
		size_t size = one_in(3) ? between(0, 20) : between(1, GRAPHICS_DATA_MAX);
		size = (size < out_size - at) ? size : out_size - at;
		p.packet.header = (graphics_packet){ GRAPHICS_DATA, size };
		memcpy(p.packet.data, out + at, size);
		at += size;
		session_packet(session_find((cap_id){ m->cap }), &p.packet, sizeof(p.packet.header) + size);
		sessions_check();
	}
	out_size = 0;
}

static struct xwm_rect some_rect(u32 width, u32 height){
	const int x = between(0, width - 1), y = between(0, height - 1);
	return (struct xwm_rect){ x, y, between(1, width - x), between(1, height - y) };
}

static void add_pixels(struct model *m, u32 id, struct xwm_rect r, u32 format){
	for(int j = r.y; j < r.y + r.h; j++){
		draw_colour row[512];
		for(int i = 0; i < r.w; i++){
			row[i] = (format == 1 || one_in(2)) ? 0xFF000000 | (u32)rand() >> 7 : 0;
		}
		add(row, r.w * sizeof(row[0]));
		memcpy(m->window[id].pixels + j * m->window[id].width + r.x, row, r.w * sizeof(row[0]));
	}
}

static bool spoil = false; // is this the session that gets things wrong ?

static void add_frame(struct model *m, u32 id){
	const bool whole = m->window[id].pixels == NULL || one_in(4);
	struct xwm_frame f = { .surface_id = id, .format = id % 2, .buffer_scale = 1 };
	struct xwm_rect rects[5];
	if(whole){
		m->window[id].width = between(1, 400);
		m->window[id].height = between(1, 300);
		free(m->window[id].pixels);
		m->window[id].pixels = calloc(m->window[id].width * m->window[id].height, sizeof(draw_colour));
	}
	f.width = m->window[id].width;
	f.height = m->window[id].height;
	if(whole && one_in(2)){ // in bands
		f.encoding = XWM_FRAME_BAND;
		f.num_rects = 1;
		for(u32 y = 0; y < f.height;){
			const u32 rows = between(1, f.height - y);
			const struct xwm_rect r = { 0, y, f.width, rows };
			f.pixel_data_bytes = r.w * r.h * 4;
			add_header(XWM_MSG_FRAME, sizeof(f) + sizeof(r) + f.pixel_data_bytes);
			add(&f, sizeof(f));
			add(&r, sizeof(r));
			add_pixels(m, id, r, f.format);
			y += rows;
		}
		return;
	}
	f.num_rects = whole ? 0 : between(1, 5);
	for(u32 i = 0; i < f.num_rects; i++){
		rects[i] = some_rect(f.width, f.height);
		f.pixel_data_bytes += rects[i].w * rects[i].h * 4;
	}
	f.pixel_data_bytes += whole ? f.width * f.height * 4 : 0;
	struct xwm_rect sent[5];
	memcpy(sent, rects, sizeof(sent));
	if(spoil && !whole && one_in(4)){ // (the number of pixels is still right)
		struct xwm_rect *r = &sent[between(0, f.num_rects - 1)];
		if(one_in(2)) r->x += between(1, one_in(2) ? 400 : 0xFFFF);
		else r->y += between(1, one_in(2) ? 300 : 0xFFFF);
		m->damaged = true;
	}
	add_header(XWM_MSG_FRAME, sizeof(f) + f.num_rects * sizeof(rects[0]) + f.pixel_data_bytes);
	add(&f, sizeof(f));
	add(sent, f.num_rects * sizeof(sent[0]));
	if(whole) add_pixels(m, id, (struct xwm_rect){ 0, 0, f.width, f.height }, f.format);
	for(u32 i = 0; i < f.num_rects; i++) add_pixels(m, id, rects[i], f.format);
}

static void add_something(struct model *m){
	const u32 id = between(1, IDS), type = between(0, 15);
	if(!m->window[id].there){
		const bool part = id > 3;
		const struct xwm_surface_new w = {
			.surface_id = id, .role = part ? XWM_SURFACE_ROLE_POPUP : XWM_SURFACE_ROLE_TOPLEVEL, .parent_id = part ? between(1, IDS) : 0,
			.popup_x = between(-50, 200), .popup_y = between(-50, 200),
		};
		add_message(XWM_MSG_SURFACE_NEW, &w, sizeof(w));
		m->window[id].there = true;
		m->window[id].pixels = NULL;
		return;
	}
	switch(type){
		case 0: {
			const struct xwm_surface_del d = { id };
			add_message(XWM_MSG_SURFACE_DEL, &d, sizeof(d));
			free(m->window[id].pixels);
			m->window[id].there = false;
			m->window[id].pixels = NULL;
			break;
		}
		case 1: {
			struct xwm_surface_title t = { .surface_id = id };
			for(size_t i = 0; i < sizeof(t.title); i++) t.title[i] = rand(); // (it mightn't end)
			add_message(XWM_MSG_SURFACE_TITLE, &t, sizeof(t));
			break;
		}
		case 2: {
			const struct xwm_popup_position p = { id, rand() - rand(), between(-100, 100) };
			add_message(XWM_MSG_POPUP_POSITION, &p, sizeof(p));
			break;
		}
		case 3: {
			const struct xwm_popup_place p = { .surface_id = id, .token = rand() };
			add_message(XWM_MSG_POPUP_PLACE, &p, sizeof(p));
			break;
		}
		case 4: {
			const struct xwm_surface_geometry g = { id, between(-20, 20), between(-20, 20), between(0, 300), one_in(9) ? rand() : between(0, 300) };
			add_message(XWM_MSG_SURFACE_GEOMETRY, &g, sizeof(g));
			break;
		}
		case 5: {
			const struct xwm_surface_size_limits l = { id, rand() - rand(), between(-9, 100), rand() - rand(), between(-9, 300) };
			add_message(XWM_MSG_SURFACE_SIZE_LIMITS, &l, sizeof(l));
			break;
		}
		case 6: {
			const struct xwm_surface_decoration d = { id, between(1, 2) };
			add_message(XWM_MSG_SURFACE_DECORATION, &d, sizeof(d));
			break;
		}
		case 7: {
			struct {
				struct xwm_surface_input_region region;
				struct xwm_region_rect rect[60];
			} __attribute__((packed)) r = { .region = { id, one_in(3) ? XWM_INPUT_REGION_ALL : 0, between(0, 60) } };
			for(int i = 0; i < 60; i++) r.rect[i] = (struct xwm_region_rect){ one_in(9) ? rand() : between(0, 100), between(0, 100), between(0, 100), between(0, 100) };
			add_message(XWM_MSG_SURFACE_INPUT_REGION, &r, sizeof(r.region) + r.region.num_rects * sizeof(r.rect[0]));
			break;
		}
		case 8: {
			static const u32 types[] = { XWM_MSG_SURFACE_MOVE, XWM_MSG_SURFACE_MAXIMIZE, XWM_MSG_SURFACE_UNMAXIMIZE };
			add_message(types[between(0, 2)], &id, sizeof(id));
			break;
		}
		case 9: {
			const struct xwm_surface_resize r = { id, rand() };
			add_message(XWM_MSG_SURFACE_RESIZE, &r, sizeof(r));
			break;
		}
		case 11: {
			const struct xwm_surface_fullscreen f = { id, between(0, 1) };
			add_message(XWM_MSG_SURFACE_FULLSCREEN, &f, sizeof(f));
			break;
		}
		case 10: { // something that's newer than us
			static const u8 nothing[5000];
			add_message(between(0x70, 0x90), nothing, between(0, sizeof(nothing)));
			break;
		}
		default: add_frame(m, id);
	}
}

// Is what's in its windows what it said ?
static void check(const struct model *m, u32 user){
	const struct session *n = session_find((cap_id){ m->cap });
	if(n == NULL || n->user != user) failed("a session isn't there");
	for(u32 id = 1; id <= IDS; id++){
		const struct window *w = window_find(n, id);
		if((w != NULL) != m->window[id].there) failed("a window is there and shouldn't be, or isn't");
		if(w != NULL && (w->picture.pixels != NULL) != (m->window[id].pixels != NULL)) failed("only one has a picture");
		if(w != NULL && w->picture.pixels != NULL){
			if(w->picture.width != m->window[id].width || w->picture.height != m->window[id].height) failed("a window's size is wrong");
			if(memcmp(w->picture.pixels, m->window[id].pixels, (size_t)w->picture.width * w->picture.height * 4) != 0) failed("a window's pixels are wrong");
			frames_checked++;
		}
	}
}

static void session_step(int i){
	struct model *m = &models[i];
	const u32 user = 1 + i % 2;
	if(m->cap == 0){
		for(u32 id = 1; id <= IDS; id++) free(m->window[id].pixels);
		memset(m, 0, sizeof(*m));
		m->cap = next_cap++;
		session_add((cap_id){ m->cap }, user);
	}
	if(!m->hello){
		const struct xwm_hello h = { .version = between(27, XWM_PROTOCOL_VERSION + 3), .session_name = "test", .min_version = 10 };
		add_message(XWM_MSG_HELLO, &h, sizeof(h));
		m->hello = true;
		m->version = h.version;
	}
	spoil = i == SESSIONS - 1;
	if(!m->asked && one_in(10)){
		graphics_data *d = malloc(sizeof(graphics_packet));
		d->header = (graphics_packet){ GRAPHICS_SHARE, 0 };
		m->asked = true;
		session_packet(session_find((cap_id){ m->cap }), d, sizeof(d->header));
		free(d);
	}
	if(spoil && one_in(40)){ // it's outside of the memory, or there isn't any
		graphics_data *d = malloc(sizeof(graphics_data_shared));
		const bool far = one_in(2);
		const graphics_data_shared s = { { GRAPHICS_DATA_SHARED, sizeof(s) - sizeof(s.header) }, far ? GRAPHICS_SLOTS + rand() % 9 : 0, far ? 4 : GRAPHICS_SLOT_SIZE + 1 };
		memcpy(d, &s, sizeof(s));
		m->damaged = true;
		session_packet(session_find((cap_id){ m->cap }), d, sizeof(s));
		free(d);
		if(!session_find((cap_id){ m->cap })->bad) failed("it takes what isn't in the memory");
		sessions_check();
		out_size = 0;
		return;
	}
	for(int times = between(1, 6); times > 0; times--) add_something(m);
	if(i == SESSIONS - 1 && one_in(4)){ // this one gets it wrong
		m->damaged = true;
		for(int times = between(1, 8); times > 0; times--){
			const size_t at = one_in(2) ? rand() % out_size : (size_t)between(0, 60) % out_size;
			out[at] = one_in(3) ? 0xFF : rand();
		}
		if(one_in(4)) out_size = rand() % out_size;
	}
	send_out(m);
	if(m->cap != 0 && !m->damaged) check(m, user);
	if(one_in(200) && m->cap != 0){ // it ends by itself
		m->damaged = true;
		session_gone(session_find((cap_id){ m->cap }));
	}
}

// ---- Someone who's using it ----
static void type(struct screen *s, struct seat *seat, u8 key, char value, u32 masks){
	console_keypress k = { .keymasks = masks, .key = key, .value = value, .state = CONSOLE_KEY_PRESSED };
	seat_key(s, seat, &k);
	k.state = CONSOLE_KEY_RELEASED;
	k.value = 0;
	seat_key(s, seat, &k);
}

static void point(struct screen *s, struct seat *seat, int x, int y, u32 buttons){
	const console_pointer p = { .buttons = buttons, .x = x - seat->x, .y = y - seat->y };
	seat_pointer(s, seat, &p);
}

// At a character of the box that's open (columns, and half rows). Sometimes what's there is left alone first
static u32 clicks = 0;
static void click(struct screen *s, struct seat *seat, int column, int half_row){
	const struct rect r = box_rect(s, seat);
	const int x = r.x + column * s->font->width + 2, y = r.y + half_row * s->font->height / 2 + 2;
	point(s, seat, x, y, 0);
	if(one_in(3)){
		const struct login *login = seat->login;
		const struct leaving *leaving = seat->leaving;
		const u32 user = seat_user(s, seat);
		point(s, seat, x, y, 1);
		point(s, seat, x, r.y + r.height + 5, 1);
		point(s, seat, x, r.y + r.height + 5, 0);
		if(seat->login != login || seat->leaving != leaving || seat_user(s, seat) != user) failed("a button was let go of somewhere else, and did something");
	}
	point(s, seat, x, y, 1);
	point(s, seat, x, y, 0);
	clicks++;
}

static u32 logins = 0;

static void password(struct screen *s, struct seat *seat, const char *pass){
	if(gave != 0){ // (the last one was wrong, and it said that there's to be a wait)
		const u32 before = asked;
		type(s, seat, KEY_ENTER, '\n', 0);
		if(asked != before) failed("auth was asked before it's time");
		time_is += gave * 100;
		logins_count_down();
		waited_for++;
	}
	gave = 0;
	for(const char *c = pass; *c != '\0'; c++) type(s, seat, KEY_A, *c, 0);
	type(s, seat, KEY_ENTER, '\n', 0);
}

// Finish with whatever box is open. false: it's still locked
static bool close_box(struct screen *s, struct seat *seat){
	while(seat_has_box(seat)){
		if(seat->id == 1 && seat->login != NULL && !login_unlocks(seat)){ // (the login screen's doesn't close)
			type(s, seat, KEY_ESCAPE, 27, 0);
			if(seat->login == NULL || s->user != 0) failed("the login screen can be closed");
			return false;
		}
		if(!login_unlocks(seat)){
			type(s, seat, KEY_ESCAPE, 27, 0);
			locks_update();
			continue;
		}
		const u32 user = seat_user(s, seat);
		type(s, seat, KEY_ESCAPE, 27, 0);
		for(int i = 0; i < 2; i++) type(s, seat, KEY_TAB, 0, 0); // (to the button, and back)
		time_is += 3000; // (this one could still have had to wait)
		logins_count_down();
		gave = 0;
		password(s, seat, "wrong");
		if(!screen_locked(s, user) || !login_unlocks(seat)) failed("the wrong password unlocked it");
		if(one_in(3)) return false;
		for(int i = one_in(3) ? 2 : 0; i > 0; i--) password(s, seat, "wrong");
		password(s, seat, "right");
		if(screen_locked(s, user) || seat_has_box(seat)) failed("the right password didn't unlock it");
		unlocks++;
	}
	return true;
}

static u32 guests = 0;

static int count_windows(const struct screen *s, u32 user){
	int count = 0;
	for(const struct window *w = window_front(s, user); w != NULL; w = window_behind(s, user, w)) count++;
	return count;
}

// Those that can be asked to
static int can_close(const struct screen *s, u32 user){
	int count = 0;
	for(const struct window *w = window_front(s, user); w != NULL; w = window_behind(s, user, w)) count += w->session->version >= 28;
	return count;
}

// Would they still be there without this seat ?
static bool has_another(const struct screen *s, const struct seat *seat, u32 user){
	bool has = s->user == user && seat->id != 1;
	for(const struct seat *each = s->seats; each != NULL; each = each->next) has = has || (each != seat && each->user == user);
	return has;
}

// Whoever's at a seat logs out, and says what happens to their windows
static u32 kept = 0, cancelled = 0, waits = 0, waited = 0;
static void log_out(struct screen *s, struct seat *seat){
	const u32 user = seat_user(s, seat);
	const int had = count_windows(s, user);
	const bool stays = has_another(s, seat, user), asks = had > 0 && !stays, was = logout_waits(seat);
	const console_keypress alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_PRESSED }, no_alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_RELEASED };
	seat_key(s, seat, &alt);
	type(s, seat, KEY_F1 + 5, 0, CONSOLE_KP_ALT);
	seat_key(s, seat, &no_alt);
	if(was){
		if(logout_waits(seat) || seat_user(s, seat) != user) failed("they can't change their mind");
		return;
	}
	if(logout_asks(seat) != asks) failed("it didn't ask about someone's windows, or they haven't got any");
	int chosen = 0;
	for(int i = asks ? between(0, 4) : 0; i > 0; i--){
		const bool left = one_in(3);
		type(s, seat, left ? KEY_LEFT : one_in(2) ? KEY_RIGHT : KEY_TAB, 0, 0);
		chosen = (chosen + (left ? 2 : 1)) % 3;
	}
	const u32 closes = closes_seen;
	if(asks && one_in(2)){
		static const int at[] = { 5, 22, 35 }; // (each of the buttons)
		chosen = between(0, 2);
		click(s, seat, at[chosen], 7);
	}else if(asks){
		type(s, seat, KEY_ENTER, '\n', 0);
	}
	if(logout_asks(seat)) failed("it's still asking");
	if(chosen == 0){
		if(seat->user != 0 || (seat->id == 1 && (s->user != 0 || logged_in[s->id] != 0))) failed("they're still logged in");
		if(screen_has(s, user) != stays || count_windows(s, user) != had || closes_seen != closes) failed("their windows closed, or they're still there");
		kept += had > 0;
	}else{
		if(seat_user(s, seat) != user || seat->focus != window_front(s, user)) failed("they aren't logged in any more, or don't have their window");
		if(logout_waits(seat) != (chosen == 1)) failed("it's waiting for their windows, or it isn't");
		cancelled += chosen == 2;
		waits += chosen == 1;
	}
}

// Those who wait are still there until their windows aren't
static void check_waits(void){
	u32 before[SCREENS + 1][4] = { { 0 } };
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next) before[s->id][seat->id] = logout_waits(seat) ? seat_user(s, seat) : 0;
	}
	logouts_check();
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			const u32 user = before[s->id][seat->id];
			if(user == 0 || logout_waits(seat)){
				if(user != 0 && can_close(s, user) == 0) failed("all of their windows have closed, and they're still there");
				continue;
			}
			if(seat->user != 0 || (seat->id == 1 && s->user != 0)) failed("they're still logged in, or someone else is");
			if(can_close(s, user) != 0) failed("they've been logged out with windows that haven't closed");
			waited++;
		}
	}
}

// Someone else wants a seat that's locked for the screen's user, or that has just gone away
static void lock_it(struct screen *s, struct seat *seat){
	const console_keypress alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_PRESSED }, no_alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_RELEASED };
	const u32 user = seat_user(s, seat);
	if(!seat_has_box(seat)){
		seat_key(s, seat, &alt);
		type(s, seat, KEY_F1 + 7, 0, CONSOLE_KP_ALT);
		seat_key(s, seat, &no_alt);
		if(user == 0 && seat_has_box(seat)) failed("nobody locked it");
		if(user != 0 && (!screen_locked(s, user) || !login_unlocks(seat))) failed("it can't be locked");
		return;
	}
	if(!login_unlocks(seat)) return;
	const int had = count_windows(s, user);
	const bool stays = has_another(s, seat, user);
	if(one_in(2)){
		type(s, seat, KEY_F1 + 5, 0, CONSOLE_KP_ALT);
	}else if(one_in(2)){
		click(s, seat, 40, 10);
		if(s->shown && seat->buttons != 0) failed("the button's still held");
	}else{
		type(s, seat, KEY_ESCAPE, 27, 0); // (it could be on the button already)
		type(s, seat, KEY_TAB, 0, 0);
		type(s, seat, KEY_A, 'x', 0);
		if(!login_unlocks(seat)) failed("something other than Enter pressed a button");
		type(s, seat, KEY_ENTER, '\n', 0);
	}
	logouts_check();
	locks_update();
	if(login_unlocks(seat) || seat->login == NULL || seat->user != 0 || seat->focus != NULL) failed("someone else can't log in there");
	if(seat->id == 1 && (s->user != 0 || logged_in[s->id] != 0)) failed("whoever locked it is still logged in, or the console doesn't know");
	if(count_windows(s, user) != had) failed("someone else closed their windows");
	if(stays != screen_has(s, user) || (stays && !screen_locked(s, user))) failed("someone else unlocked it at another seat");
	if(one_in(2)){
		const char other = (user == 1) ? '2' : '1';
		if(seat->id == 1) type(s, seat, KEY_ESCAPE, 27, 0);
		type(s, seat, KEY_A, other, 0);
		type(s, seat, KEY_ENTER, '\n', 0);
		gave = 0;
		password(s, seat, "right");
		if(seat_user(s, seat) != (u32)other - '0' || stays != screen_has(s, user) || (stays && !screen_locked(s, user))) failed("someone else didn't log in while it was locked");
		guests++;
	}
}

// Someone logs in at the login screen, or gets it wrong
static u32 first_logins = 0;
static void log_in_first(struct screen *s, struct seat *seat){
	const char user = between('1', '3');
	const bool right = one_in(2);
	logged_in[s->id] = 0;
	type(s, seat, KEY_ESCAPE, 27, 0);
	if(one_in(2) && (s->joined & GRAPHICS_HAS_KEYBOARD)){ // with the mouse, and the password first
		click(s, seat, 20, 7);
		for(const char *c = right ? "right" : "wrong"; *c != '\0'; c++) type(s, seat, KEY_A, *c, 0);
		click(s, seat, 42, 10);
		if(s->user != 0 || logged_in[s->id] != 0) failed("someone without a name logged in");
		if(one_in(2)) click(s, seat, 3, 4);
		type(s, seat, KEY_A, user, 0);
		click(s, seat, 42, 10);
	}else{
		type(s, seat, KEY_A, user, 0);
		type(s, seat, KEY_ENTER, '\n', 0);
		gave = 0;
		password(s, seat, right ? "right" : "wrong");
	}
	if(s->user != (right ? (u32)user - '0' : 0) || logged_in[s->id] != s->user) failed("the login screen let the wrong one in, or the console doesn't know");
	if(right != (seat->login == NULL)) failed("the login screen's still there, or it's gone");
	if(right && seat->focus != window_front(s, s->user)) failed("they haven't got their window");
	first_logins += right;
}

// Someone logs in at one, or gets it wrong, or whoever was there has finished
static void log_in(struct screen *s, struct seat *seat){
	const console_keypress alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_PRESSED }, no_alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_RELEASED };
	const u32 before = seat_user(s, seat);
	const bool was = seat->user != 0;
	if(seat->id == 1 && s->user == 0 && seat->login != NULL){
		log_in_first(s, seat);
		return;
	}
	if(!close_box(s, seat)) return;
	if(seat->id == 1 || was){
		log_out(s, seat);
		return;
	}
	seat_key(s, seat, &alt);
	type(s, seat, KEY_F1 + 5, 0, CONSOLE_KP_ALT);
	seat_key(s, seat, &no_alt);
	if(seat->login == NULL || seat->focus != NULL) failed("there's nowhere to log in");
	const char user = between('1', '3');
	const bool right = one_in(2);
	if(one_in(4)){ // more than there's room for
		for(int i = 0; i < 100; i++) type(s, seat, KEY_A, 'x', 0);
		for(int i = 0; i < 100; i++) type(s, seat, KEY_BACKSPACE, '\b', 0);
	}
	type(s, seat, KEY_A, user, 0);
	type(s, seat, KEY_ENTER, '\n', 0);
	for(const char *c = right ? "right" : "wrong"; *c != '\0'; c++) type(s, seat, KEY_A, *c, 0);
	if(one_in(3)) return; // (they've gone to get coffee)
	type(s, seat, KEY_ENTER, '\n', 0);
	if(right != (seat->login == NULL)) failed("the wrong password was right, or the right one wrong");
	if(seat_user(s, seat) != (right ? (u32)user - '0' : before)) failed("someone else is logged in");
	logins += right;
}

// ---- Sharing ----
static struct shared_window { // what someone's said
	u32 screen, cap, id, owner, user;
} said[200];
static int said_count = 0;
static u32 used_shared = 0;

static int find_said(const struct screen *s, const struct window *w, u32 user){
	int i = 0;
	while(i < said_count && !(said[i].screen == s->id && said[i].cap == w->session->cap.id && said[i].id == w->id && said[i].user == user)) i++;
	return i;
}

static void share_it(struct screen *s, struct seat *seat){
	const console_keypress alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_PRESSED }, no_alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_RELEASED };
	if(!close_box(s, seat)) return;
	struct window *w = seat->focus;
	const u32 owner = seat_user(s, seat);
	seat_key(s, seat, &alt);
	type(s, seat, KEY_F1 + 6, 0, CONSOLE_KP_ALT);
	seat_key(s, seat, &no_alt);
	if((seat->sharing != NULL) != (w != NULL && w->session->user == owner)) failed("someone can share another's window, or can't share their own");
	if(seat->sharing == NULL) return;
	u32 others[8];
	int count = 0;
	for(int i = 0; screen_user(s, i) != 0; i++) if(screen_user(s, i) != owner) others[count++] = screen_user(s, i);
	int at = 0;
	for(int i = between(0, 3); i > 0; i--){
		const bool down = one_in(2);
		type(s, seat, down ? KEY_DOWN : KEY_UP, 0, 0);
		at = (down && at + 1 < count) ? at + 1 : (!down && at > 0) ? at - 1 : at;
	}
	const bool before = count > 0 && window_is_shared(s, w, others[at]);
	type(s, seat, KEY_SPACE, ' ', 0);
	if(count > 0){
		const int i = find_said(s, w, others[at]);
		if(before && i == said_count) failed("a window was shared that nobody said could be");
		if(window_is_shared(s, w, others[at]) == before) failed("sharing didn't do what was asked");
		if(i < said_count) said[i] = said[--said_count]; // (it could be about an older window with that number)
		if(!before) said[said_count++] = (struct shared_window){ s->id, w->session->cap.id, w->id, owner, others[at] };
	}
	if(!one_in(3)){
		type(s, seat, KEY_ENTER, '\n', 0);
		if(seat_has_box(seat) || seat->focus != w) failed("closing the box didn't go back to the window");
	}
}

static bool can_use(const struct screen *s, struct window *w, u32 user){
	if(w == NULL || w->session->user == user) return true;
	const struct window *all = window_whole(w);
	used_shared++;
	return all != NULL && find_said(s, all, user) < said_count;
}

// Those that have been forgotten since
static void check_said(void){
	for(int i = said_count - 1; i >= 0; i--){
		const struct screen *s = screen_find(said[i].screen);
		const struct session *n = session_find((cap_id){ said[i].cap });
		if(!screen_has(s, said[i].user) || !screen_has(s, said[i].owner) || n == NULL || window_find(n, said[i].id) == NULL) said[i] = said[--said_count];
	}
}

// Is one that has all of the screen in the middle of it, with nothing around it ? And does what's drawn have all that changed ?
static u32 full_seen = 0;
static void check_full(void){
	static draw_colour screen[WIDTH * HEIGHT];
	const draw_picture on = { screen, WIDTH, HEIGHT, WIDTH };
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		const struct window *w = window_front(s, EVERYONE);
		if(w == NULL || w->space != space_screen) continue;
		const struct rect g = window_geometry(w);
		if(w->x < 0 || w->y < 0 || (g.width <= WIDTH && 2 * w->x + g.width != WIDTH && 2 * w->x + g.width != WIDTH - 1)) failed("a window isn't in the middle");
		if(window_has_frame(w) || window_close_box(s, w).width != 0) failed("a window with all of the screen has a title");
		if(!s->shown || !one_in(20)) continue;
		bool others = false;
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next) others |= seat_has_box(seat) || rect_has(seat_pointer_rect(seat), 0, HEIGHT - 1);
		desktop_draw(s, &on, 0, 0);
		int x, y;
		if(!others && !desktop_has_bar(s) && window_place(w, &x, &y) && y + (int)w->picture.height < HEIGHT && screen[(HEIGHT - 1) * WIDTH] != DRAW_RGB(0, 0, 0)){
			bool part = false; // (one of its menus could be there)
			for(const struct window *each = w->session->windows; each != NULL; each = each->next) part |= each->parent != 0;
			if(!part) failed("something's below a window that has all of the screen");
		}
		full_seen++;
	}
}

// Nobody sees what's locked, but what others were let use while its owner's away
static u32 seen_locked = 0;
static void check_locks(void){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		if(s->used && s->locked != locked_known[s->id]) failed("the console doesn't know if it's locked");
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(!screen_locked(s, seat_user(s, seat))){
				if(login_unlocks(seat)) failed("a seat that isn't locked wants a password");
				continue;
			}
			if(seat->login == NULL) failed("a seat that's locked doesn't want a password");
			if(seat->focus != NULL || seat->over != NULL || seat->drag != NULL || seat->closing != NULL || seat->sharing != NULL || logout_asks(seat)) failed("a locked seat can do something");
		}
		for(struct window *w = window_front(s, EVERYONE); w != NULL; w = window_behind(s, EVERYONE, w)){
			bool can = !screen_locked(s, w->session->user);
			for(int i = 0; !can && screen_user(s, i) != 0; i++){
				const u32 user = screen_user(s, i);
				can = user != w->session->user && !screen_locked(s, user) && find_said(s, w, user) < said_count;
				seen_locked += can;
			}
			if(!can) failed("a window can be seen while it's locked");
		}
	}
}

// A seat that nobody has logged in to can't use, see or start anything, whoever else is there
static u32 nobodies = 0;
static void check_nobody(struct screen *s, const struct seat *seat){
	if(seat->focus != NULL || seat->over != NULL || seat->drag != NULL || seat->closing != NULL || seat->sharing != NULL) failed("nobody can use a window");
	if(window_front(s, 0) != NULL || screen_has(s, 0) || screen_locked(s, 0)) failed("nobody is someone");
	for(struct window *w = window_front(s, EVERYONE); w != NULL; w = window_behind(s, EVERYONE, w)){
		if(window_lets(s, w, 0)) failed("nobody can use a window that's there");
		nobodies++;
	}
	bool others = false;
	for(const struct seat *each = s->seats; each != NULL; each = each->next) others |= each->user != 0;
	if(s->user == 0 && (screen_user(s, 0) != 0) != others) failed("those who are at other seats aren't known");
	if(s->user == 0 && !others && window_front(s, EVERYONE) != NULL) failed("there are windows, and nobody's there");
}

// Is everyone only using their own ? (And are they shown to someone ?)
static void check_users(void){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			const u32 user = seat_user(s, seat);
			if(user == 0) check_nobody(s, seat);
			if(seat_has_box(seat) && (seat->focus != NULL || seat->over != NULL || seat->pressed != 0)) failed("a program gets what's typed to log in");
			if(!can_use(s, seat->focus, user)) failed("someone's keys are for another's window");
			if(!can_use(s, seat->over, user)) failed("someone's mouse is in another's window");
			if(!can_use(s, seat->drag, user) || !can_use(s, seat->closing, user)) failed("someone's moving another's window");
			if(seat->id == 1 && seat->user != 0) failed("the first seat isn't the console's user's");
		}
	}
}

// With alt and F11, and back again
static void full_it(struct screen *s, struct seat *seat){
	const console_keypress alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_PRESSED }, no_alt = { .key = KEY_LEFT_ALT, .state = CONSOLE_KEY_RELEASED };
	const struct window *w = window_whole(seat->focus);
	if(w == NULL) return;
	const struct window before = *w;
	seat_key(s, seat, &alt);
	type(s, seat, KEY_F1 + 10, 0, CONSOLE_KP_ALT);
	if((w->space == space_screen) == (before.space == space_screen)) failed("alt and F11 didn't do anything");
	if(before.space != space_screen && one_in(2)){
		type(s, seat, KEY_F1 + 10, 0, CONSOLE_KP_ALT);
		if(w->space != before.space || (w->space == space_own && (w->x != before.x || w->y != before.y))) failed("a window isn't back where it was");
	}
	seat_key(s, seat, &no_alt);
}

static void console_step(void){
	struct screen *s = screen_find(between(1, SCREENS));
	if(one_in(60)){
		screen_leave(s); // (the console has it)
		return;
	}
	if(!s->shown){
		graphics_enter e = { .screen = s->id, .user = one_in(4) ? 0 : between(1, 3), .locked = one_in(4) };
		e.name[0] = '0' + e.user;
		locked_known[s->id] = e.locked && e.user != 0;
		screen_enter(s, &e);
		if(one_in(3)) screen_joined(s, between(0, 3));
		return;
	}
	if(one_in(200)) seat_state(s, between(1, 3), between(GRAPHICS_SEAT_WAITING, GRAPHICS_SEAT_GONE));
	struct seat *seat = seat_find(s, between(1, 3));
	locks_update(); // (it could be new)
	if(one_in(30)){ // the front window's close box, which is too small to be found by chance
		const struct window *w = window_front(s, seat_user(s, seat));
		const struct rect box = (w != NULL) ? window_close_box(s, w) : (struct rect){ 0, 0, 0, 0 };
		if(box.width != 0){
			console_pointer p = { .x = box.x + box.width / 2 - seat->x, .y = box.y + box.height / 2 - seat->y };
			seat_pointer(s, seat, &p);
			p = (console_pointer){ .buttons = 1 };
			seat_pointer(s, seat, &p);
			if(one_in(2)) seat_pointer(s, seat, &(console_pointer){ .buttons = 0 });
		}
		return;
	}
	if(one_in(300)) log_in(s, seat);
	if(one_in(100)) share_it(s, seat);
	if(one_in(400)) lock_it(s, seat);
	if(one_in(200) && !seat_has_box(seat)) full_it(s, seat);
	if(one_in(200)) close_box(s, seat);
	if(one_in(3)){
		const console_keypress k = { .keymasks = rand() & 0x3F, .key = one_in(2) ? between(0xE0, 0xE7) : between(0, 0x65), .state = between(0, 2) };
		seat_key(s, seat, &k);
	}else{
		const console_pointer p = {
			.buttons = one_in(2) ? seat->buttons : (u32)between(0, 7) | (one_in(20) ? (u32)rand() : 0),
			.x = one_in(50) ? rand() - rand() : between(-90, 90), .y = one_in(50) ? rand() - rand() : between(-90, 90),
			.wheel = one_in(9) ? rand() - rand() : 0, .sideways = one_in(9) ? 120 : 0,
		};
		seat_pointer(s, seat, &p);
	}
}

static void other_step(void){
	for(u32 i = 0; i < SCREENS; i++){
		if(busy[i] && one_in(2)){
			busy[i] = false;
			screen_done(screen_find(i + 1));
		}
	}
	for(int i = 0; i < SESSIONS; i++){
		struct model *m = &models[i];
		while(m->cap != 0 && m->waiting > 0 && !one_in(5)){
			graphics_packet taken = { GRAPHICS_TAKEN, 0 };
			graphics_data *p = malloc(sizeof(taken));
			memcpy(p, &taken, sizeof(taken));
			m->waiting--;
			session_packet(session_find((cap_id){ m->cap }), p, sizeof(taken));
			free(p);
		}
	}
}

int main(int argc, char **argv){
	if(argc != 3) return 2;
	srand(atoi(argv[1]));
	for(u32 i = 0; i < SCREENS; i++){
		const graphics_screen gs = { .screen = i + 1, .width = WIDTH, .height = HEIGHT };
		screen_add(&gs, (cap_id){ i + 1 });
	}
	for(int time = 0; time < atoi(argv[2]); time++){
		if(one_in(4)) session_step(between(0, SESSIONS - 1));
		else console_step();
		other_step();
		if(one_in(20)) locks_check_time();
		if(one_in(50)) login_clock((time_t)time * 7919);
		check_waits();
		locks_update();
		seats_look();
		sessions_check();
		check_said();
		check_users();
		check_locks();
		check_full();
		screens_draw();
	}
	for(int i = 0; i < SESSIONS; i++) if(models[i].cap != 0){
		models[i].damaged = true;
		session_gone(session_find((cap_id){ models[i].cap }));
	}
	for(int i = 0; i < 64; i++) if(shared[i].cap != 0 && !shared[i].screen) failed("some memory's still shared");
	if(slots_used == 0) failed("nothing went through shared memory");
	if(closes_seen == 0 || logins == 0 || launched == 0 || used_shared == 0) failed("no window was asked to close or shared, or nobody logged in");
	if(locks_seen == 0 || unlocks == 0 || guests == 0 || seen_locked == 0) failed("nothing was locked, or unlocked, or used while someone else was away");
	if(waited_for == 0) failed("nobody had to wait");
	if(clicks == 0) failed("nobody clicked on a button");
	if(first_logins == 0) failed("nobody used the login screen");
	if(kept == 0 || cancelled == 0 || waits == 0 || waited == 0) failed("nobody logged out in each of the ways that there are");
	if(nobodies == 0) failed("nobody was ever at a seat while someone else had windows there");
	if(full_seen == 0) failed("no window had all of the screen");
	printf("GE: PASS (%u of their windows were right, and it said %u things to them, %u of those to close one)\n",
		(unsigned)frames_checked, (unsigned)messages_seen, (unsigned)closes_seen);
	return 0;
}
