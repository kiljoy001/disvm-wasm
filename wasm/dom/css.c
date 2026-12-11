/*
 * The computed style on the server, driven by sheets in the mount.
 *
 *	default.css	built in, read-only
 *	site.css	the page's sheet
 *	user.css	the reader's sheet
 *
 * Sheets cascade in that order; within a sheet, specificity and source
 * order. The result is stored on each node; a renderer reads `.style`.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "dom.h"

typedef unsigned char uchar;
#define nil NULL

enum {
	PDisplay,
	PFontSize,
	PFontWeight,
	PFontStyle,
	PColor,
	PBackground,
	PTextAlign,
	PLineHeight,
	PMarginTop,
	PMarginRight,
	PMarginBottom,
	PMarginLeft,
	PPaddingTop,
	PPaddingRight,
	PPaddingBottom,
	PPaddingLeft,
	NP,
};

typedef struct Decl Decl;
struct Decl {
	int	prop;
	int	val;
};

typedef struct Rule Rule;
struct Rule {
	char	*sel;
	Decl	d[16];
	int	nd;
};

static Rule	*rules;
static int	nrules, arules;
static char	*sheets[3];
static unsigned	cssstamp = 1;

static const char *defaultcss =
	"head, title { display: none; }\n"
	"h1 { text-align: center; }\n"
	".lead { color: #6b665c; }\n"
	"#app { background: #f6f4ef; padding: 8px; }\n"
	".count { font-size: 24px; font-weight: 700; }\n"
	"button { color: #ffffff; background: #222222; }\n"
	".btn { padding: 8px 16px; }\n"
	"#app.hot { background: #2d6a4f; }\n";

static void setprop(Css*, int, int);
static void restyle(Node*, Css*);

static char*
trim(char *s)
{
	char *e;

	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	e = s + strlen(s);
	while(e > s && (e[-1] == ' ' || e[-1] == '\t' ||
	    e[-1] == '\n' || e[-1] == '\r'))
		*--e = 0;
	return s;
}

static int
propid(const char *s)
{
	if(strcmp(s, "display") == 0) return PDisplay;
	if(strcmp(s, "font-size") == 0) return PFontSize;
	if(strcmp(s, "font-weight") == 0) return PFontWeight;
	if(strcmp(s, "font-style") == 0) return PFontStyle;
	if(strcmp(s, "line-height") == 0) return PLineHeight;
	if(strcmp(s, "color") == 0) return PColor;
	if(strcmp(s, "background") == 0) return PBackground;
	if(strcmp(s, "text-align") == 0) return PTextAlign;
	if(strcmp(s, "margin-top") == 0) return PMarginTop;
	if(strcmp(s, "margin-right") == 0) return PMarginRight;
	if(strcmp(s, "margin-bottom") == 0) return PMarginBottom;
	if(strcmp(s, "margin-left") == 0) return PMarginLeft;
	if(strcmp(s, "padding-top") == 0) return PPaddingTop;
	if(strcmp(s, "padding-right") == 0) return PPaddingRight;
	if(strcmp(s, "padding-bottom") == 0) return PPaddingBottom;
	if(strcmp(s, "padding-left") == 0) return PPaddingLeft;
	return -1;
}

static int
parseval(int p, char *v)
{
	if(p == PColor || p == PBackground){
		if(strcmp(v, "transparent") == 0)
			return 0xFFFFFFFF;
		if(*v == '#')
			return strtoul(v + 1, nil, 16) & 0xffffff;
		return -1;
	}
	if(p == PDisplay){
		if(strcmp(v, "block") == 0) return DisplayBlock;
		if(strcmp(v, "inline") == 0) return DisplayInline;
		if(strcmp(v, "none") == 0) return DisplayNone;
		return -1;
	}
	if(p == PTextAlign){
		if(strcmp(v, "left") == 0) return AlignLeft;
		if(strcmp(v, "center") == 0) return AlignCenter;
		if(strcmp(v, "right") == 0) return AlignRight;
		return -1;
	}
	if(p == PFontStyle){
		if(strcmp(v, "italic") == 0) return 1;
		if(strcmp(v, "normal") == 0) return 0;
		return -1;
	}
	if(p == PFontWeight){
		if(strcmp(v, "bold") == 0) return 700;
		if(strcmp(v, "normal") == 0) return 400;
	}
	return atoi(v);
}

static void
setprop(Css *c, int p, int v)
{
	switch(p){
	case PDisplay: c->display = v; break;
	case PFontSize: c->fontsize = v; break;
	case PFontWeight: c->fontweight = v; break;
	case PFontStyle: c->fontstyle = v; break;
	case PColor: c->color = v; break;
	case PBackground: c->background = v; break;
	case PTextAlign: c->textalign = v; break;
	case PLineHeight: c->lineheight = v; break;
	case PMarginTop: c->margin[0] = v; break;
	case PMarginRight: c->margin[1] = v; break;
	case PMarginBottom: c->margin[2] = v; break;
	case PMarginLeft: c->margin[3] = v; break;
	case PPaddingTop: c->padding[0] = v; break;
	case PPaddingRight: c->padding[1] = v; break;
	case PPaddingBottom: c->padding[2] = v; break;
	case PPaddingLeft: c->padding[3] = v; break;
	}
}

/* ---------- sheets ---------- */

