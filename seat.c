//              ---- seat.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// A keyboard and mouse that someone uses together. Where the pointer is and what's held belong to it, not to the screen, as
// there could be several at one screen

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"

#include "con/keys.h"
#include "loader/start.h"

#include "session.h"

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

draw_colour seat_colour(const struct seat *seat){
	static const draw_colour colours[] = {
		DRAW_RGB(0x1E, 0x82, 0x6E), DRAW_RGB(0xB8, 0x60, 0x18), DRAW_RGB(0x78, 0x48, 0xA8), DRAW_RGB(0xA8, 0x30, 0x50),
		DRAW_RGB(0x28, 0x68, 0xB8), DRAW_RGB(0x70, 0x78, 0x18), DRAW_RGB(0x90, 0x50, 0x38), DRAW_RGB(0x50, 0x70, 0x80),
	};
	return colours[(seat->id - 1) % (sizeof(colours) / sizeof(colours[0]))];
}

// The nearest from 0 to size - 1
static int nearest(int value, int size){
	return (value < 0) ? 0 : (value >= size) ? size - 1 : value;
}

// The nearest that's no more than this in either direction
static int within(int value, int most){
	return (value < -most) ? -most : (value > most) ? most : value;
}

static bool has_bit(const u8 *bits, u8 key){
	return bits[key / 8] >> (key % 8) & 1;
}

static void set_bit(u8 *bits, u8 key, bool to){
	const u8 bit = 1 << (key % 8);
	bits[key / 8] = to ? (bits[key / 8] | bit) : (bits[key / 8] & ~bit);
}

static u32 now_ms(void){
	u64 now = 0;
	get_time(&now);
	return now * 10;
}

// ---- Our own windows ----
bool seat_has_box(const struct seat *seat){
	return seat->login != NULL || seat->sharing != NULL || logout_asks(seat);
}

static void box_key(struct screen *s, struct seat *seat, const console_keypress *key){
	if(seat->login != NULL){
		login_key(s, seat, key);
	}else if(logout_asks(seat)){
		logout_key(s, seat, key);
	}else{
		share_key(s, seat, key);
	}
}

static void box_press(struct screen *s, struct seat *seat){
	if(seat->login != NULL){
		login_press(s, seat);
	}else if(logout_asks(seat)){
		logout_press(s, seat);
	}
}

static void box_release(struct screen *s, struct seat *seat){
	if(seat->login != NULL){
		login_release(s, seat);
	}else if(logout_asks(seat)){
		logout_release(s, seat);
	}
}

// ---- Its keyboard ----
// Which keys that change the others are held, as the session's keymap has them
static u32 modifiers(const struct seat *seat){
	enum { shift = 0x01, ctrl = 0x04, alt = 0x08, super = 0x40 };
	static const u8 each[8] = { ctrl, shift, alt, super, ctrl, shift, alt, super }; // (from KEY_LEFT_CTRL)
	u32 result = 0;
	for(int i = 0; i < 8; i++){
		result |= has_bit(seat->held, KEY_LEFT_CTRL + i) ? each[i] : 0;
	}
	return result;
}

static void say_key(const struct seat *seat, u32 key, bool pressed){
	enum { lock = 0x02, num_lock = 0x10 };
	const struct xwm_input_key m = {
		.surface_id = seat->focus->id,
		.time_ms = now_ms(),
		.key = key,
		.state = pressed,
		.mods_depressed = modifiers(seat),
		.mods_locked = ((seat->locks & CONSOLE_KP_CAPS_LOCK) ? lock : 0) | ((seat->locks & CONSOLE_KP_NUM_LOCK) ? num_lock : 0),
	};
	session_say(seat->focus->session, XWM_MSG_INPUT_KEY, &m, sizeof(m), false);
}

// Its window won't hear when they are
static void let_go(struct seat *seat){
	for(int key = 0; key < 256; key++){
		if(has_bit(seat->sent, key)){
			say_key(seat, evdev_key(key), false);
		}
	}
	memset(seat->sent, 0, sizeof(seat->sent));
	const struct xwm_input_key none = { .surface_id = seat->focus->id, .time_ms = now_ms(), .key = XWM_KEY_MODIFIERS_ONLY };
	session_say(seat->focus->session, XWM_MSG_INPUT_KEY, &none, sizeof(none), false);
}

