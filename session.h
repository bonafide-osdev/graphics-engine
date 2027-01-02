//              ---- session.h ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Sessions and their windows

#ifndef session_h
#define session_h

#include "graphics/xwm.h"
#include "ge.h"

#define SESSION_PIXELS (64 * 1024 * 1024) // the most memory for a session's windows
#define SESSION_WINDOWS 256 // the most of those (menus are too)
#define SESSION_OUT 16384 // the most that can wait to be sent to it
#define READER_KEEP 512 // the most of any message that's kept, but for a frame

// ---- reader.c: taking what a session says apart ----
// A message can come in any number of pieces, and a frame's pixels go straight to the window as they come
struct reader {
	enum { reading_header, reading_message, reading_rects, reading_pixels, reading_nothing } reading;
	struct xwm_msg_header header;
	size_t got; // of whichever part it is
	u32 left; // of the message after that part
	u8 message[READER_KEEP];
	struct xwm_frame frame;
	struct xwm_rect *rects; // (the last frame's too)
	u32 rect; // which one's pixels are next
	size_t row, in_row; // and where in it (in_row's bytes)
	const draw_picture *to;
};

struct session;

// false: it isn't what a session should say. (data can be memory that it still has, and changes)
bool reader_take(struct session *n, const u8 *data, size_t size);
void reader_free(struct reader *r);

// ---- session.c ----
struct session {
	struct session *next;
	cap_id cap;
	u32 user;
	bool bad; // it's to be dropped
	bool attached; // it knows that we're here
	u32 version; // of the protocol, that we both know
	int width, height; // the screen that it's been told about
	struct reader reader;
	bool asked; // it's asked to share memory
	cap_id shared_cap;
	const u8 *shared; // (NULL: we don't)
	int waiting; // how many packets it hasn't taken yet
	u8 out[SESSION_OUT]; // what else there is to send
	size_t out_length;
	size_t last_at; // where the last message in that starts
	bool can_replace; // that one
	struct window *windows; // in the order that it made them
	int window_count, placed;
	size_t pixels; // how much memory they have
};

struct session *session_find(cap_id cap);
void session_add(cap_id cap, u32 user);
void session_gone(struct session *n);
void session_packet(struct session *n, const graphics_data *p, size_t size);
// Drop those that are bad
void sessions_check(void);
// This one is. (Returns false)
bool session_bad(struct session *n, const char *why);
bool session_hello(struct session *n, const struct xwm_hello *hello);
// Send it a message. replace: if the last one hasn't gone yet, and was the same but for what it says, it's not needed
void session_say(struct session *n, u32 type, const void *payload, u32 length, bool replace);
// Its user's looking at a screen of this size
void session_output(struct session *n, int width, int height);
void sessions_output(u32 user, int width, int height);

// ---- windows.c ----
// A window, or something that goes with one (a menu, or a part of it that the program draws by itself)
struct window {
	struct window *next; // of the session's
	struct window *behind; // the next one back, for all of the sessions (but not for a part)
	struct session *session;
	u32 id; // the session's
	u32 parent; // whose part it is (0: it's a window)
	int x, y; // where its geometry is on the desktop. (A part: where its picture is on its parent's)
	draw_picture picture; // (pixels is NULL until there's something to show)
	draw_picture next_picture; // one of another size, until all of it has come
	u32 next_rows; // how much has
	bool see_through, next_see_through;
	bool has_geometry, has_next_geometry; // (the next's from its next picture)
	struct rect geometry, next_geometry; // the part of the picture that's the window (not its shadow)
	bool has_input;
	struct rect input; // the part that takes the mouse, if it isn't all of it
	int least_width, least_height, most_width, most_height; // (0: any)
	bool framed; // it wants us to draw its title, and its edges
	char title[64];
	bool active; // someone's keys are for it
	int want_width, want_height; // the last size that we asked for (0: it's whatever it wants)
	bool resizing;
	enum window_space {
		space_own, // whatever size it is (this is 0)
		space_room, // as large as the screen has room for
		space_screen, // and without a title, or the bar at the bottom
	} space, space_before; // (what it goes back to after space_screen)
	struct rect small; // where it was when it was space_own
	bool hold_right, hold_bottom; // which edges stay where they are when its size changes
	struct share { // who else can use it, and at which screen
		u32 screen, user;
	} shares[8];
	int share_count;
};

