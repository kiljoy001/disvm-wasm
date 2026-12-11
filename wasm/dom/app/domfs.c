/*
 * domfs - the DOM as the browser pipeline's first stage.
 *
 * Walks a mounted 9P DOM (default /n/dom) and serves, at /mnt/dom:
 *
 *	S tree		flat node table for layoutfs:  B  |  T<text>
 *	S styled	the same walk with the computed style on each node
 *	S text		plain text, indented by element depth
 *	S links		empty (this DOM has no anchors yet)
 *	S gen		the root's .gen, read through on every access
 *	S ctl		write "refresh" to re-walk now, "quit" to exit
 *
 * The server computes the style; domfs does not parse CSS. It reads
 * `.style`, `.tag`, `text()` and `@id`/`@class` and lays the nodes out
 * as a stream. Layout and paint stay downstream.
 *
 *	domfs [/n/dom [mtpt]]
 */
#include <u.h>
#include <libc.h>
#include <fcall.h>
#include <thread.h>
#include <9p.h>

enum {
	Maxdepth = 64,
	Maxpath = 1024,
};

typedef struct Buf Buf;
struct Buf {
	char	*p;
	int	n;
	int	cap;
};

typedef struct Css Css;
struct Css {
	int	display;	/* 0 block, 1 inline, 2 none */
	int	align;		/* 0 left, 1 center, 2 right */
	int	fontsize;
	int	weight;
	int	margin[4];
	int	padding[4];
	ulong	color;
	ulong	bg;
	int	transparent;
};

static char	*upstream = "/n/dom";
static QLock	walklk;
static char	*tree, *styled, *text, *links;
static int	treen, styledn, textn, linksn;

int	mainstacksize = 256*1024;

static void
bufgrow(Buf *b, int need)
{
	int ncap;
	char *np;

	if(b->n + need <= b->cap)
		return;
	ncap = b->cap ? b->cap : 256;
	while(ncap < b->n + need)
		ncap *= 2;
	np = realloc(b->p, ncap);
	if(np == nil)
		sysfatal("domfs: out of memory");
	b->p = np;
	b->cap = ncap;
}

static void
bufadd(Buf *b, void *p, int n)
{
	if(n <= 0)
		return;
	bufgrow(b, n);
	memmove(b->p + b->n, p, n);
	b->n += n;
}

static void
bufputs(Buf *b, char *s)
{
	bufadd(b, s, strlen(s));
}

static void
bufputc(Buf *b, int c)
{
	char ch = c;

	bufadd(b, &ch, 1);
}

/* read a whole file; nil if it does not exist */
static char*
slurp(char *path, int *outn)
{
	int fd, n, tot, cap;
	char *p, *np;

	fd = open(path, OREAD);
	if(fd < 0)
		return nil;
	cap = 4096;
	tot = 0;
	p = malloc(cap + 1);
	if(p == nil){
		close(fd);
		return nil;
	}
	for(;;){
		if(tot == cap){
			cap *= 2;
			np = realloc(p, cap + 1);
			if(np == nil){
				free(p);
				close(fd);
				return nil;
			}
			p = np;
		}
		n = read(fd, p + tot, cap - tot);
		if(n < 0){
			free(p);
			close(fd);
			return nil;
		}
		if(n == 0)
			break;
		tot += n;
	}
	p[tot] = 0;
	close(fd);
	if(outn != nil)
		*outn = tot;
	return p;
}

/* one line of a file, without its newline; caller frees */
static char*
oneline(char *path)
{
	char *s, *e;

	s = slurp(path, nil);
	if(s == nil)
		return nil;
	e = strchr(s, '\n');
	if(e != nil)
		*e = 0;
	return s;
}

static char*
attr(char *path, char *name)
{
	char p[Maxpath];

	snprint(p, sizeof p, "%s/@%s", path, name);
	return slurp(p, nil);
}

static char*
prop(char *style, char *name, char *val, int vallen)
{
	char *p, *e, *q;
	int n;

	n = strlen(name);
	for(p = style; *p; p = e){
		e = strchr(p, '\n');
		if(e == nil)
			e = p + strlen(p);
		if(e - p > n && strncmp(p, name, n) == 0 && p[n] == ' '){
			q = p + n + 1;
			while(q < e && (*q == ' ' || *q == '\t'))
				q++;
			if(e - q >= vallen)
				return nil;
			memmove(val, q, e - q);
			val[e - q] = 0;
			return val;
		}
		if(*e == 0)
			break;
		e++;
	}
	return nil;
}