static bool has_focus(const struct window *w){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(seat->focus == w){
				return true;
			}
		}
	}
	return false;
}

static void set_focus(struct seat *seat, struct window *w){
	struct window *old = seat->focus;
	w = seat_has_box(seat) ? NULL : w; // (they're typing something else)
	if(old == w){
		return;
	}
	if(old != NULL){
		let_go(seat);
		seat->focus = NULL;
		if(!has_focus(old)){
			window_active(old, false);
		}
		window_changed(old); // (its frame has the colour of whoever's using it)
	}
	seat->focus = w;
	if(w != NULL){
		window_active(w, true);
		window_changed(w);
		say_key(seat, XWM_KEY_MODIFIERS_ONLY, false);
	}
}

// Someone else wants to use this one, or whoever that was has finished
static void change_user(struct screen *s, struct seat *seat){
	if(logout_waits(seat)){
		logout_close(s, seat); // (they've changed their mind)
		return;
	}
	if(seat->user != 0 || seat->id == 1){
		logout_ask(s, seat);
	}else{
		login_open(s, seat, false);
	}
	if(seat_has_box(seat)){
		seat_leave(s, seat);
		set_focus(seat, NULL);
	}
}

// Someone wants to say who can use the window that they're in. (That's only up to whoever's it is)
static void share(struct screen *s, struct seat *seat){
	struct window *w = window_whole(seat->focus);
	if(w == NULL || w->session->user != seat_user(s, seat)){
		return;
	}
	share_open(s, seat, w);
	if(seat->sharing != NULL){
		seat_leave(s, seat);
		set_focus(seat, NULL);
	}
}

void seat_logout(struct screen *s, struct seat *seat){
	logout_close(s, seat);
	if(seat->id == 1){ // (that's the console's user)
		char name[sizeof(s->name)];
		memcpy(name, s->name, sizeof(name));
		screen_logout(s, name);
	}else{
		seat_user_is(s, seat, 0, "");
	}
}

void seat_locked(struct screen *s, struct seat *seat){
	seat_leave(s, seat);
	set_focus(seat, NULL);
}

void seat_box_done(struct screen *s, struct seat *seat){
	struct window *w = share_window(seat);
	login_close(s, seat);
	share_close(s, seat);
	if(logout_asks(seat)){
		logout_close(s, seat);
	}
	set_focus(seat, (w != NULL) ? w : window_front(s, seat_user(s, seat)));
}

