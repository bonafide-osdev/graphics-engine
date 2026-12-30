//              ---- reader.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

// Taking what a session says apart. It could say anything, so every number's checked before it's used

#include "stdlib.h"
#include "string.h"

#include "session.h"

#define RECTS 4096 // the most that a frame can have

static size_t least(size_t a, size_t b){
	return (a < b) ? a : b;
}

// Add to a part of a message. true: all of it's there
static bool fill(struct reader *r, void *part, size_t wanted, const u8 **data, size_t *size){
	const size_t more = least(wanted - r->got, *size);
	memcpy((u8 *)part + r->got, *data, more);
	*data += more;
	*size -= more;
	r->got += more;
	return r->got == wanted;
}

static void start(struct reader *r, int reading){
	r->reading = reading;
	r->got = 0;
}

static struct xwm_rect rect_of(const struct reader *r){
	return (r->frame.num_rects == 0) ? (struct xwm_rect){ 0, 0, r->frame.width, r->frame.height } : r->rects[r->rect];
}

static bool more_rects(const struct reader *r){
	return r->rect < ((r->frame.num_rects == 0) ? 1 : r->frame.num_rects);
}

// A frame starts with this. Its rects are next, and then the pixels
static bool frame_start(struct session *n){
	struct reader *r = &n->reader;
	memcpy(&r->frame, r->message, sizeof(r->frame));
	const struct xwm_frame *f = &r->frame;
	if((f->encoding & ~XWM_FRAME_BAND) != XWM_ENC_RAW){
		return session_bad(n, "compresses its windows, which isn't done here yet (XWM_FRAME_COMPRESS=0 stops xw-server)");
	}
	if(!xwm_valid_frame_size(f->width, f->height) || f->num_rects > RECTS){
		return session_bad(n, "has a window that's too large");
	}
	if(r->left < f->num_rects * sizeof(struct xwm_rect) || r->left - f->num_rects * sizeof(struct xwm_rect) != f->pixel_data_bytes){
		return session_bad(n, "sent a frame of the wrong length");
	}
	r->left = f->pixel_data_bytes;
	free(r->rects);
	r->rects = malloc((f->num_rects + 1) * sizeof(struct xwm_rect));
	start(r, reading_rects);
	return r->rects != NULL || session_bad(n, "needs more memory than there is");
}

static bool frame_rects(struct session *n){
	struct reader *r = &n->reader;
	const struct xwm_frame *f = &r->frame;
	u64 bytes = 0;
	for(r->rect = 0; more_rects(r); r->rect++){
		const struct xwm_rect rect = rect_of(r);
		if(rect.w == 0 || rect.h == 0 || (u32)rect.x + rect.w > f->width || (u32)rect.y + rect.h > f->height){
			return session_bad(n, "sent a part of a window that isn't in it");
		}
		bytes += (u64)rect.w * rect.h * sizeof(draw_colour);
	}
	if(bytes != r->left){
		return session_bad(n, "sent the wrong number of pixels");
	}
	r->rect = 0;
	r->row = r->in_row = 0;
	if(!window_frame(n, f, r->rects, &r->to)){
		return false;
	}
	start(r, (r->to == NULL) ? reading_nothing : reading_pixels);
	return true;
}

// Some of its pixels
static void frame_pixels(struct session *n, const u8 **data, size_t *size){
	struct reader *r = &n->reader;
	while(more_rects(r) && *size > 0){
		const struct xwm_rect rect = rect_of(r);
		u8 *row = (u8 *)(r->to->pixels + (rect.y + r->row) * r->to->row + rect.x);
		const size_t more = least(rect.w * sizeof(draw_colour) - r->in_row, *size);
		memcpy(row + r->in_row, *data, more);
		*data += more;
		*size -= more;
		r->in_row += more;
		if(r->in_row == rect.w * sizeof(draw_colour)){
			r->in_row = 0;
			if(++r->row == rect.h){
				r->row = 0;
				r->rect++;
			}
		}
	}
	if(!more_rects(r)){
		start(r, reading_header);
		window_frame_done(n, &r->frame, r->rects);
	}
}

static size_t kept(const struct reader *r){
	return (r->header.msg_type == XWM_MSG_FRAME) ? sizeof(struct xwm_frame) : least(r->header.payload_length, READER_KEEP);
}

static bool message_start(struct session *n){
	struct reader *r = &n->reader;
	const u32 length = r->header.payload_length;
	if(length > XWM_MAX_VIEWER_PAYLOAD || (r->header.msg_type == XWM_MSG_FRAME && length < sizeof(struct xwm_frame))){
		return session_bad(n, "sent a message of the wrong length");
	}
	r->left = length - kept(r);
	start(r, reading_message);
	return true;
}

bool reader_take(struct session *n, const u8 *data, size_t size){
	struct reader *r = &n->reader;
	bool more = true; // (a part can have nothing in it, so there's still something to do after the last byte)
	while(!n->bad && more){
		size_t part;
		switch(r->reading){
			case reading_header:
				more = fill(r, &r->header, sizeof(r->header), &data, &size) && message_start(n);
				break;
			case reading_message:
				if((more = fill(r, r->message, kept(r), &data, &size))){
					if(r->header.msg_type == XWM_MSG_FRAME){
						more = frame_start(n);
					}else{
						start(r, reading_nothing); // (the rest of it isn't wanted)
						more = window_message(n, r->header.msg_type, r->message, kept(r), r->header.payload_length);
					}
				}
				break;
			case reading_rects:
				more = fill(r, r->rects, r->frame.num_rects * sizeof(struct xwm_rect), &data, &size) && frame_rects(n);
				break;
			case reading_pixels:
				frame_pixels(n, &data, &size);
				more = r->reading != reading_pixels;
				break;
			case reading_nothing:
				part = least(r->left, size);
				data += part;
				size -= part;
				r->left -= part;
				if((more = r->left == 0)){
					start(r, reading_header);
				}
				break;
		}
	}
	return !n->bad;
}

void reader_free(struct reader *r){
	free(r->rects);
	r->rects = NULL;
}