/* `margin: 8px 16px` is how .style prints it: four numbers, CSS order */
static void
shorthand(char *style, char *name, int *v)
{
	char val[64], *p;
	int a[4], n, i;

	if(prop(style, name, val, sizeof val) == nil)
		return;
	n = 0;
	for(p = val; *p && n < 4;){
		while(*p == ' ' || *p == '\t')
			p++;
		if(*p == 0)
			break;
		a[n++] = atoi(p);
		while(*p && *p != ' ' && *p != '\t')
			p++;
	}
	if(n == 0)
		return;
	if(n == 1)
		for(i = 0; i < 4; i++)
			v[i] = a[0];
	else if(n == 2){
		v[0] = v[2] = a[0];
		v[1] = v[3] = a[1];
	}else if(n == 3){
		v[0] = a[0];
		v[1] = v[3] = a[1];
		v[2] = a[2];
	}else
		for(i = 0; i < 4; i++)
			v[i] = a[i];
}

static int
numprop(char *style, char *name, int def)
{
	char v[32];

	if(style == nil || prop(style, name, v, sizeof v) == nil)
		return def;
	return atoi(v);
}

static void
readstyle(char *path, Css *c)
{
	static char *side[] = { "top", "right", "bottom", "left" };
	char *s, v[32], name[32];
	int i;

	memset(c, 0, sizeof *c);
	c->fontsize = 16;
	c->weight = 400;
	c->color = 0x222222;
	c->transparent = 1;
	s = slurp(path, nil);
	if(s == nil)
		return;
	if(prop(s, "display", v, sizeof v) != nil){
		if(strcmp(v, "inline") == 0)
			c->display = 1;
		else if(strcmp(v, "none") == 0)
			c->display = 2;
	}
	if(prop(s, "text-align", v, sizeof v) != nil){
		if(strcmp(v, "center") == 0)
			c->align = 1;
		else if(strcmp(v, "right") == 0)
			c->align = 2;
	}
	c->fontsize = numprop(s, "font-size", 16);
	c->weight = numprop(s, "font-weight", 400);
	shorthand(s, "margin", c->margin);
	shorthand(s, "padding", c->padding);
	for(i = 0; i < 4; i++){
		snprint(name, sizeof name, "margin-%s", side[i]);
		c->margin[i] = numprop(s, name, c->margin[i]);
		snprint(name, sizeof name, "padding-%s", side[i]);
		c->padding[i] = numprop(s, name, c->padding[i]);
	}
	if(prop(s, "color", v, sizeof v) != nil && v[0] == '#')
		c->color = strtoul(v + 1, nil, 16);
	if(prop(s, "background", v, sizeof v) != nil && v[0] == '#'){
		c->bg = strtoul(v + 1, nil, 16);
		c->transparent = 0;
	}
	free(s);
}

/*
 * Walk one element. `path` addresses it, `depth` is element depth,
 * `left` is the accumulated left edge in style pixels.
 */
static void
walk(char *path, int depth, int left, Buf *bt, Buf *sd, Buf *tx)
{
	Dir *d;
	Css c;
	char *tag, *text, *id, *class, kid[Maxpath], hdr[1024];
	char **name, *disp, *al, *q;
	int fd, i, j, n, nname, cap;

	if(depth > Maxdepth)
		return;
	if((q = getenv("DOMFSDEBUG")) != nil && *q != 0)
		fprint(2, "domfs: %s\n", path);
	snprint(kid, sizeof kid, "%s/.tag", path);
	tag = oneline(kid);
	if(tag == nil)
		return;
	snprint(kid, sizeof kid, "%s/text()", path);
	text = oneline(kid);
	snprint(kid, sizeof kid, "%s/.style", path);
	readstyle(kid, &c);
	id = attr(path, "id");
	class = attr(path, "class");
	if(id != nil && (q = strchr(id, '\n')) != nil)
		*q = 0;
	if(class != nil && (q = strchr(class, '\n')) != nil)
		*q = 0;

	disp = c.display == 2 ? "none" : c.display == 1 ? "inline" : "block";
	al = c.align == 1 ? "center" : c.align == 2 ? "right" : "left";

	if(c.display == 2)
		goto out;
	if(c.display == 0)
		bufputs(bt, "B\n");
	if(text != nil && *text != 0){
		for(i = 0; i < depth; i++)
			bufputc(tx, '\t');
		bufputs(tx, text);
		bufputc(tx, '\n');
		bufputc(bt, 'T');
		bufputs(bt, text);
		bufputc(bt, '\n');
	}
	snprint(hdr, sizeof hdr,
	    "N %d %s %s %s %d %d %d %d %d %d %d %d %d %d %d %d %d %s %s %s\n",
	    depth, tag, disp, al, c.fontsize, c.weight,
	    c.margin[0], c.margin[1], c.margin[2], c.margin[3],
	    c.padding[0], c.padding[1], c.padding[2], c.padding[3],
	    (int)(c.color & 0xffffff),
	    c.transparent ? -1 : (int)(c.bg & 0xffffff),
	    left, id ? id : "-", class ? class : "-", text ? text : "-");
	bufputs(sd, hdr);

	/*
	 * The listing, taken whole. Dir.name points into the buffer that
	 * dirread hands us, so copy the names before freeing it.
	 */
	fd = open(path, OREAD);
	if(fd < 0)
		goto out;
	name = nil;
	nname = cap = 0;
	while((n = dirread(fd, &d)) > 0){
		for(i = 0; i < n; i++){
			if(nname == cap){
				cap = cap ? cap * 2 : 32;
				name = realloc(name, cap * sizeof *name);
				if(name == nil)
					sysfatal("domfs: out of memory");
			}
			name[nname++] = strdup(d[i].name);
		}
		free(d);
	}
	close(fd);
	for(i = 0; i < nname; i++){
		if(name[i][0] == '.' || name[i][0] == '@' ||
		   strcmp(name[i], "text()") == 0 ||
		   strcmp(name[i], "style") == 0)
			continue;
		/* the listing already disambiguates duplicates: li, li[2], ... */
		snprint(kid, sizeof kid, "%s/%s", path, name[i]);
		walk(kid, depth + 1, left + c.margin[3] + c.padding[3],
		    bt, sd, tx);
	}
	for(j = 0; j < nname; j++)
		free(name[j]);
	free(name);
out:
	free(tag);
	free(text);
	free(id);
	free(class);
}

