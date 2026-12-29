/*
 * draw9: the pixel half of /dev/draw for wasm.
 *
 * One stream of little-endian draw9 messages is executed into images
 * kept as R, G, B, A bytes, the order a browser's ImageData takes.
 * The results are those of draw9-sharp's Draw9MemoryTarget, pixel for
 * pixel; wasm/run_draw9.py compares the two.
 */
#include "dat.h"
#include "fns.h"
#include "draw9.h"

enum
{
	Maximage	= 64,
	Maxfont		= 16,
	Maxglyph	= 4096,
	Maxdim		= 8192,

	/* the operators the wire carries */
	Oclear		= 0,
	Odst		= 5,

	RGBA32		= 0x08182848,
};

typedef struct Pt Pt;
typedef struct Rect Rect;
typedef struct Image Image;
typedef struct Glyph Glyph;
typedef struct Font Font;

struct Pt { int x, y; };
struct Rect { Pt min, max; };

struct Image
{
	uchar	*px;		/* nil: not allocated */
	int	w, h;
	Rect	r;
	Rect	clip;
	int	repl;
	ulong	chan;
};

struct Glyph
{
	Rect	r;
	int	left, width;
	int	valid;
};

struct Font
{
	ulong	id;
	int	used;
	uchar	*px;
	int	w, h;
	Glyph	*g;
	int	n;
	int	ascent;
};

static Image	images[Maximage];
static Font	fonts[Maxfont];
static int	op;
static Rect	damage;
static int	damaged;
static char	*err;

static int
gi(uchar *p)
{
	return (int)((ulong)p[0] | (ulong)p[1]<<8 | (ulong)p[2]<<16 | (ulong)p[3]<<24);
}

static Pt
gpt(uchar *p)
{
	Pt q;

	q.x = gi(p);
	q.y = gi(p+4);
	return q;
}

static Rect
grect(uchar *p)
{
	Rect r;

	r.min = gpt(p);
	r.max = gpt(p+8);
	return r;
}

static int
imax(int a, int b)
{
	return a > b ? a : b;
}

static int
imin(int a, int b)
{
	return a < b ? a : b;
}

static Image*
image(ulong id)
{
	if(id >= Maximage || images[id].px == nil)
		return nil;
	return &images[id];
}

static Font*
font(ulong id)
{
	int i;

	for(i = 0; i < Maxfont; i++)
		if(fonts[i].used && fonts[i].id == id)
			return &fonts[i];
	return nil;
}

static void
hurt(Image *im, int x0, int y0, int x1, int y1)
{
	if(im != &images[0])
		return;
	x0 = imax(x0, 0);
	y0 = imax(y0, 0);
	x1 = imin(x1, im->w);
	y1 = imin(y1, im->h);
	if(x1 <= x0 || y1 <= y0)
		return;
	if(!damaged){
		damaged = 1;
		damage.min.x = x0;
		damage.min.y = y0;
		damage.max.x = x1;
		damage.max.y = y1;
		return;
	}
	damage.min.x = imin(damage.min.x, x0);
	damage.min.y = imin(damage.min.y, y0);
	damage.max.x = imax(damage.max.x, x1);
	damage.max.y = imax(damage.max.y, y1);
}

static uchar	clearpx[4];

static uchar*
at(Image *im, int x, int y)
{
	if(x < 0 || y < 0 || x >= im->w || y >= im->h){
		if(!im->repl)
			return clearpx;
		x %= im->w;
		y %= im->h;
		if(x < 0)
			x += im->w;
		if(y < 0)
			y += im->h;
	}
	return im->px + (y*im->w + x)*4;
}

/* s through mask alpha ma onto d, in the current operator o */
static void
blend(uchar *d, uchar *s, int ma, int o)
{
	int i, sa, da, oa;
	ulong v;

	if(ma <= 0 || o == Odst)
		return;
	if(o == Oclear){
		memset(d, 0, 4);
		return;
	}
	sa = s[3]*ma/255;
	if(sa == 0)
		return;
	if(sa == 255){
		memmove(d, s, 4);
		return;
	}
	da = d[3];
	oa = sa + da*(255-sa)/255;
	if(oa == 0){
		memset(d, 0, 4);
		return;
	}
	/*
	 * Over a nearly clear pixel the division can give more than 255;
	 * Draw9MemoryTarget lets that spill into the channel above, and
	 * this is kept the same as it so the two can be compared exactly.
	 */
	v = 0;
	for(i = 0; i < 3; i++)
		v |= (ulong)((s[i]*sa + d[i]*da*(255-sa)/255)/oa) << (24-8*i);
	v |= oa;
	d[0] = v>>24;
	d[1] = v>>16;
	d[2] = v>>8;
	d[3] = v;
}