void seat_key(struct screen *s, struct seat *seat, const console_keypress *key){
	const u32 locks = key->keymasks & (CONSOLE_KP_CAPS_LOCK | CONSOLE_KP_NUM_LOCK), before = modifiers(seat);
	const bool pressed = key->state == CONSOLE_KEY_PRESSED, again = key->state == CONSOLE_KEY_AGAIN;
	seat_used(seat);
	if(seat->login == NULL && screen_locked(s, seat_user(s, seat))){
		return; // (there wasn't enough memory to ask for the password)
	}
	if(again && seat_has_box(seat)){
		box_key(s, seat, key);
		return;
	}
	if(again || (!pressed && !has_bit(seat->held, key->key))){
		return; // (programs do that by themselves. Or it was pressed when the console had the screen, so it wasn't for us)
	}
	set_bit(seat->held, key->key, pressed);
	const bool changed = locks != seat->locks || modifiers(seat) != before;
	seat->locks = locks;
	seat->turn = pressed ? ++s->turn : seat->turn;
	if(seat_has_box(seat)){
		if(changed){
			screen_damage(s, box_rect(s, seat)); // (it can say that caps lock is on)
		}
		if(pressed){
			box_key(s, seat, key);
		}
		return;
	}
	if(pressed && key->key == KEY_F1 + 5 && (modifiers(seat) & (1 << 3))){ // alt and F6
		change_user(s, seat);
		return;
	}
	if(pressed && key->key == KEY_F1 + 6 && (modifiers(seat) & (1 << 3))){ // alt and F7
		share(s, seat);
		return;
	}
	if(pressed && key->key == KEY_F1 + 7 && (modifiers(seat) & (1 << 3))){ // alt and F8
		lock_user(s, seat_user(s, seat));
		return;
	}
	if(pressed && key->key == KEY_F1 + 10 && (modifiers(seat) & (1 << 3))){ // alt and F11: all of the screen, or not any more
		struct window *w = window_whole(seat->focus);
		if(w != NULL){
			window_raise(w);
			window_fill(s, w, (w->space == space_screen) ? w->space_before : space_screen);
		}
		return;
	}
	if(pressed && key->key == KEY_TAB && (has_bit(seat->held, KEY_LEFT_ALT) || has_bit(seat->held, KEY_RIGHT_ALT))){
		struct window *w = window_back(s, EVERYONE); // alt and tab: the last one that they can use is in front now
		while(w != NULL && !window_lets(s, w, seat_user(s, seat))){
			w = window_before(s, EVERYONE, w);
		}
		if(w != NULL){
			window_raise(w);
			set_focus(seat, w);
		}
		return;
	}
	if(pressed && key->key == KEY_F1 + 1 && (modifiers(seat) & (1 << 3))){ // alt and F2: a window to start a program with
		// (a program of nobody's would be the system's)
		if(seat_user(s, seat) != 0 && !program_ask("launcher", seat_user(s, seat))){
			printf("GE: couldn't start the launcher\n");
		}
		return;
	}
	if(seat->focus == NULL){
		return;
	}
	if(evdev_key(key->key) != 0 && (pressed || has_bit(seat->sent, key->key))){
		set_bit(seat->sent, key->key, pressed);
		say_key(seat, evdev_key(key->key), pressed);
	}
	if(changed){
		say_key(seat, XWM_KEY_MODIFIERS_ONLY, false);
	}
}

// ---- Its mouse ----
static struct xwm_input_ptr pointer_message(const struct seat *seat, u32 event){
	int x, y;
	window_place(seat->over, &x, &y);
	return (struct xwm_input_ptr){
		.surface_id = seat->over->id,
		.time_ms = now_ms(),
		.event_type = event,
		.x = within(seat->x - x, 1 << 22) * 256, // (it has 8 bits after the point. Menus on menus can be a long way off)
		.y = within(seat->y - y, 1 << 22) * 256,
	};
}

static void say_pointer(const struct seat *seat, u32 event){
	const struct xwm_input_ptr m = pointer_message(seat, event);
	session_say(seat->over->session, XWM_MSG_INPUT_PTR, &m, sizeof(m), event == XWM_PTR_MOTION);
}

static void say_button(struct seat *seat, int button, bool pressed){
	static const u16 numbers[] = { 0x110, 0x111, 0x112, 0x113, 0x114 }; // (Linux's: left, right, middle, side, extra)
	if(button < (int)(sizeof(numbers) / sizeof(numbers[0]))){
		struct xwm_input_ptr m = pointer_message(seat, XWM_PTR_BUTTON);
		m.button = numbers[button];
		m.button_state = pressed;
		seat->pressed = pressed ? (seat->pressed | 1u << button) : (seat->pressed & ~(1u << button));
		session_say(seat->over->session, XWM_MSG_INPUT_PTR, &m, sizeof(m), false);
	}
}

static void say_wheel(const struct seat *seat, const console_pointer *pointer){
	struct {
		struct xwm_input_ptr pointer;
		struct xwm_ptr_scroll scroll;
	} __attribute__((packed)) m = { .pointer = pointer_message(seat, XWM_PTR_SCROLL), .scroll.flags = XWM_SCROLL_HAS_SOURCE };
	const s32 turned[2] = { -within(pointer->wheel, 12000), within(pointer->sideways, 12000) };
	for(int i = 0; i < 2; i++){ // (down is more, to them. Each step of a wheel is 120, and 15 of what they scroll by)
		if(turned[i] != 0){
			m.scroll.flags |= (XWM_SCROLL_VALUE | XWM_SCROLL_VALUE120) << i;
			m.scroll.value120[i] = turned[i];
			m.scroll.value[i] = turned[i] * 15 * 256 / 120;
		}
	}
	session_say(seat->over->session, XWM_MSG_INPUT_PTR, &m, sizeof(m), false);
}