// What a session's messages do. false: it can't say that. (Those with a size have at least that much)
bool window_message(struct session *n, u32 type, const u8 *message, size_t size, u32 whole);
// Where do this frame's pixels go ? to: NULL if they aren't wanted
bool window_frame(struct session *n, const struct xwm_frame *f, const struct xwm_rect *rects, const draw_picture **to);
// They've all come
void window_frame_done(struct session *n, const struct xwm_frame *f, const struct xwm_rect *rects);
void windows_gone(struct session *n);

#define DESKTOP_BACKGROUND DRAW_RGB(0x2B, 0x4C, 0x6F)
#define WINDOW_EDGE 4 // how wide its edges are
#define WINDOW_CORNER 16 // and how much of the ends of those are for both directions

// The front one of this user's (NULL: they have none), and the next. (EVERYONE: any that this screen shows)
#define EVERYONE 0xFFFFFFFF // (not 0, which is nobody: they have no windows, and can't use any)
struct window *window_front(const struct screen *s, u32 user);
struct window *window_behind(const struct screen *s, u32 user, const struct window *w);
// The other way: the one at the back, and the next before that
struct window *window_back(const struct screen *s, u32 user);
struct window *window_before(const struct screen *s, u32 user, const struct window *w);
void window_raise(struct window *w);
// Where its picture is on the desktop. false: it isn't shown
bool window_place(const struct window *w, int *x, int *y);
struct rect window_geometry(const struct window *w);
// All that we draw of it: its picture, and the frame
struct rect window_outside(const struct screen *s, const struct window *w);
int window_title_height(const struct screen *s);
// Where its close box is, at the end of its title (with no size if it hasn't got one)
// Do we draw its title, and its edges, now ?
bool window_has_frame(const struct window *w);
struct rect window_close_box(const struct screen *s, const struct window *w);
void window_move(struct window *w, int x, int y);
// Ask it to have this size
void window_resize(struct window *w, int width, int height);
// Ask it to close: it might not, or might ask something first
void window_close(struct window *w);
bool window_can_close(const struct window *w); // its session knows what that is
void window_active(struct window *w, bool active);
// Say how it is now, after any of those that it has to be told about
void window_configure(struct window *w);
// s: where someone's asked for it (NULL: its user's first screen)
void window_fill(const struct screen *s, struct window *w, enum window_space space);
// This user's here now, so those that are as large as the screen have to be as large as this one
void windows_fit(const struct screen *s, u32 user);
void window_changed(const struct window *w);
struct window *window_find(const struct session *n, u32 id);

// The window that this is a part of (NULL: that's gone)
struct window *window_whole(struct window *w);
// Can this user use it, at this screen ? It's theirs, or whoever's it is has said so. (And it isn't locked for them)
bool window_lets(const struct screen *s, struct window *w, u32 user);
// Has it been shared with them there ? (They could still be locked)
bool window_is_shared(const struct screen *s, struct window *w, u32 user);
void window_share(const struct screen *s, struct window *w, u32 user, bool use);
// Forget those where either has logged out
void windows_check_shares(void);

#define EDGE_TOP 1
#define EDGE_BOTTOM 2
#define EDGE_LEFT 4
#define EDGE_RIGHT 8

// What's at this place on the screen ?
struct hit {
	struct window *window; // (NULL: nothing)
	enum { hit_inside, hit_title, hit_close, hit_edge } part;
	u32 edges; // (hit_edge) which. (EDGE_*, as xdg_toplevel has them)
};
struct hit window_at(const struct screen *s, int x, int y);

// ---- seat.c ----
// This window's gone
void seats_forget(const struct window *w);
// There's a new one, so keys are for that
void seats_new_window(struct window *w);
// A session asked for its window to be moved, or resized, with the mouse
void seats_drag(struct window *w, u32 edges);

// ---- evdev.c ----
// Linux's number for a key (0: it hasn't got one)
u32 evdev_key(u8 key);

#endif
