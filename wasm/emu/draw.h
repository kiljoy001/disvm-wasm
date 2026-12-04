/*
 * The drawn UI the kernel serves to the applet.
 *
 * #D owns the framebuffer and the widget layout.  The JavaScript side
 * never sees a widget: it receives RGBA pixels and sends raw mouse and
 * key events.  The applet sees files (/ui/count/text and /ui/inc/event)
 * backed by these widgets, never the layout.
 */
#ifndef WASM_DRAW_H
#define WASM_DRAW_H

enum
{
	FBW	= 320,
	FBH	= 180,
};

void	draw_init(void);
void	draw_set_count(char *s);
char*	draw_text(void);
int	draw_hit(int x, int y);
void	draw_press(int down);
void	draw_flush(void);
uchar*	draw_screen(void);
int	draw_screensize(void);

#endif
