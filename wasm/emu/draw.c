/*
 * A tiny framebuffer and two widgets: the count and one button.
 *
 * This is deliberately not memdraw.  The demo needs a background, a
 * number in a 5x7 font, and a rectangular button; the browser side is
 * a framebuffer pipe, so pixels are the interface.  The layout is here,
 * on the kernel side, which is why the applet only ever names the
 * semantic files /ui/count/text and /ui/inc/event.
 */
#include <u.h>
#include <lib9.h>
#include "draw.h"

extern void host_flush(void*, int, int, int);

enum
{
	BTNX	= 208,
	BTNY	= 60,
	BTNW	= 72,
	BTNH	= 60,
	COUNTX	= 16,
	COUNTW	= 176,
};

#define	RGB(r, g, b)	(0xFF000000u | ((b)<<16) | ((g)<<8) | (r))
enum
{
	Bg	= RGB(246, 244, 239),
	Fg	= RGB(34, 34, 34),
	Dim	= RGB(150, 148, 143),
};

/*
 * 5x7 glyphs, one byte per row, bit 4 is the leftmost pixel.  Only the
 * ten digits and '+' are here because that is all the demo draws.
 */
static uchar font[11][7] = {
	{0x0E,0x11,0x11,0x11,0x11,0x11,0x0E},	/* 0 */
	{0x04,0x0C,0x04,0x04,0x04,0x04,0x0E},	/* 1 */
	{0x0E,0x11,0x01,0x02,0x04,0x08,0x1F},	/* 2 */
	{0x1F,0x02,0x04,0x02,0x01,0x11,0x0E},	/* 3 */
	{0x02,0x06,0x0A,0x12,0x1F,0x02,0x02},	/* 4 */
	{0x1F,0x10,0x1E,0x01,0x01,0x11,0x0E},	/* 5 */
	{0x06,0x08,0x10,0x1E,0x11,0x11,0x0E},	/* 6 */
	{0x1F,0x01,0x02,0x04,0x08,0x08,0x08},	/* 7 */
	{0x0E,0x11,0x11,0x0E,0x11,0x11,0x0E},	/* 8 */
	{0x0E,0x11,0x11,0x0F,0x01,0x02,0x0C},	/* 9 */
	{0x00,0x04,0x04,0x1F,0x04,0x04,0x00},	/* + */
};

static uint	fb[FBW*FBH];
static char	count[32] = "0";
static int	pressed;

static void
fill(int x, int y, int w, int h, uint c)
{
	int i, j;

	for(j = y; j < y+h; j++){
		if(j < 0 || j >= FBH)
			continue;
		for(i = x; i < x+w; i++){
			if(i < 0 || i >= FBW)
				continue;
			fb[j*FBW+i] = c;
		}
	}
}

static void
glyph(int x, int y, int ch, int scale, uint c)
{
	int i, j, row, bit;

	if(ch >= '0' && ch <= '9')
		ch -= '0';
	else if(ch == '+')
		ch = 10;
	else
		return;
	for(j = 0; j < 7; j++){
		row = font[ch][j];
		for(i = 0; i < 5; i++){
			bit = row & (1 << (4-i));
			if(bit)
				fill(x+i*scale, y+j*scale, scale, scale, c);
		}
	}
}

static int
textwidth(char *s, int scale)
{
	int n;

	n = strlen(s);
	if(n == 0)
		return 0;
	return n*6*scale - scale;
}

static void
text(int x, int y, char *s, int scale, uint c)
{
	for(; *s != 0; s++, x += 6*scale)
		glyph(x, y, *s, scale, c);
}

static void
button(void)
{
	uint bg, fg;

	bg = pressed ? Bg : Fg;
	fg = pressed ? Fg : Bg;
	fill(BTNX, BTNY, BTNW, BTNH, Fg);
	fill(BTNX+2, BTNY+2, BTNW-4, BTNH-4, bg);
	glyph(BTNX+(BTNW-5*4)/2, BTNY+(BTNH-7*4)/2, '+', 4, fg);
}

static void
showcount(void)
{
	int tw, x;

	fill(COUNTX, 0, COUNTW, FBH, Bg);
	tw = textwidth(count, 6);
	x = COUNTX + (COUNTW-tw)/2;
	text(x, (FBH-7*6)/2, count, 6, Fg);
}

void
draw_init(void)
{
	fill(0, 0, FBW, FBH, Bg);
	button();
	showcount();
	draw_flush();
}

void
draw_set_count(char *s)
{
	int i;

	for(i = 0; i < sizeof count - 1 && s[i] != 0 && s[i] != '\n'; i++)
		count[i] = s[i];
	count[i] = 0;
	showcount();
	draw_flush();
}

char*
draw_text(void)
{
	return count;
}

int
draw_hit(int x, int y)
{
	return x >= BTNX && x < BTNX+BTNW && y >= BTNY && y < BTNY+BTNH;
}

void
draw_press(int down)
{
	if(pressed == down)
		return;
	pressed = down;
	button();
	draw_flush();
}

void
draw_flush(void)
{
	host_flush(fb, FBW, FBH, FBW*4);
}

uchar*
draw_screen(void)
{
	return (uchar*)fb;
}

int
draw_screensize(void)
{
	return sizeof fb;
}