static void
nocm(char *d, const char *s)
{
	while(*s){
		if(s[0] == '/' && s[1] == '*'){
			s += 2;
			while(*s && !(s[0] == '*' && s[1] == '/'))
				s++;
			if(*s)
				s += 2;
		}else
			*d++ = *s++;
	}
	*d = 0;
}

static int
nums(char *s, int *a, int max)
{
	int n;

	n = 0;
	while(*s && n < max){
		while(*s == ' ' || *s == '\t')
			s++;
		if(*s == 0)
			break;
		a[n++] = atoi(s);
		while(*s && *s != ' ' && *s != '\t')
			s++;
	}
	return n;
}

static void
addone(Decl *d, int *nd, int p, int v)
{
	if(*nd < 16 && v >= 0){
		d[*nd].prop = p;
		d[*nd].val = v;
		(*nd)++;
	}
}

static void
adddecl(char *name, char *val, Decl *d, int *nd)
{
	int p, n, a[4], t, r, b, l;

	if(strcmp(name, "margin") == 0 || strcmp(name, "padding") == 0){
		n = nums(val, a, 4);
		if(n <= 0)
			return;
		if(n == 1) t = r = b = l = a[0];
		else if(n == 2){ t = b = a[0]; r = l = a[1]; }
		else if(n == 3){ t = a[0]; r = l = a[1]; b = a[2]; }
		else { t = a[0]; r = a[1]; b = a[2]; l = a[3]; }
		if(strcmp(name, "margin") == 0){
			addone(d, nd, PMarginTop, t);
			addone(d, nd, PMarginRight, r);
			addone(d, nd, PMarginBottom, b);
			addone(d, nd, PMarginLeft, l);
		}else{
			addone(d, nd, PPaddingTop, t);
			addone(d, nd, PPaddingRight, r);
			addone(d, nd, PPaddingBottom, b);
			addone(d, nd, PPaddingLeft, l);
		}
		return;
	}
	p = propid(name);
	if(p < 0)
		return;
	addone(d, nd, p, parseval(p, val));
}

static void
parsedecls(char *s, Decl *d, int *nd)
{
	char *e, *c, *name, *val, *p;

	while(*s){
		while(*s && (*s == ';' || isspace((uchar)*s)))
			s++;
		if(*s == 0)
			break;
		e = strchr(s, ';');
		if(e != nil)
			*e = 0;
		c = strchr(s, ':');
		if(c != nil){
			*c = 0;
			name = trim(s);
			val = trim(c + 1);
			p = strstr(val, "!important");
			if(p != nil)
				*p = 0;
			val = trim(val);
			adddecl(name, val, d, nd);
		}
		if(e == nil)
			break;
		s = e + 1;
	}
}

static void
addrule(char *sel, Decl *d, int nd)
{
	Rule *r;

	if(nrules == arules){
		arules = arules ? arules * 2 : 16;
		rules = realloc(rules, arules * sizeof *rules);
	}
	r = &rules[nrules++];
	r->sel = strdup(sel);
	r->nd = nd;
	memmove(r->d, d, nd * sizeof *d);
}