static void
rebuild(void)
{
	Buf bt, sd, tx;
	char root[Maxpath];

	qlock(&walklk);
	memset(&bt, 0, sizeof bt);
	memset(&sd, 0, sizeof sd);
	memset(&tx, 0, sizeof tx);
	snprint(root, sizeof root, "%s/body", upstream);
	walk(root, 0, 0, &bt, &sd, &tx);
	free(tree);
	free(styled);
	free(text);
	tree = bt.p;
	treen = bt.n;
	styled = sd.p;
	styledn = sd.n;
	text = tx.p;
	textn = tx.n;
	qunlock(&walklk);
}

static char*
genstr(void)
{
	char path[Maxpath], *s, *e;

	snprint(path, sizeof path, "%s/body/.gen", upstream);
	s = slurp(path, nil);
	if(s == nil)
		return strdup("0");
	e = strchr(s, '\n');
	if(e != nil)
		*e = 0;
	return s;
}

static void
fsread(Req *r)
{
	char *aux = r->fid->file->aux;
	char *s;

	if(strcmp(aux, "gen") == 0){
		s = genstr();
		readbuf(r, s, strlen(s));
		free(s);
		respond(r, nil);
		return;
	}
	qlock(&walklk);
	if(strcmp(aux, "tree") == 0)
		readbuf(r, tree, treen);
	else if(strcmp(aux, "styled") == 0)
		readbuf(r, styled, styledn);
	else if(strcmp(aux, "text") == 0)
		readbuf(r, text, textn);
	else if(strcmp(aux, "links") == 0)
		readbuf(r, links, linksn);
	else {
		qunlock(&walklk);
		respond(r, "no such file");
		return;
	}
	qunlock(&walklk);
	respond(r, nil);
}

static void
fswrite(Req *r)
{
	char *aux = r->fid->file->aux;

	if(strcmp(aux, "ctl") == 0){
		if(r->ifcall.count >= 4 &&
		   strncmp(r->ifcall.data, "quit", 4) == 0){
			r->ofcall.count = r->ifcall.count;
			respond(r, nil);
			exits(nil);	/* a server thread exit leaves the rest parked */
		}
		rebuild();
		r->ofcall.count = r->ifcall.count;
		respond(r, nil);
		return;
	}
	respond(r, "read-only");
}

static void
usage(void)
{
	fprint(2, "usage: domfs [dom-mountpoint [mtpt]]\n");
	exits("usage");
}

void
main(int argc, char **argv)
{
	Srv s;
	File *f;
	static struct {
		char	*name;
		ulong	mode;
	} files[] = {
		{ "tree", 0444 }, { "styled", 0444 }, { "text", 0444 },
		{ "links", 0444 }, { "gen", 0444 }, { "ctl", 0222 },
	};
	int i;

	ARGBEGIN{
	default:
		usage();
	}ARGEND
	if(argc > 0)
		upstream = argv[0];
	rebuild();
	if(argc <= 1){
		/* no mountpoint: dump the walk, for testing */
		write(1, tree, treen);
		exits(nil);
	}

	memset(&s, 0, sizeof s);
	s.tree = alloctree("dom", "dom", DMDIR|0555, nil);
	if(s.tree == nil)
		sysfatal("domfs: alloctree: %r");
	for(i = 0; i < nelem(files); i++){
		f = createfile(s.tree->root, files[i].name, "dom",
		    files[i].mode, files[i].name);
		if(f == nil)
			sysfatal("domfs: create %s: %r", files[i].name);
		closefile(f);
	}
	s.read = fsread;
	s.write = fswrite;
	postmountsrv(&s, "domfs", argv[1], MREPL);
	exits(nil);
}