static void
put(Image *im, int x, int y, uchar *s, int ma, int o)
{
	if(x < im->clip.min.x || x >= im->clip.max.x ||
	   y < im->clip.min.y || y >= im->clip.max.y)
		return;
	if(x < 0 || y < 0 || x >= im->w || y >= im->h)
		return;
	blend(im->px + (y*im->w + x)*4, s, ma, o);
	hurt(im, x, y, x+1, y+1);
}

static void
unalloc(Image *im)
{
	if(im->px != nil)
		free(im->px);
	memset(im, 0, sizeof *im);
}

static int
allocimage(ulong id, ulong chan, int repl, Rect r, Rect clip, ulong color)
{
	Image *im;
	uchar *p, c[4];
	int i, n, w, h;

	w = r.max.x - r.min.x;
	h = r.max.y - r.min.y;
	if(id >= Maximage || w <= 0 || h <= 0 || w > Maxdim || h > Maxdim)
		return -1;
	im = &images[id];
	n = w*h;
	/* the 1x1 paint image is made again for every fill */
	if(im->px == nil || im->w*im->h != n){
		p = malloc(n*4);
		if(p == nil)
			return -1;
		unalloc(im);
		im->px = p;
	}
	im->w = w;
	im->h = h;
	im->r = r;
	im->clip = clip;
	if(clip.max.x <= clip.min.x || clip.max.y <= clip.min.y)
		im->clip = r;
	im->repl = (w == 1 && h == 1) ? 1 : repl;
	im->chan = chan;
	c[0] = color>>24;
	c[1] = color>>16;
	c[2] = color>>8;
	c[3] = color;
	for(i = 0, p = im->px; i < n; i++, p += 4)
		memmove(p, c, 4);
	hurt(im, 0, 0, w, h);
	return 0;
}

static int
inside(Image *im, Rect r)
{
	return r.min.x >= 0 && r.min.y >= 0 && r.max.x <= im->w &&
		r.max.y <= im->h && r.min.x <= r.max.x && r.min.y <= r.max.y;
}

static int
draw(ulong dstid, ulong srcid, ulong maskid, Rect r, Pt sp, Pt mp)
{
	Image *dst, *src, *mask;
	uchar *tmp, *s, *d, c[4];
	int x, y, tw, th, ma;

	dst = image(dstid);
	src = image(srcid);
	mask = maskid == 0 ? nil : image(maskid);
	if(dst == nil || src == nil || (maskid != 0 && mask == nil))
		return -1;
	r.min.x = imax(imax(r.min.x, dst->clip.min.x), 0);
	r.min.y = imax(imax(r.min.y, dst->clip.min.y), 0);
	r.max.x = imin(imin(r.max.x, dst->clip.max.x), dst->w);
	r.max.y = imin(imin(r.max.y, dst->clip.max.y), dst->h);
	tw = r.max.x - r.min.x;
	th = r.max.y - r.min.y;
	if(tw <= 0 || th <= 0)
		return 0;

	tmp = nil;
	if(dst == src){
		tmp = malloc(tw*th*4);
		if(tmp == nil)
			return -1;
		for(y = 0; y < th; y++)
			for(x = 0; x < tw; x++)
				memmove(tmp + (y*tw + x)*4, at(src, sp.x+x, sp.y+y), 4);
	}else if(mask == nil && src->w == 1 && src->h == 1){
		/* solid fills are the bulk of a frame */
		memmove(c, op == Oclear ? clearpx : src->px, 4);
		if(op == Odst)
			return 0;
		if(op != Oclear && c[3] == 0)
			return 0;
		for(y = 0; y < th; y++){
			d = dst->px + ((r.min.y+y)*dst->w + r.min.x)*4;
			if(op == Oclear || c[3] == 255)
				for(x = 0; x < tw; x++, d += 4)
					memmove(d, c, 4);
			else
				for(x = 0; x < tw; x++, d += 4)
					blend(d, c, 255, op);
		}
		hurt(dst, r.min.x, r.min.y, r.max.x, r.max.y);
		return 0;
	}

	for(y = 0; y < th; y++){
		d = dst->px + ((r.min.y+y)*dst->w + r.min.x)*4;
		for(x = 0; x < tw; x++, d += 4){
			s = tmp != nil ? tmp + (y*tw + x)*4 : at(src, sp.x+x, sp.y+y);
			ma = 255;
			if(mask != nil)
				ma = at(mask, mp.x+x, mp.y+y)[3];
			blend(d, s, ma, op);
		}
	}
	hurt(dst, r.min.x, r.min.y, r.max.x, r.max.y);
	if(tmp != nil)
		free(tmp);
	return 0;
}

