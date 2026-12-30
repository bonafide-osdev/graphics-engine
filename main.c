//              ---- main.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The graphics engine shows windows. The console lends it screens, keyboards and mice (see graphics/engine.h)

#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"

#include "ge.h"

// Any of the packets that auth, the console or a screen's driver sends
union packet {
	graphics_packet header; // (auth's is the same)
	graphics_screen screen;
	graphics_enter enter;
	graphics_leave leave;
	graphics_key key;
	graphics_pointer pointer;
	graphics_show_packet show;
	struct {
		auth_packet header;
		auth_service_cap client;
	} auth;
};

static cap_id the_console = { CAP_ALL };

// Only the system can use this: whoever does sees all of the keys
static void client_add(const auth_service_cap *client){
	if(client->user != 0){
		printf("GE: a program of user %u's can't use this\n", (unsigned)client->user);
		cap_destroy(client->cap);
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
	// (the rest all say which screen it is after the header)
	struct screen *s = (size >= sizeof(p->leave)) ? screen_find(p->leave.screen) : NULL;
	struct seat *seat;
	if(s == NULL){
		printf("GE: the console said 0x%x about a screen that there isn't\n", (unsigned)type);
	}else if(size == sizeof(p->enter) && type == GRAPHICS_ENTER){
		screen_enter(s, &p->enter);
	}else if(size == sizeof(p->leave) && type == GRAPHICS_LEAVE){
		screen_leave(s);
	}else if(size == sizeof(p->key) && type == GRAPHICS_KEY && (seat = seat_find(s, p->key.seat)) != NULL){
		seat_key(s, seat, &p->key.key);
	}else if(size == sizeof(p->pointer) && type == GRAPHICS_POINTER && (seat = seat_find(s, p->pointer.seat)) != NULL){
		seat_pointer(s, seat, &p->pointer.pointer);
	}else{
		printf("GE: not sure how to handle 0x%x (%u bytes)\n", (unsigned)type, (unsigned)size);
	}
}

static void handle_message(cap_id from, const union packet *p, size_t size, cap_id cap){
	struct screen *s = screen_of_driver(from);
	if(from.id == auth_get_cap().id){
		if(size == sizeof(p->auth) && p->header.type == AUTH_SERVICE_CAP){
			client_add(&p->auth.client);
		}
	}else if(from.id == the_console.id){
		from_console(p, size, cap);
	}else if(s != NULL && size == sizeof(p->show) && p->header.type == GRAPHICS_SHOW){
		screen_done(s);
	}
}

static void cap_gone(cap_id cap){
	struct screen *s = screen_of_driver(cap);
	if(s != NULL){
		screen_driver_gone(s); // (the console says if it's back)
	}else if(cap.id == the_console.id){
		printf("GE: the console has gone\n");
		cap_destroy(cap);
		the_console.id = CAP_ALL;
	}
}

int main(void){
	set_description("graphics-engine");
	if(!auth_init_connect()){
		printf("GE: could not start, there's no auth\n");
		return 1;
	}
	printf("GE: started\n");
	while(1){
		union packet p;
		cap_id from = { CAP_ALL }, cap = { 0 };
		const size_t size = ipc_recv(&from, &p, sizeof(p), &cap, 1, true);
		if(size >= sizeof(p.header)){
			handle_message(from, &p, size, cap);
			screens_draw();
		}else if(size == 0 && from.id != CAP_ALL){
			cap_gone(from);
		}else{
			yield(); // (NPM's doesn't wait)
		}
	}
}
