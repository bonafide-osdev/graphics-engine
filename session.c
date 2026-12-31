//              ---- session.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// The sessions, whose windows we show. Each is a program of a user's, which we believe nothing from: one that says
// something wrong is dropped, with its windows. We never wait for one either

#include "stdlib.h"
#include "string.h"
#include "sys/os.h"
#include "extra/diag.h"

#include "ge.h"
#include "session.h"

static struct session *sessions = NULL;

struct session *session_find(cap_id cap){
	struct session *n = sessions;
	while(n != NULL && n->cap.id != cap.id){
		n = n->next;
	}
	return n;
}

void session_add(cap_id cap, u32 user){
	struct session *n = calloc(1, sizeof(struct session));
	if(n == NULL){
		printf("GE: no memory for a session\n");
		cap_destroy(cap);
		return;
	}
	n->cap = cap;
	n->user = user;
	n->next = sessions;
	sessions = n;
	printf("GE: user %u has a session\n", (unsigned)user);
}

void session_gone(struct session *n){
	struct session **last = &sessions;
	while(*last != n){
		last = &(*last)->next;
	}
	*last = n->next;
	n->bad = true; // (so nothing's said to it)
	windows_gone(n);
	reader_free(&n->reader);
	if(n->shared != NULL){
		cap_destroy(n->shared_cap);
	}
	cap_destroy(n->cap);
	printf("GE: a session of user %u's has ended\n", (unsigned)n->user);
	free(n);
}

bool session_bad(struct session *n, const char *why){
	if(!n->bad){
		printf("GE: a session of user %u's %s\n", (unsigned)n->user, why);
	}
	n->bad = true;
	return false;
}

// ---- What we say to them ----
static void send(struct session *n){
	while(n->out_length > 0 && n->waiting < GRAPHICS_DATA_WAITING && !n->bad){
		struct {
			graphics_packet header;
			u8 data[GRAPHICS_DATA_MAX];
		} m;
		const size_t size = (n->out_length < sizeof(m.data)) ? n->out_length : sizeof(m.data);
		m.header = (graphics_packet){ GRAPHICS_DATA, size };
		memcpy(m.data, n->out, size);
		if(!ipc_reply(n->cap, &m, sizeof(m.header) + size, NULL, 0)){
			session_bad(n, "isn't there");
			return;
		}
		n->waiting++;
		n->out_length -= size;
		memmove(n->out, n->out + size, n->out_length);
		n->can_replace = n->can_replace && n->last_at >= size;
		n->last_at -= size;
	}
}

void session_say(struct session *n, u32 type, const void *payload, u32 length, bool replace){
	const struct xwm_msg_header header = { type, length };
	const size_t size = sizeof(header) + length;
	u32 before[2], now; // (each of these that can be replaced starts with which window it's about)
	if(n->bad){
		return;
	}
	if(replace && n->can_replace && n->out_length - n->last_at == size){
		memcpy(before, n->out + n->last_at, sizeof(before));
		u32 about;
		memcpy(&about, n->out + n->last_at + sizeof(header), sizeof(about));
		memcpy(&now, payload, sizeof(now));
		if(before[0] == type && about == now){
			n->out_length = n->last_at;
		}
	}
	if(size > sizeof(n->out) - n->out_length){
		session_bad(n, "isn't listening");
		return;
	}
	n->last_at = n->out_length;
	n->can_replace = replace;
	memcpy(n->out + n->out_length, &header, sizeof(header));
	memcpy(n->out + n->out_length + sizeof(header), payload, length);
	n->out_length += size;
	send(n);
}

void session_output(struct session *n, int width, int height){
	struct {
		struct xwm_viewer_output output;
		struct xwm_viewer_output_fractional scale;
	} __attribute__((packed)) m = {
		.output = { .width = width, .height = height, .scale = 1, .make = "BFOS", .model = "screen" },
		.scale.scale120 = 120,
	};
	if(n->attached && (n->width != width || n->height != height)){
		n->width = width;
		n->height = height;
		session_say(n, XWM_MSG_VIEWER_OUTPUT, &m, sizeof(m), false);
	}
}

void sessions_output(u32 user, int width, int height){
	for(struct session *n = sessions; n != NULL; n = n->next){
		if(n->user == user){
			session_output(n, width, height);
		}
	}
}

// ---- What they say ----
bool session_hello(struct session *n, const struct xwm_hello *hello){
	const struct xwm_attach_ack ack = { XWM_PROTOCOL_VERSION };
	const struct xwm_viewer_features features = { XWM_VIEWER_FEATURE_SSD };
	// (older ones don't have whole windows that aren't compressed)
	const u32 version = xwm_agree_version(XWM_FRAME_BANDS_VERSION, XWM_PROTOCOL_VERSION, hello->min_version, hello->version);
	if(n->attached || version == 0){
		return session_bad(n, "has another version of the protocol");
	}
	n->attached = true;
	n->version = version;
	session_say(n, XWM_MSG_ATTACH_ACK, &ack, sizeof(ack), false);
	session_say(n, XWM_MSG_VIEWER_FEATURES, &features, sizeof(features), false);
	const struct screen *s = screen_of_user(NULL, n->user);
	session_output(n, (s != NULL) ? s->width : 1024, (s != NULL) ? s->height : 768);
	return true;
}

static void took(struct session *n, bool ok){
	graphics_packet taken = { GRAPHICS_TAKEN, 0 };
	if(ok && !ipc_reply(n->cap, &taken, sizeof(taken), NULL, 0)){
		session_bad(n, "isn't there");
	}
}

void session_packet(struct session *n, const graphics_data *p, size_t size){
	const graphics_data_shared *s = (const void *)p;
	if(p->header.type == GRAPHICS_TAKEN && n->waiting > 0){
		n->waiting--;
		send(n);
	}else if(p->header.type == GRAPHICS_DATA && p->header.data_length == size - sizeof(p->header)){
		took(n, reader_take(n, p->data, p->header.data_length));
	}else if(p->header.type == GRAPHICS_DATA_SHARED && size == sizeof(*s) && n->shared != NULL && s->slot < GRAPHICS_SLOTS &&
			s->length <= GRAPHICS_SLOT_SIZE){
		took(n, reader_take(n, n->shared + s->slot * GRAPHICS_SLOT_SIZE, s->length));
	}else if(p->header.type == GRAPHICS_SHARE && size == sizeof(p->header) && !n->asked){
		n->asked = true;
		n->shared = graphics_share(n->cap, &n->shared_cap);
	}else{
		session_bad(n, "said something that isn't in the protocol");
	}
}

void sessions_check(void){
	struct session *next;
	for(struct session *n = sessions; n != NULL; n = next){
		next = n->next;
		if(n->bad){
			session_gone(n);
		}
	}
}
