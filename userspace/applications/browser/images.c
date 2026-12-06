// SPDX-License-Identifier: GPL-2.0-only
/*
 * Pictures in web pages: PNG, JPEG, GIF (first frame) and BMP, decoded
 * with stb_image (third_party/stb, public domain / MIT). Large pictures are
 * scaled down when decoded so a page keeps only what it shows.
 */
#include "browser.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#pragma GCC diagnostic ignored "-Wtype-limits"
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_NO_SIMD
#define STBI_NO_THREAD_LOCALS
#define STBI_NO_PSD
#define STBI_NO_TGA
#define STBI_NO_PIC
#define STBI_NO_PNM
#define STBI_ASSERT(x) ((void)0)
#define STBI_MALLOC(n) malloc(n)
#define STBI_REALLOC(p, n) realloc(p, n)
#define STBI_FREE(p) free(p)
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#pragma GCC diagnostic pop

#define MAX_IMAGES 64

static image_t g_images[MAX_IMAGES];
static int g_image_count;

image_t* image_find(const char* url) {
	for (int i = 0; i < g_image_count; i++)
		if (!strcmp(g_images[i].url, url)) return &g_images[i];
	return 0;
}

image_t* image_want(const char* url) {
	image_t* img = image_find(url);
	if (img) return img;
	if (g_image_count == MAX_IMAGES) return 0;
	img = &g_images[g_image_count++];
	memset(img, 0, sizeof(*img));
	rt_copy(img->url, url, sizeof(img->url));
	return img;
}

image_t* image_next_waiting(void) {
	for (int i = 0; i < g_image_count; i++)
		if (g_images[i].state == 0) return &g_images[i];
	return 0;
}

int image_waiting_count(void) {
	int n = 0;
	for (int i = 0; i < g_image_count; i++) if (g_images[i].state == 0) n++;
	return n;
}

void image_forget_all(void) {
	for (int i = 0; i < g_image_count; i++) free(g_images[i].argb);
	g_image_count = 0;
}

int image_decode(image_t* img, const unsigned char* data, int length, int max_w) {
	int w, h, channels;
	if (!stbi_info_from_memory(data, length, &w, &h, &channels)) return 0;
	if (w <= 0 || h <= 0 || w > 6000 || h > 6000 || (long)w * h > 12000000L) return 0;
	unsigned char* rgba = stbi_load_from_memory(data, length, &w, &h, &channels, 4);
	if (!rgba) return 0;
	/* Keep at most what can be shown */
	int tw = w, th = h;
	if (max_w > 0 && tw > max_w) { th = (int)((long)h * max_w / w); tw = max_w; }
	if (th < 1) th = 1;
	uint32_t* out = (uint32_t*)malloc((size_t)tw * th * 4);
	if (!out) { stbi_image_free(rgba); return 0; }
	for (int y = 0; y < th; y++) {
		int sy = (int)((long)y * h / th);
		for (int x = 0; x < tw; x++) {
			int sx = (int)((long)x * w / tw);
			const unsigned char* p = rgba + ((size_t)sy * w + sx) * 4;
			out[y * tw + x] = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
		}
	}
	stbi_image_free(rgba);
	free(img->argb);
	img->argb = out;
	img->w = tw;
	img->h = th;
	return 1;
}
