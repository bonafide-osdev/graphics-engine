//              ---- main.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The graphics engine shows windows. The console lends it screens, keyboards and mice (see graphics/engine.h)

#include <pthread.h>

#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"

#include "session.h"

// Any of the packets that auth, the console or a screen's driver sends
union packet {
	graphics_packet header; // (auth's is the same)
	graphics_screen screen;
	graphics_enter enter;
	graphics_leave leave;
	graphics_key key;
	graphics_pointer pointer;
	graphics_seat seat;
	graphics_lock lock;
	graphics_joined joined;
	graphics_show_packet show;
	graphics_data data;
	u8 room[sizeof(graphics_data) + GRAPHICS_DATA_MAX];
	struct {
		auth_packet header;
		auth_service_cap client;
	} auth;
};

static cap_id the_console = { CAP_ALL };

void console_say(void *packet, size_t size){
	if(the_console.id != CAP_ALL && !ipc_reply(the_console, packet, size, NULL, 0)){
		printf("GE: couldn't talk to the console\n");
	}
}

// Only the system can be the console, as whoever is sees all of the keys. A user's program is a session
static void client_add(const auth_service_cap *client){
	if(client->user != 0){
		session_add(client->cap, client->user);
		return;
	}
	if(the_console.id != CAP_ALL){
		cap_destroy(the_console);
	}
	the_console = client->cap;
}

static void from_console(const union packet *p, size_t size, cap_id cap){
	const u32 type = p->header.type;
	if(size == sizeof(p->screen) && type == GRAPHICS_SCREEN && cap.id != 0){
		screen_add(&p->screen, cap);
		return;
	}
	if(size == sizeof(p->lock) && type == GRAPHICS_LOCK){
		for(struct screen *each = NULL; (each = screen_next(each)) != NULL;){
			lock_user(each, p->lock.user);
		}
		return;
	}
	// (the rest all say which screen it is after the header)
	struct screen *s = (size >= sizeof(p->leave)) ? screen_find(p->leave.screen) : NULL;
	struct seat *seat;
	if(s == NULL){
		printf("GE: the console said 0x%x about a screen that there isn't\n", (unsigned)type);
	}else if(size == sizeof(p->enter) && type == GRAPHICS_ENTER){
		screen_enter(s, &p->enter);
	}else if(size == sizeof(p->leave) && type == GRAPHICS_LEAVE){
		screen_leave(s);
	}else if(size == sizeof(p->joined) && type == GRAPHICS_JOINED){
		screen_joined(s, p->joined.what);
	}else if(size == sizeof(p->key) && type == GRAPHICS_KEY && (seat = seat_find(s, p->key.seat)) != NULL){
		seat_key(s, seat, &p->key.key);
	}else if(size == sizeof(p->pointer) && type == GRAPHICS_POINTER && (seat = seat_find(s, p->pointer.seat)) != NULL){
		seat_pointer(s, seat, &p->pointer.pointer);
	}else if(size == sizeof(p->seat) && type == GRAPHICS_SEAT){
		seat_state(s, p->seat.seat, p->seat.state);
	}else{
		printf("GE: not sure how to handle 0x%x (%u bytes)\n", (unsigned)type, (unsigned)size);
	}
}

static void handle_message(cap_id from, const union packet *p, size_t size, cap_id cap){
	struct screen *s = screen_of_driver(from);
	struct session *n = session_find(from);
	if(from.id == auth_get_cap().id){
		if(size == sizeof(p->auth) && p->header.type == AUTH_SERVICE_CAP){
			client_add(&p->auth.client);
		}
	}else if(from.id == the_console.id){
		from_console(p, size, cap);
	}else if(s != NULL && size == sizeof(p->show) && p->header.type == GRAPHICS_SHOW){
		screen_done(s);
	}else if(n != NULL){
		session_packet(n, &p->data, size);
	}
}

static void cap_gone(cap_id cap){
	struct screen *s = screen_of_driver(cap);
	struct session *n = session_find(cap);
	if(s != NULL){
		screen_driver_gone(s); // (the console says if it's back)
	}else if(n != NULL){
		session_gone(n);
	}else if(cap.id == the_console.id){
		printf("GE: the console has gone\n");
		cap_destroy(cap);
		the_console.id = CAP_ALL;
	}
}

// What anything could need
static void after(void){
	// (some can come while we wait for something else from auth, and have to be known before they say anything)
	for(auth_service_cap kept; auth_kept_client(&kept);){
		client_add(&kept);
	}
	logouts_check();
	locks_update();
	seats_look();
	sessions_check(); // (last, as any of those could have found that one's gone)
	screens_draw();
}

// ---- Time ----
// A thread sends us a message now and then, so that what's been left can be locked, and for the clock
#define TICK 1000 // (ms)
static cap_id ticks[2]; // (ours, and the thread's)

static void *send_ticks(void *unused){
	(void)unused;
	char nothing = 0;
	while(1){
		thread_sleep(TICK);
		ipc_reply(ticks[1], &nothing, sizeof(nothing), NULL, 0);
	}
	return NULL;
}

static void ticks_start(void){
	pthread_t thread;
	if(!create_cap((cap_id){ 0 }, ticks) || pthread_create(&thread, NULL, send_ticks, NULL) != 0){
		printf("GE: nothing will be locked by itself\n");
	}
}

int main(void){
	set_description("graphics-engine");
	if(!auth_init_connect()){
		printf("GE: could not start, there's no auth\n");
		return 1;
	}
	ticks_start();
	login_clock(time(NULL));
	printf("GE: started\n");
	while(1){
		union packet p;
		cap_id from = { CAP_ALL }, cap = { 0 };
		const size_t size = ipc_recv(&from, &p, sizeof(p), &cap, 1, true);
		if(size > 0 && from.id == ticks[0].id){
			locks_check_time();
			logins_count_down();
			login_clock(time(NULL));
			after();
		}else if(size >= sizeof(p.header)){
			handle_message(from, &p, size, cap);
			after();
		}else if(size == 0 && from.id != CAP_ALL){
			cap_gone(from);
			after();
		}else{
			yield(); // (NPM's doesn't wait)
		}
	}
}