// Only windows of whoever's at this seat are any use to it, and those that others let them use
static struct window *ours(const struct screen *s, const struct seat *seat, struct window *w){
	return (w != NULL && window_lets(s, w, seat_user(s, seat))) ? w : NULL;
}

// What is it in now ?
static void look(const struct screen *s, struct seat *seat, bool moved){
	const struct hit hit = window_at(s, seat->x, seat->y);
	const bool inside = seat->drag == NULL && seat->closing == NULL && !seat_has_box(seat) && hit.part == hit_inside;
	struct window *w = (seat->pressed != 0) ? seat->over : inside ? ours(s, seat, hit.window) : NULL;
	if(w == seat->over){
		if(moved && w != NULL){
			say_pointer(seat, XWM_PTR_MOTION);
		}
		return;
	}
	if(seat->over != NULL){
		say_pointer(seat, XWM_PTR_LEAVE);
	}
	seat->over = w;
	if(w != NULL){
		say_pointer(seat, XWM_PTR_ENTER);
	}
}

static void release_all(struct seat *seat){
	for(int i = 0; seat->pressed != 0; i++){
		if(seat->pressed >> i & 1){
			say_button(seat, i, false);
		}
	}
}

// (from where the button was pressed: a program could ask for it a while after that)
static void drag_start(struct seat *seat, struct window *w, u32 edges){
	const struct rect g = window_geometry(w);
	if(w->space != space_own){
		return;
	}
	release_all(seat);
	seat->drag = w;
	seat->drag_edges = edges;
	seat->drag_x = seat->press_x;
	seat->drag_y = seat->press_y;
	seat->drag_from = (struct rect){ w->x, w->y, g.width, g.height };
	if(edges != 0){
		w->hold_right = edges & EDGE_LEFT;
		w->hold_bottom = edges & EDGE_TOP;
		w->resizing = true;
	}
}

static void drag(struct seat *seat){
	const struct rect from = seat->drag_from;
	const int x = seat->x - seat->drag_x, y = seat->y - seat->drag_y;
	const u32 edges = seat->drag_edges;
	if(edges == 0){
		window_move(seat->drag, from.x + x, from.y + y);
	}else{
		window_resize(seat->drag,
			from.width + ((edges & EDGE_RIGHT) ? x : (edges & EDGE_LEFT) ? -x : 0),
			from.height + ((edges & EDGE_BOTTOM) ? y : (edges & EDGE_TOP) ? -y : 0));
	}
}

static void drag_end(struct seat *seat){
	struct window *w = seat->drag;
	seat->drag = NULL;
	if(w != NULL && w->resizing){
		w->resizing = false;
		window_configure(w);
	}
}

// The button that pressed a close box isn't any more. (Moving away from it first is a way not to)
static void close_end(const struct screen *s, struct seat *seat){
	struct window *w = seat->closing;
	const struct hit hit = window_at(s, seat->x, seat->y);
	seat->closing = NULL;
	if(w != NULL && hit.window == w && hit.part == hit_close){
		window_close(w);
	}
}