static int
iabs(int a)
{
	return a < 0 ? -a : a;
}

static int
line(ulong dstid, Pt p, Pt q, int rad, ulong srcid, Pt sp)
{
	Image *dst, *src;
	uchar c[4];
	int dx, dy, sx, sy, e, e2, i, j;

	dst = image(dstid);
	src = image(srcid);
	if(dst == nil || src == nil || rad < 0)
		return -1;
	if(rad > 64)
		rad = 64;
	/* a line that never comes near the image is a stream gone wrong */
	if(iabs(p.x) > 1<<20 || iabs(p.y) > 1<<20 || iabs(q.x) > 1<<20 || iabs(q.y) > 1<<20)
		return -1;
	memmove(c, at(src, sp.x, sp.y), 4);
	dx = iabs(q.x - p.x);
	dy = iabs(q.y - p.y);
	sx = p.x < q.x ? 1 : -1;
	sy = p.y < q.y ? 1 : -1;
	e = dx - dy;
	for(;;){
		for(j = -rad; j <= rad; j++)
			for(i = -rad; i <= rad; i++)
				put(dst, p.x+i, p.y+j, c, 255, op);
		if(p.x == q.x && p.y == q.y)
			break;
		e2 = 2*e;
		if(e2 > -dy){
			e -= dy;
			p.x += sx;
		}
		if(e2 < dx){
			e += dx;
			p.y += sy;
		}
	}
	return 0;
}

static int
ellipse(ulong dstid, ulong srcid, Pt c, int a, int b, int thick, Pt sp)
{
	Image *dst, *src;
	vlong dx, dy, f, aa, bb, ia, ib, inner;
	int x, y;

	dst = image(dstid);
	src = image(srcid);
	if(dst == nil || src == nil || a < 0 || b < 0 || a > Maxdim || b > Maxdim)
		return -1;
	if(a == 0 || b == 0)
		return 0;
	aa = (vlong)a*a;
	bb = (vlong)b*b;
	ia = (vlong)a - (ulong)thick;
	ib = (vlong)b - (ulong)thick;
	inner = -1;
	if(ia > 0 && ib > 0)
		inner = ia*ia*ib*ib;
	for(y = c.y-b; y <= c.y+b; y++)
		for(x = c.x-a; x <= c.x+a; x++){
			dx = x - c.x;
			dy = y - c.y;
			f = dx*dx*bb + dy*dy*aa;
			if(f > aa*bb)
				continue;
			if(thick != 0 && inner >= 0 &&
			   dx*dx*ib*ib + dy*dy*ia*ia <= inner)
				continue;
			put(dst, x, y, at(src, sp.x+x, sp.y+y), 255, op);
		}
	return 0;
}

static int
fontinit(ulong id, ulong n, int ascent)
{
	Font *f;
	int i;

	if(n == 0 || n > Maxglyph)
		return -1;
	f = font(id);
	for(i = 0; f == nil && i < Maxfont; i++)
		if(!fonts[i].used)
			f = &fonts[i];
	if(f == nil)
		return -1;
	if(f->px != nil)
		free(f->px);
	if(f->g != nil)
		free(f->g);
	memset(f, 0, sizeof *f);
	f->px = nil;
	f->g = malloc(n*sizeof(Glyph));
	if(f->g == nil)
		return -1;
	memset(f->g, 0, n*sizeof(Glyph));
	f->id = id;
	f->used = 1;
	f->n = n;
	f->ascent = ascent;
	return 0;
}

