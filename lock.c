//              ---- lock.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026-2027 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// When nobody has used any of a user's seats at a screen for a while, it's locked for them there. Then their windows aren't shown (but for
// those that someone who's still there can use), and each of those seats is only for giving their password. Everyone else can carry on

#include "sys/os.h"
#include "extra/diag.h"
#include "auth/auth.h"

#include "session.h"

static u64 now(void){
	u64 time = 0;
	get_time(&time); // (100ths of a second)
	return time;
}

bool screen_locked(const struct screen *s, u32 user){
	const struct seat *seat = s->seats;
	if(user == 0){
		return false; // (there's nobody who could unlock it)
	}
	if(user == s->user){
		return s->locked;
	}
	while(seat != NULL && !(seat->user == user && seat->locked)){
		seat = seat->next;
	}
	return seat != NULL;
}

static void set_locked(struct screen *s, u32 user, bool locked){
	for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(seat->user == user){
			seat->locked = locked;
			seat->used_at = now();
		}
	}
	if(user == s->user){
		graphics_locked gl = {
			.header = { GRAPHICS_LOCKED, sizeof(gl) - sizeof(graphics_packet) },
			.screen = s->id,
			.locked = locked,
		};
		s->locked = locked;
		s->used_at = now();
		console_say(&gl, sizeof(gl)); // (F1 to F3 are its, so it has to know)
	}
	printf("GE: screen %u %s '%s'\n", (unsigned)s->id, locked ? "is locked for" : "isn't locked any more for", screen_name_of(s, user));
	locks_update();
	screen_damage_all(s);
}

void lock_user(struct screen *s, u32 user){
	if(user != 0 && screen_has(s, user) && !screen_locked(s, user)){
		set_locked(s, user, true);
	}
}

void unlock_user(struct screen *s, u32 user){
	if(user != 0 && screen_locked(s, user)){
		set_locked(s, user, false);
	}
}

void seat_used(struct seat *seat){
	seat->used_at = now();
}

void screen_entered(struct screen *s, bool locked){
	s->used_at = now();
	s->locked = locked && s->user != 0;
	for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(seat->user == s->user){
			seat->locked = s->locked;
		}
	}
}

// How long has it been since they did anything there ? (100ths of a second)
static u64 idle(const struct screen *s, u32 user){
	u64 last = (user == s->user) ? s->used_at : 0;
	for(const struct seat *seat = s->seats; seat != NULL; seat = seat->next){
		if(seat_user(s, seat) == user && seat->used_at > last){
			last = seat->used_at;
		}
	}
	return now() - last;
}

void locks_check_time(void){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		u32 user, most;
		for(int i = 0; (user = screen_user(s, i)) != 0; i++){
			// (while the console has the screen, it's what locks that for its user)
			if((user == s->user && !s->shown) || screen_locked(s, user)){
				continue;
			}
			const u64 seconds = idle(s, user) / 100;
			if(seconds >= AUTH_LOCK_LEAST && auth_get_lock_time(user, &most) && most != 0 && seconds >= most){
				lock_user(s, user);
			}
		}
	}
}

void locks_update(void){
	for(struct screen *s = NULL; (s = screen_next(s)) != NULL;){
		for(struct seat *seat = s->seats; seat != NULL; seat = seat->next){
			const bool locked = screen_locked(s, seat_user(s, seat)), nobody = seat->id == 1 && s->used && s->user == 0;
			if(!nobody && seat->id == 1 && seat->login != NULL && login_unlocks(seat) == 0){
				seat_box_done(s, seat);
			}
			if(locked && login_unlocks(seat) != 0 && login_unlocks(seat) != seat_user(s, seat)){
				login_close(s, seat); // (that was for someone who isn't there any more)
			}
			if(locked && seat->login == NULL){
				share_close(s, seat);
				if(logout_asks(seat)){
					logout_close(s, seat);
				}
				login_open(s, seat, true);
				seat_locked(s, seat);
			}else if(!locked && login_unlocks(seat) != 0){
				seat_box_done(s, seat);
			}
			// (the first seat's user is the console's, so it always has a way to log in until there is one)
			if(nobody && seat->login == NULL){
				share_close(s, seat);
				logout_close(s, seat);
				login_open(s, seat, false);
				seat_locked(s, seat);
			}
		}
	}
}