static void
parsesheet(const char *text)
{
	char *buf, *s, *b, *e, *sel, *next;
	Decl d[16];
	int nd;

	buf = malloc(strlen(text) + 1);
	nocm(buf, text);
	s = buf;
	while(*s){
		while(*s && isspace((uchar)*s))
			s++;
		if(*s == 0)
			break;
		b = strchr(s, '{');
		if(b == nil)
			break;
		*b = 0;
		e = strchr(b + 1, '}');
		if(e == nil)
			break;
		*e = 0;
		nd = 0;
		parsedecls(b + 1, d, &nd);
		for(sel = s; sel != nil; sel = next){
			next = strchr(sel, ',');
			if(next != nil)
				*next++ = 0;
			sel = trim(sel);
			if(*sel && nd > 0)
				addrule(sel, d, nd);
		}
		s = e + 1;
	}
	free(buf);
}

static void
reload(void)
{
	int i;

	for(i = 0; i < nrules; i++)
		free(rules[i].sel);
	free(rules);
	rules = nil;
	nrules = arules = 0;
	for(i = 0; i < 3; i++)
		if(sheets[i] != nil)
			parsesheet(sheets[i]);
}

void
css_init(void)
{
	sheets[0] = strdup(defaultcss);
	sheets[1] = strdup("");
	sheets[2] = strdup("");
	reload();
}

void
css_set_sheet(int idx, const char *text)
{
	if(idx < 0 || idx > 2)
		return;
	free(sheets[idx]);
	sheets[idx] = strdup(text ? text : "");
	reload();
	dom_restyle();
}

char*
css_sheet(int idx)
{
	if(idx < 0 || idx > 2)
		return "";
	return sheets[idx];
}

char*
css_sheetname(int idx)
{
	static char *n[] = { "default.css", "site.css", "user.css" };
	if(idx < 0 || idx > 2)
		return "";
	return n[idx];
}

/* ---------- matching ---------- */

static int
hasclass(Node *n, const char *cls)
{
	char *v, *p, *e;
	int len;

	v = node_attrval(n, "class");
	if(v == nil)
		return 0;
	len = strlen(cls);
	for(p = v; *p; p = e){
		while(*p == ' ')
			p++;
		e = strchr(p, ' ');
		if(e == nil)
			e = p + strlen(p);
		if(e - p == len && strncmp(p, cls, len) == 0)
			return 1;
		if(*e == 0)
			break;
		e++;
	}
	return 0;
}

static int
matchsel(Node *n, const char *sel)
{
	char tag[32], id[32], cls[32], *p, *q;
	int ntag, nid, ncls;

	ntag = nid = ncls = 0;
	p = (char*)sel;
	q = tag;
	while(*p && *p != '#' && *p != '.')
		if(q < tag + sizeof tag - 1)
			*q++ = *p++;
	*q = 0;
	ntag = q > tag;
	if(*p == '#'){
		p++;
		q = id;
		while(*p && *p != '.' && *p != '#')
			if(q < id + sizeof id - 1)
				*q++ = *p++;
		*q = 0;
		nid = q > id;
	}
	if(*p == '.'){
		p++;
		q = cls;
		while(*p && *p != '#' && *p != '.')
			if(q < cls + sizeof cls - 1)
				*q++ = *p++;
		*q = 0;
		ncls = q > cls;
	}
	if(ntag && strcmp(n->tag, tag) != 0)
		return 0;
	if(nid){
		q = node_attrval(n, "id");
		if(q == nil || strcmp(q, id) != 0)
			return 0;
	}
	if(ncls && !hasclass(n, cls))
		return 0;
	return 1;
}

static int
specof(const char *sel)
{
	int s;

	s = 0;
	if(*sel != '#' && *sel != '.')
		s += 1;
	for(; *sel; sel++){
		if(*sel == '#')
			s += 100;
		else if(*sel == '.')
			s += 10;
	}
	return s;
}

static void
inlinestyle(Node *n, Css *c, int *best)
{
	char *s, *p, *semi, *colon, *name, *val;
	Decl d[16];
	int nd, j;

	s = node_attrval(n, "style");
	if(s == nil || *s == 0)
		return;
	s = strdup(s);
	for(p = s; p != nil && *p; p = semi ? semi + 1 : nil){
		semi = strchr(p, ';');
		if(semi != nil)
			*semi = 0;
		colon = strchr(p, ':');
		if(colon == nil)
			continue;
		*colon = 0;
		name = trim(p);
		val = trim(colon + 1);
		nd = 0;
		adddecl(name, val, d, &nd);
		for(j = 0; j < nd; j++)
			if(1000 >= best[d[j].prop]){
				best[d[j].prop] = 1000;
				setprop(c, d[j].prop, d[j].val);
			}
	}
	free(s);
}