static void press(struct screen *s, struct seat *seat, int button){
	if(seat_has_box(seat)){
		if(button == 0){
			box_press(s, seat);
		}
		return;
	}
	const struct hit hit = window_at(s, seat->x, seat->y);
	const bool alt = has_bit(seat->held, KEY_LEFT_ALT);
	struct window *w = window_whole(ours(s, seat, hit.window));
	if(seat->drag != NULL || seat->closing != NULL){
		return;
	}
	if(seat->pressed != 0){ // (it's all for the window that the first was in)
		say_button(seat, button, true);
		return;
	}
	if(w == NULL){
		return;
	}
	seat->press_x = seat->x;
	seat->press_y = seat->y;
	window_raise(w);
	set_focus(seat, w);
	if(button == 0 && hit.part == hit_close){
		seat->closing = w;
	}else if(button == 0 && (hit.part == hit_title || (alt && hit.part == hit_inside))){
		drag_start(seat, w, 0);
	}else if(button == 0 && hit.part == hit_edge){
		drag_start(seat, w, hit.edges);
	}else if(seat->over != NULL){
		say_button(seat, button, true);
	}
}

void seat_pointer(struct screen *s, struct seat *seat, const console_pointer *pointer){
	const u32 changed = pointer->buttons ^ seat->buttons, pressed = changed & pointer->buttons;
	const struct rect before = seat_pointer_rect(seat);
	seat_used(seat);
	seat->buttons = pointer->buttons;
	// (each is only a little, but the sum has to fit)
	const int x = nearest(seat->x + within(pointer->x, s->width), s->width);
	const int y = nearest(seat->y + within(pointer->y, s->height), s->height);
	const bool moved = x != seat->x || y != seat->y;
	if(moved){
		seat->x = x;
		seat->y = y;
		screen_damage(s, before);
		screen_damage(s, seat_pointer_rect(seat));
		if(seat->drag != NULL && seat->drag->space == space_own){
			drag(seat);
		}
	}
	look(s, seat, moved);
	if(pressed != 0){
		seat->turn = ++s->turn;
		printf("GE: button %u at %i, %i on screen %u\n", (unsigned)__builtin_ctz(pressed) + 1, x, y, (unsigned)s->id);
	}
	for(int i = 0; i < 32; i++){
		if(!(changed >> i & 1)){
			continue;
		}
		if(pressed >> i & 1){
			press(s, seat, i);
		}else if(seat->pressed >> i & 1){
			say_button(seat, i, false);
		}else if(i == 0){
			drag_end(seat);
			close_end(s, seat);
			box_release(s, seat); // (last, as it could be someone else's seat then)
		}
	}
	if((pointer->wheel != 0 || pointer->sideways != 0) && seat->over != NULL){
		say_wheel(seat, pointer);
	}
}

// ---- When it's something else that changes ----
// It could be using something that isn't shared with it any more
static void check(struct screen *s, struct seat *seat){
	if(seat->over != NULL && ours(s, seat, seat->over) == NULL){
		release_all(seat);
		say_pointer(seat, XWM_PTR_LEAVE);
		seat->over = NULL;
	}
	if(ours(s, seat, seat->drag) == NULL || seat->drag->space != space_own){ // (or it's as large as the screen now)
		drag_end(seat);
	}
	seat->closing = ours(s, seat, seat->closing);
	if(seat->focus != NULL && ours(s, seat, seat->focus) == NULL){
		set_focus(seat, window_front(s, seat_user(s, seat)));
	}
	if(seat->sharing != NULL && share_window(seat)->session->user != seat_user(s, seat)){
		share_close(s, seat);
		set_focus(seat, window_front(s, seat_user(s, seat)));
	}
}

void seats_look(void){
	windows_check_shares();
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			check(s, seat);
		}
		for(struct seat *seat = s->seats; seat != NULL && s->shown; seat = seat->next){
			look(s, seat, false);
		}
	}
}

u32 seat_user(const struct screen *s, const struct seat *seat){
	return (seat->user != 0) ? seat->user : s->user;
}

void seat_user_is(struct screen *s, struct seat *seat, u32 user, const char *name){
	seat_leave(s, seat);
	set_focus(seat, NULL);
	seat->user = user;
	seat->locked = false;
	seat_used(seat);
	memmove(seat->name, name, strlen(name) + 1); // (it could be its own)
	set_focus(seat, window_front(s, seat_user(s, seat)));
	sessions_output(seat_user(s, seat), s->width, s->height);
	windows_fit(s, seat_user(s, seat));
	screen_damage_all(s); // (whose windows there are, and what's in the bar)
	if(user != 0){
		printf("GE: seat %u on screen %u is for '%s'\n", (unsigned)seat->id, (unsigned)s->id, name);
	}
}

