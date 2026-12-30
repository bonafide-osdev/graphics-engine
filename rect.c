//              ---- rect.c ----
// this source code (making up part of the graphics engine)
// is copyright 2026 Scott Parlane
// SPDX-License-Identifier: GPL-3.0-only

#include "ge.h"

struct rect rect_join(struct rect a, struct rect b){
	const int x = (a.x < b.x) ? a.x : b.x, y = (a.y < b.y) ? a.y : b.y;
	const int right = (a.x + a.width > b.x + b.width) ? a.x + a.width : b.x + b.width;
	const int bottom = (a.y + a.height > b.y + b.height) ? a.y + a.height : b.y + b.height;
	return (struct rect){ x, y, right - x, bottom - y };
}

bool rect_overlap(struct rect a, struct rect b){
	return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

bool rect_has(struct rect r, int x, int y){
	return x >= r.x && y >= r.y && x < r.x + r.width && y < r.y + r.height;
}

bool rect_sane(struct rect r){
	const int most = 1 << 20;
	return r.x > -most && r.x < most && r.y > -most && r.y < most && r.width >= 0 && r.width < most && r.height >= 0 && r.height < most;
}