static int
fontchar(ulong id, ulong srcid, int c, Rect r, Pt p, int left, int width)
{
	Font *f;
	Image *src;
	Glyph *g;
	uchar *px;
	int x, y, w, h, cell;

	f = font(id);
	src = image(srcid);
	if(f == nil || src == nil || c < 0 || c >= Maxglyph)
		return -1;
	if(r.max.x < r.min.x || r.max.y < r.min.y)
		return 0;
	if(r.min.x < 0 || r.min.y < 0 || r.max.x > Maxdim || r.max.y > Maxdim)
		return -1;
	/* the game says 95 glyphs, then names them by rune (32..126) */
	if(c >= f->n){
		g = malloc((c+1)*sizeof(Glyph));
		if(g == nil)
			return -1;
		memset(g, 0, (c+1)*sizeof(Glyph));
		memmove(g, f->g, f->n*sizeof(Glyph));
		free(f->g);
		f->g = g;
		f->n = c+1;
	}
	if(f->px == nil || r.max.x > f->w || r.max.y > f->h){
		w = imax(imax(f->w, r.max.x), 1536);
		h = imax(imax(f->h, r.max.y), 32);
		px = malloc(w*h*4);
		if(px == nil)
			return -1;
		memset(px, 0, w*h*4);
		for(y = 0; y < f->h; y++)
			memmove(px + y*w*4, f->px + y*f->w*4, f->w*4);
		if(f->px != nil)
			free(f->px);
		f->px = px;
		f->w = w;
		f->h = h;
	}
	/* draw9mem reads the atlas at p; the game puts the cell in r */
	cell = p.x == 0 && p.y == 0;
	for(y = r.min.y; y < r.max.y; y++)
		for(x = r.min.x; x < r.max.x; x++)
			memmove(f->px + (y*f->w + x)*4,
				cell ? at(src, x, y) :
				at(src, p.x + x-r.min.x, p.y + y-r.min.y), 4);
	g = &f->g[c];
	g->r = r;
	g->left = left;
	g->width = width;
	g->valid = 1;
	return 0;
}

static int
string(ulong dstid, ulong srcid, ulong fontid, Pt p, Pt sp, uchar *idx, int n, ulong bgid, Pt bp)
{
	Image *dst, *src, *bg;
	Font *f;
	Glyph *g;
	uchar *s, *gp;
	int i, c, x, y, gw, gh, x0, y0;

	dst = image(dstid);
	src = image(srcid);
	f = font(fontid);
	bg = bgid == 0 ? nil : image(bgid);
	if(dst == nil || src == nil || f == nil || (bgid != 0 && bg == nil))
		return -1;
	for(i = 0; i < n; i++){
		c = idx[2*i] | idx[2*i+1]<<8;
		if(c >= f->n || !f->g[c].valid)
			continue;
		g = &f->g[c];
		gw = g->r.max.x - g->r.min.x;
		gh = g->r.max.y - g->r.min.y;
		x0 = p.x + g->left;
		y0 = p.y - f->ascent + g->r.min.y;
		if(bg != nil)
			for(y = 0; y < gh; y++)
				for(x = 0; x < gw; x++)
					put(dst, x0+x, y0+y, at(bg, bp.x+x, bp.y+y), 255, 11);
		for(y = 0; y < gh; y++)
			for(x = 0; x < gw; x++){
				gp = f->px + ((g->r.min.y+y)*f->w + g->r.min.x+x)*4;
				if(gp[3] == 0)
					continue;
				if(src->w == 1 && src->h == 1)
					s = src->px;
				else if(srcid == 0)
					s = gp;
				else
					s = at(src, sp.x+g->left+x, sp.y+g->r.min.y+y);
				put(dst, x0+x, y0+y, s, gp[3], 11);
			}
		p.x += g->width;
	}
	return 0;
}

#define NEED(k)	if(n - o < (k)){ err = "draw9: truncated message"; return -1; }
#define DO(e)	if((e) < 0){ err = "draw9: bad message"; return -1; }