void seats_enter(struct screen *s, bool same){
	for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if((!same && seat->user == 0) || seat->focus == NULL){
			set_focus(seat, window_front(s, seat_user(s, seat)));
		}
	}
}

void seat_leave(struct screen *s, struct seat *seat){
	(void)s;
	release_all(seat);
	drag_end(seat);
	seat->closing = NULL;
	if(seat->over != NULL){
		say_pointer(seat, XWM_PTR_LEAVE);
		seat->over = NULL;
	}
	seat->buttons = 0;
	memset(seat->held, 0, sizeof(seat->held));
	if(seat->focus != NULL){
		let_go(seat);
	}
}

void seat_state(struct screen *s, u32 id, u32 state){
	struct seat *seat = seat_find(s, id);
	if(seat == NULL){
		return;
	}
	seat->waiting = state == GRAPHICS_SEAT_WAITING;
	if(state == GRAPHICS_SEAT_GONE && id != 1){
		struct seat **at = &s->seats;
		seat_leave(s, seat);
		set_focus(seat, NULL);
		login_close(s, seat);
		share_close(s, seat);
		logout_close(s, seat);
		while(*at != seat){
			at = &(*at)->next;
		}
		*at = seat->next;
		free(seat);
	}
	screen_damage_all(s); // (its pointer, and what the bar says)
}

void seats_forget(const struct window *w){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(seat->over == w){
				seat->over = NULL;
				seat->pressed = 0;
			}
			if(seat->drag == w){
				seat->drag = NULL;
			}
			if(seat->closing == w){
				seat->closing = NULL;
			}
			if(share_window(seat) == w){
				share_close(s, seat);
				set_focus(seat, window_front(s, seat_user(s, seat)));
			}
			if(seat->focus == w){
				seat->focus = NULL;
				memset(seat->sent, 0, sizeof(seat->sent));
				set_focus(seat, window_front(s, seat_user(s, seat)));
			}
		}
	}
}

void seats_new_window(struct window *w){
	for(struct screen *s = NULL; (s = screen_of_user(s, w->session->user)) != NULL;){
		const struct seat *last = NULL; // (it's most likely what the last to do something was waiting for, and others could be typing)
		for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(seat_user(s, seat) == w->session->user && (last == NULL || seat->turn > last->turn)){
				last = seat;
			}
		}
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if(seat == last || (seat->focus == NULL && seat_user(s, seat) == w->session->user)){
				set_focus(seat, w);
			}
		}
	}
}

void seats_drag(struct window *w, u32 edges){
	for(struct screen *s = NULL; (s = screen_of_user(s, w->session->user)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			if((seat->pressed & 1) && window_whole(seat->over) == w){
				drag_start(seat, w, edges);
				if(seat->drag != NULL){
					drag(seat); // (as far as it's been moved already)
				}
				return;
			}
		}
	}
}

struct rect seat_pointer_rect(const struct seat *seat){
	return (struct rect){ seat->x, seat->y, ARROW_WIDTH, ARROW_HEIGHT };
}

void seat_draw(const struct seat *seat, const draw_picture *on, int at_x, int at_y){
	const int x = seat->x - at_x, y = seat->y - at_y;
	if(x >= (int)on->width || y >= (int)on->height || x + ARROW_WIDTH <= 0 || y + ARROW_HEIGHT <= 0){
		return;
	}
	const draw_colour inside = (seat->id == 1) ? DRAW_RGB(255, 255, 255) : seat_colour(seat);
	for(int j = 0; j < ARROW_HEIGHT; j++){
		for(int i = 0; arrow[j][i] != '\0'; i++){
			if(arrow[j][i] != ' '){
				draw_fill(on, x + i, y + j, 1, 1, (arrow[j][i] == 'X') ? DRAW_RGB(0, 0, 0) : inside);
			}
		}
	}
}