/* ---------- base and the cascade ---------- */

static void
base(Node *n, Css *parent, Css *c)
{
	memset(c, 0, sizeof *c);
	c->display = DisplayBlock;
	c->fontsize = 16;
	c->fontweight = 400;
	c->fontstyle = 0;
	c->lineheight = 20;
	c->color = 0x222222;
	c->background = 0xFFFFFFFF;
	c->textalign = AlignLeft;
	if(parent != nil){
		c->color = parent->color;
		c->fontsize = parent->fontsize;
		c->fontweight = parent->fontweight;
		c->fontstyle = parent->fontstyle;
		c->lineheight = parent->lineheight;
		c->textalign = parent->textalign;
	}
	if(strcmp(n->tag, "html") == 0 || strcmp(n->tag, "body") == 0)
		c->background = 0xffffff;
	if(strcmp(n->tag, "head") == 0 || strcmp(n->tag, "title") == 0 ||
	   strcmp(n->tag, "style") == 0 || strcmp(n->tag, "script") == 0 ||
	   strcmp(n->tag, "noscript") == 0 || strcmp(n->tag, "textarea") == 0)
		c->display = DisplayNone;
	if(strcmp(n->tag, "h1") == 0){
		c->fontsize = 32;
		c->fontweight = 700;
		c->lineheight = 40;
		c->margin[2] = 16;
	}
	if(strcmp(n->tag, "p") == 0)
		c->margin[2] = 8;
	if(strcmp(n->tag, "ul") == 0){
		c->padding[3] = 24;
		c->margin[2] = 8;
	}
	if(strcmp(n->tag, "button") == 0){
		c->display = DisplayInline;
		c->padding[0] = c->padding[2] = 4;
		c->padding[1] = c->padding[3] = 8;
	}
}

static void
restyle(Node *n, Css *parent)
{
	Css c;
	int best[NP];
	Rule *r;
	Decl *d;
	int i, j, spec;

	base(n, parent, &c);
	memset(best, 0, sizeof best);
	for(i = 0; i < nrules; i++){
		r = &rules[i];
		if(!matchsel(n, r->sel))
			continue;
		spec = specof(r->sel);
		for(j = 0; j < r->nd; j++){
			d = &r->d[j];
			if(spec >= best[d->prop]){
				best[d->prop] = spec;
				setprop(&c, d->prop, d->val);
			}
		}
	}
	inlinestyle(n, &c, best);
	if(memcmp(&c, &n->css, sizeof c) != 0){
		n->css = c;
		if(n->cssgen == 0)
			n->cssgen = 1;
		else{
			n->cssgen = ++cssstamp;
			dom_touch(n);
		}
	}
	for(i = 0; i < n->nkid; i++)
		if(!n->kid[i]->removed)
			restyle(n->kid[i], &c);
}

void
dom_restyle(void)
{
	restyle(domroot, nil);
}

int
css_format(Node *n, char *buf, int nbuf)
{
	Css *c;
	char bg[16];
	char *disp, *al, *fs;

	if(n == nil)
		return 0;
	c = &n->css;
	disp = c->display == DisplayNone ? "none" :
	    c->display == DisplayInline ? "inline" : "block";
	al = c->textalign == AlignCenter ? "center" :
	    c->textalign == AlignRight ? "right" : "left";
	fs = c->fontstyle ? "italic" : "normal";
	if(c->background == 0xFFFFFFFF)
		snprintf(bg, sizeof bg, "transparent");
	else
		snprintf(bg, sizeof bg, "#%06x", c->background & 0xffffff);
	return snprintf(buf, nbuf,
	    "display %s\n"
	    "font-size %d\n"
	    "font-weight %d\n"
	    "font-style %s\n"
	    "line-height %d\n"
	    "color #%06x\n"
	    "background %s\n"
	    "text-align %s\n"
	    "margin %d %d %d %d\n"
	    "padding %d %d %d %d\n",
	    disp, c->fontsize, c->fontweight, fs, c->lineheight,
	    c->color & 0xffffff, bg, al,
	    c->margin[0], c->margin[1], c->margin[2], c->margin[3],
	    c->padding[0], c->padding[1], c->padding[2], c->padding[3]);
}