int
draw9_exec(uchar *b, int n)
{
	Image *im;
	Rect r;
	uchar *p;
	int o, c, k, y, bpl;

	err = nil;
	for(o = 0; o < n; ){
		c = b[o++];
		p = b + o;
		switch(c){
		case 'O':
			NEED(1);
			op = p[0];
			o += 1;
			break;
		case 'b':
			NEED(50);
			DO(allocimage(gi(p), gi(p+9), p[13], grect(p+14), grect(p+30), gi(p+46)));
			o += 50;
			break;
		case 'A':
			NEED(13);
			o += 13;
			break;
		case 'f':
			NEED(4);
			if((ulong)gi(p) >= Maximage){
				err = "draw9: bad message";
				return -1;
			}
			unalloc(&images[gi(p)]);
			o += 4;
			break;
		case 'c':
			NEED(21);
			im = image(gi(p));
			DO(im == nil ? -1 : 0);
			im->repl = p[4];
			im->clip = grect(p+5);
			o += 21;
			break;
		case 'd':
			NEED(44);
			DO(draw(gi(p), gi(p+4), gi(p+8), grect(p+12), gpt(p+28), gpt(p+36)));
			op = 11;
			o += 44;
			break;
		case 'L':
			NEED(44);
			DO(line(gi(p), gpt(p+4), gpt(p+12), gi(p+28), gi(p+32), gpt(p+36)));
			op = 11;
			o += 44;
			break;
		case 'e':
		case 'E':
			NEED(44);
			DO(ellipse(gi(p), gi(p+4), gpt(p+8), gi(p+16), gi(p+20),
				c == 'E' ? 0 : gi(p+24), gpt(p+28)));
			op = 11;
			o += 44;
			break;
		case 'i':
			NEED(9);
			DO(fontinit(gi(p), gi(p+4), p[8]));
			o += 9;
			break;
		case 'l':
			NEED(36);
			DO(fontchar(gi(p), gi(p+4), p[8]|p[9]<<8, grect(p+10), gpt(p+26),
				(signed char)p[34], (signed char)p[35]));
			o += 36;
			break;
		case 's':
		case 'x':
			k = c == 'x' ? 12 : 0;
			NEED(46+k);
			y = p[44]|p[45]<<8;
			NEED(46+k+2*y);
			DO(string(gi(p), gi(p+4), gi(p+8), gpt(p+12), gpt(p+36), p+46+k, y,
				k ? gi(p+46) : 0, k ? gpt(p+50) : gpt(p+36)));
			op = 11;
			o += 46+k+2*y;
			break;
		case 't':
			NEED(3);
			k = p[1]|p[2]<<8;
			NEED(3+4*k);
			o += 3+4*k;
			break;
		case 'v':
			break;
		case 'w':
		case 'y':
			NEED(20);
			im = image(gi(p));
			r = grect(p+4);
			DO(im == nil || im->chan != RGBA32 || !inside(im, r) ? -1 : 0);
			o += 20;
			bpl = 4*(r.max.x - r.min.x);
			k = r.max.y - r.min.y;
			NEED(bpl*k);
			for(y = 0; y < k; y++)
				memmove(im->px + ((r.min.y+y)*im->w + r.min.x)*4, b+o+y*bpl, bpl);
			hurt(im, r.min.x, r.min.y, r.max.x, r.max.y);
			o += bpl*k;
			break;
		default:
			err = "draw9: unknown message";
			return -1;
		}
	}
	return 0;
}

char*
draw9_error(void)
{
	return err;
}

int
draw9_init(int w, int h)
{
	Rect r;

	r.min.x = r.min.y = 0;
	r.max.x = w;
	r.max.y = h;
	op = 11;
	return allocimage(0, RGBA32, 0, r, r, 0);
}

/* the screen's changed part since the last call: 0 if there is none */
int
draw9_damage(int *v)
{
	if(!damaged)
		return 0;
	damaged = 0;
	v[0] = damage.min.x;
	v[1] = damage.min.y;
	v[2] = damage.max.x;
	v[3] = damage.max.y;
	return 1;
}

uchar*
draw9_screen(int *w, int *h)
{
	*w = images[0].w;
	*h = images[0].h;
	return images[0].px;
}
