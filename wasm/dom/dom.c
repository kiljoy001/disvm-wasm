#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dom.h"

#define nelem(x) (sizeof(x)/sizeof((x)[0]))
#define nil NULL
typedef unsigned uint;

Node *domroot;
unsigned domstamp = 1;

static Node pool[512];
static Node *freehead;		/* freed slots, reused for new nodes */
static int npool;
static unsigned nextuid;

/* ---------- build ---------- */

Node*
node_mk(const char *tag, const char *text, Node *parent)
{
	Node *n;

	if(freehead != nil){
		n = freehead;
		freehead = n->next;
	}else if(npool < (int)nelem(pool))
		n = &pool[npool++];
	else
		return nil;
	memset(n, 0, sizeof *n);
	n->uid = nextuid++;
	n->gen = n->sgen = 1;
	n->tag = strdup(tag);
	n->text = text ? strdup(text) : strdup("");
	n->parent = parent;
	if(parent != nil && parent->nkid < (int)nelem(parent->kid))
		parent->kid[parent->nkid++] = n;
	return n;
}

void
node_attr(Node *n, const char *name, const char *val)
{
	if(n == nil || n->nattr >= (int)nelem(n->attr))
		return;
	n->attr[n->nattr].name = strdup(name);
	n->attr[n->nattr].val = strdup(val ? val : "");
	n->nattr++;
}

static const char *defaultpage =
	"<html><head><title>Vaultfall</title></head><body>"
	"<h1>Vaultfall</h1>"
	"<p id=\"intro\" class=\"lead\">A party of three descends the vault.</p>"
	"<div id=\"app\" class=\"card\">"
	"<p id=\"n\" class=\"count\">0</p>"
	"<button id=\"inc\" class=\"btn\">increment</button>"
	"</div>"
	"<ul class=\"menu\"><li>one</li><li>two</li><li>three</li></ul>"
	"</body></html>";

void
dom_reset(void)
{
	npool = 0;
	freehead = nil;
	nextuid = 0x100;
	domroot = nil;
}

void
dom_add_style(void)
{
	Node *st;

	if(domroot == nil)
		return;
	st = node_mk("style", "", domroot);
	st->special = SStyle;
}

int
dom_load(const char *html, char *err, int errlen)
{
	char ebuf[256];

	dom_reset();
	if(dom_parse_html(html, err ? err : ebuf, err ? errlen : sizeof ebuf) < 0)
		return -1;
	dom_add_style();
	dom_restyle();
	return 0;
}

int
dom_load_file(const char *path, char *err, int errlen)
{
	FILE *f;
	char buf[8192];
	size_t n;

	f = fopen(path, "r");
	if(f == nil){
		snprintf(err, errlen, "%s: cannot open", path);
		return -1;
	}
	n = fread(buf, 1, sizeof buf - 1, f);
	fclose(f);
	buf[n] = 0;
	return dom_load(buf, err, errlen);
}

void
dom_init(void)
{
	char err[256];

	dom_reset();
	if(dom_parse_html(defaultpage, err, sizeof err) < 0)
		fprintf(stderr, "dom: %s\n", err);
	dom_add_style();
	css_init();
	dom_restyle();
}

/* ---------- node helpers ---------- */

static int
tagmatch(Node *n, const char *tag, int any)
{
	return any || strcmp(n->tag, tag) == 0;
}

Node*
node_child(Node *n, const char *tag, int any, int nth, char *err, int errlen)
{
	int i, seen;

	if(n == nil){
		snprintf(err, errlen, "no node");
		return nil;
	}
	seen = 0;
	for(i = 0; i < n->nkid; i++){
		if(n->kid[i]->removed || !tagmatch(n->kid[i], tag, any))
			continue;
		seen++;
		if(nth == 0 || seen == nth)
			return n->kid[i];
	}
	snprintf(err, errlen, "no child %s", tag);
	return nil;
}

static int
countdesc(Node *n)
{
	int i, k;

	k = 1;
	for(i = 0; i < n->nkid; i++)
		if(!n->kid[i]->removed)
			k += countdesc(n->kid[i]);
	return k;
}

static void
filldesc(Node *n, Node **p, int *k)
{
	int i;

	p[(*k)++] = n;
	for(i = 0; i < n->nkid; i++)
		if(!n->kid[i]->removed)
			filldesc(n->kid[i], p, k);
}

int
node_descendants(Node *n, Node ***out)
{
	Node **v;
	int k;

	if(n == nil)
		return 0;
	k = countdesc(n);
	v = malloc(k * sizeof *v);
	if(v == nil)
		return 0;
	k = 0;
	filldesc(n, v, &k);
	*out = v;
	return k;
}

/* ---------- predicates ---------- */

enum {
	PNone,
	PPos,
	PHas,
	PEq,
	PContains,
};

typedef struct Pred Pred;
struct Pred {
	int	kind;
	int	nth;
	char	name[64];
	char	val[128];
};

static void
parsepred(const char *s, Pred *p, char *err, int errlen)
{
	char name[64], val[128], *eq, *q;

	memset(p, 0, sizeof *p);
	p->kind = PNone;
	if(s == nil || *s == 0)
		return;
	if(*s >= '0' && *s <= '9'){
		p->kind = PPos;
		p->nth = atoi(s);
		return;
	}
	if(s[0] == '@'){
		snprintf(name, sizeof name, "%s", s + 1);
		eq = strchr(name, '=');
		if(eq != nil){
			*eq++ = 0;
			q = eq;
			if(*q == '"')
				q++;
			snprintf(val, sizeof val, "%s", q);
			q = strrchr(val, '"');
			if(q != nil)
				*q = 0;
			p->kind = PEq;
			snprintf(p->name, sizeof p->name, "%s", name);
			snprintf(p->val, sizeof p->val, "%s", val);
			return;
		}
		p->kind = PHas;
		snprintf(p->name, sizeof p->name, "%s", name);
		return;
	}
	if(strncmp(s, "contains(@", 10) == 0){
		snprintf(name, sizeof name, "%s", s + 10);
		eq = strchr(name, ',');
		if(eq == nil){
			snprintf(err, errlen, "bad predicate");
			return;
		}
		*eq++ = 0;
		q = eq;
		if(*q == '"')
			q++;
		snprintf(val, sizeof val, "%s", q);
		q = strrchr(val, '"');
		if(q != nil)
			*q = 0;
		p->kind = PContains;
		snprintf(p->name, sizeof p->name, "%s", name);
		snprintf(p->val, sizeof p->val, "%s", val);
		return;
	}
	snprintf(err, errlen, "bad predicate");
}

char*
node_attrval(Node *n, const char *name)
{
	int i;

	for(i = 0; i < n->nattr; i++)
		if(strcmp(n->attr[i].name, name) == 0)
			return n->attr[i].val;
	return nil;
}

int
node_matches(Node *n, const char *pred, char *err, int errlen)
{
	Pred p;
	char *v;

	parsepred(pred, &p, err, errlen);
	if(*err != 0)
		return 0;
	switch(p.kind){
	case PNone:
		return 1;
	case PHas:
		return node_attrval(n, p.name) != nil;
	case PEq:
		v = node_attrval(n, p.name);
		return v != nil && strcmp(v, p.val) == 0;
	case PContains:
		v = node_attrval(n, p.name);
		return v != nil && strstr(v, p.val) != nil;
	default:
		return 1;
	}
}

Node*
dom_by_id(Node *n, const char *id)
{
	Node *x;
	int i;

	if(n == nil)
		return nil;
	if(node_attrval(n, "id") != nil && strcmp(node_attrval(n, "id"), id) == 0)
		return n;
	for(i = 0; i < n->nkid; i++)
		if((x = dom_by_id(n->kid[i], id)) != nil)
			return x;
	return nil;
}

void	(*domnotify)(void);

/*
 * A change stamps the node and every ancestor. gen is the node's own
 * version; sgen is the latest stamp in its subtree. A directory's
 * qid.vers is sgen, a file's is gen.
 */
void
dom_touch(Node *n)
{
	Node *p;
	unsigned s;

	if(n == nil || n->removed)
		return;
	s = ++domstamp;
	n->gen = s;
	for(p = n; p != nil; p = p->parent)
		p->sgen = s;
	if(domnotify != nil)
		domnotify();
}

void
dom_settext(Node *n, const char *s)
{
	if(n == nil)
		return;
	free(n->text);
	n->text = strdup(s ? s : "");
	dom_touch(n);
}

void
dom_setattr(Node *n, const char *name, const char *val)
{
	int i;

	if(n == nil)
		return;
	for(i = 0; i < n->nattr; i++)
		if(strcmp(n->attr[i].name, name) == 0){
			free(n->attr[i].val);
			n->attr[i].val = strdup(val ? val : "");
			dom_touch(n);
			dom_restyle();
			return;
		}
	node_attr(n, name, val);
	dom_touch(n);
	dom_restyle();
}

void
dom_rmattr(Node *n, const char *name)
{
	int i;

	if(n == nil)
		return;
	for(i = 0; i < n->nattr; i++)
		if(strcmp(n->attr[i].name, name) == 0){
			free(n->attr[i].name);
			free(n->attr[i].val);
			memmove(n->attr + i, n->attr + i + 1,
			    (n->nattr - i - 1) * sizeof n->attr[0]);
			n->nattr--;
			dom_touch(n);
			dom_restyle();
			return;
		}
}

void
dom_clear_children(Node *n)
{
	if(n == nil)
		return;
	while(n->nkid > 0)
		dom_remove(n->kid[0]);
}

/* append n under np; refuse cycles and a full parent */
int
dom_move(Node *n, Node *np)
{
	Node *p;
	int i;

	if(n == nil || np == nil || n == np || n->removed || np->removed)
		return -1;
	if(np->special != 0 || (np->parent == nil && n->parent != nil))
		return -1;
	for(p = np; p != nil; p = p->parent)
		if(p == n)
			return -1;		/* into its own subtree */
	if(np->nkid >= (int)nelem(np->kid))
		return -1;
	p = n->parent;
	if(p != nil){
		for(i = 0; i < p->nkid; i++)
			if(p->kid[i] == n){
				memmove(p->kid + i, p->kid + i + 1,
				    (p->nkid - i - 1) * sizeof p->kid[0]);
				p->nkid--;
				break;
			}
	}
	n->parent = np;
	np->kid[np->nkid++] = n;
	dom_touch(n);
	dom_touch(p);
	dom_restyle();
	return 0;
}

/*
 * Free tombstoned nodes that no fid or parked read still holds, so the
 * pool can be reused. `held' is the server's reference scan: the node
 * graph does not know about connections.
 */
int
dom_reclaim(int (*held)(Node*))
{
	Node *n;
	int i, k, freed;

	freed = 0;
	for(i = 0; i < npool; i++){
		n = &pool[i];
		if(n->freed || !n->removed)
			continue;
		if(held(n))
			continue;
		for(k = 0; k < n->nkid; k++)
			n->kid[k]->parent = nil;
		free(n->tag);
		free(n->text);
		for(k = 0; k < n->nattr; k++){
			free(n->attr[k].name);
			free(n->attr[k].val);
		}
		n->tag = nil;
		n->text = nil;
		n->nattr = 0;
		n->nkid = 0;
		n->freed = 1;
		n->next = freehead;
		freehead = n;
		freed++;
	}
	return freed;
}

/* walk a path from the root, for the control files */
int
dom_resolve(const char *path, Val *out, char *err, int errlen)
{
	char buf[1024], *s, *e;
	Val cur, nx;

	if(strlen(path) >= sizeof buf){
		snprintf(err, errlen, "path too long");
		return -1;
	}
	strcpy(buf, path);
	memset(&cur, 0, sizeof cur);
	cur.kind = VNode;
	cur.node = domroot;
	s = buf;
	for(;;){
		while(*s == '/')
			s++;
		if(*s == 0)
			break;
		e = strchr(s, '/');
		if(e != nil)
			*e = 0;
		if(val_step(&cur, s, &nx, err, errlen) < 0){
			val_free(&cur);
			return -1;
		}
		val_free(&cur);
		cur = nx;
		if(e == nil)
			break;
		s = e + 1;
	}
	*out = cur;
	return 0;
}

/*
 * Detach and tombstone. The uid stays reserved, so a stale fid can tell
 * "removed" from "never existed" and a new node never reuses the id.
 */
void
dom_remove(Node *n)
{
	Node *p;
	int i;

	if(n == nil || n->removed)
		return;
	p = n->parent;
	if(p != nil){
		for(i = 0; i < p->nkid; i++)
			if(p->kid[i] == n){
				memmove(p->kid + i, p->kid + i + 1,
				    (p->nkid - i - 1) * sizeof p->kid[0]);
				p->nkid--;
				break;
			}
	}
	n->removed = 1;
	n->parent = nil;
	for(i = 0; i < n->nkid; i++)
		dom_remove(n->kid[i]);
	dom_touch(p);
	dom_restyle();
}

/* ---------- values ---------- */

const char*
val_kindname(int kind)
{
	switch(kind){
	case VNode: return "node";
	case VCtx: return "ctx";
	case VAttr: return "attr";
	case VText: return "text";
	case VTag: return "tag";
	case VUid: return "uid";
	case VGen: return "gen";
	case VWait: return "wait";
	case VEvent: return "event";
	case VStyle: return "style";
	case VSheet: return "sheet";
	case VHtml: return "html";
	case VMove: return "move";
	case VNew: return "new";
	}
	return "?";
}

void
val_free(Val *v)
{
	if(v->kind == VCtx && v->set != nil)
		free(v->set);
	memset(v, 0, sizeof *v);
}

void
val_copy(Val *dst, const Val *src)
{
	*dst = *src;
	if(src->kind == VCtx && src->nset > 0){
		dst->set = malloc(src->nset * sizeof *dst->set);
		memmove(dst->set, src->set, src->nset * sizeof *dst->set);
	}
}

static int
uidcmp(const void *a, const void *b)
{
	Node *x, *y;

	x = *(Node**)a;
	y = *(Node**)b;
	return x->uid < y->uid ? -1 : x->uid > y->uid ? 1 : 0;
}

/* union of a pre-order-ish set, by uid; input need not be sorted */
static void
set_union(Node ***out, int *n, Node **v, int nv)
{
	int i;

	for(i = 0; i < nv; i++){
		*out = realloc(*out, (*n + 1) * sizeof **out);
		(*out)[(*n)++] = v[i];
	}
	if(*n > 1){
		qsort(*out, *n, sizeof **out, uidcmp);
		for(i = 1; i < *n; ){
			if((*out)[i]->uid == (*out)[i-1]->uid){
				memmove(*out + i, *out + i + 1,
				    (*n - i - 1) * sizeof **out);
				(*n)--;
			}else
				i++;
		}
	}
}

static void
expand_desc(Node ***out, int *n, Node *x)
{
	Node **d;
	int k;

	k = node_descendants(x, &d);
	if(k > 0){
		set_union(out, n, d, k);
		free(d);
	}
}

/* A set of one is just that node. */
static void
setout(Node **set, int nset, Val *out)
{
	if(nset == 1){
		out->kind = VNode;
		out->node = set[0];
		free(set);
	}else{
		out->kind = VCtx;
		out->set = set;
		out->nset = nset;
	}
}

static int
alldigits(const char *s)
{
	if(*s == 0)
		return 0;
	for(; *s; s++)
		if(*s < '0' || *s > '9')
			return 0;
	return 1;
}

/* ---------- steps ---------- */

static int
filestep(const Val *in, const char *name, Val *out, char *err, int errlen)
{
	Node *n;

	n = in->node;
	out->node = n;
	if(strcmp(name, "text()") == 0){
		out->kind = VText;
		return 0;
	}
	if(strcmp(name, ".uid") == 0){
		out->kind = VUid;
		return 0;
	}
	if(strcmp(name, ".tag") == 0){
		out->kind = VTag;
		return 0;
	}
	if(strcmp(name, ".gen") == 0){
		out->kind = VGen;
		return 0;
	}
	if(strcmp(name, ".style") == 0){
		out->kind = VStyle;
		return 0;
	}
	if(strcmp(name, ".html") == 0){
		out->kind = VHtml;
		return 0;
	}
	if(strcmp(name, ".new") == 0){
		out->kind = VNew;
		return 0;
	}
	if(strcmp(name, ".move") == 0){
		out->kind = VMove;
		return 0;
	}
	if(strcmp(name, ".wait") == 0){
		out->kind = VWait;
		return 0;
	}
	if(strcmp(name, ".event") == 0){
		out->kind = VEvent;
		return 0;
	}
	if(name[0] == '@'){
		for(int i = 0; i < n->nattr; i++)
			if(strcmp(n->attr[i].name, name + 1) == 0){
				out->kind = VAttr;
				out->attr = n->attr[i].name;
				return 0;
			}
		snprintf(err, errlen, "no attribute %s", name + 1);
		return -1;
	}
	snprintf(err, errlen, "not a file: %s", name);
	return -1;
}

int
val_step(const Val *in, const char *name, Val *out, char *err, int errlen)
{
	char base[256], pred[128], *p, *q;
	Node *n, *x, **v, **set;
	int i, j, any, amp, nth, nset, nv;
	Pred pr;

	memset(out, 0, sizeof *out);
	*err = 0;
	if(in->kind == VAttr || in->kind == VText || in->kind == VTag ||
	   in->kind == VUid || in->kind == VGen || in->kind == VWait ||
	   in->kind == VEvent || in->kind == VHtml || in->kind == VMove ||
	   in->kind == VNew){
		snprintf(err, errlen, "not a directory");
		return -1;
	}
	if(strcmp(name, ".") == 0){
		val_copy(out, in);
		return 0;
	}
	if(strcmp(name, "..") == 0){
		if(in->kind == VNode){
			out->kind = VNode;
			out->node = in->node->parent ? in->node->parent : in->node;
			return 0;
		}
		set = nil;
		nset = 0;
		for(i = 0; i < in->nset; i++){
			n = in->set[i];
			x = n->parent ? n->parent : n;
			set_union(&set, &nset, &x, 1);
		}
		setout(set, nset, out);
		return 0;
	}

	/* base[pred]& */
	snprintf(base, sizeof base, "%s", name);
	amp = 0;
	p = base + strlen(base);
	if(p > base && p[-1] == '&'){
		amp = 1;
		*--p = 0;
	}
	pred[0] = 0;
	p = strrchr(base, '[');
	if(p != nil && base[strlen(base)-1] == ']'){
		snprintf(pred, sizeof pred, "%s", p + 1);
		q = strrchr(pred, ']');
		if(q != nil)
			*q = 0;
		*p = 0;
	}
	any = strcmp(base, "*") == 0;

	if(in->kind == VNode){
		n = in->node;
		/*
		 * `#<uid>` is the stable name of a child (or of the node
		 * itself): remove a sibling and the `li[2]` names shift, the
		 * uids do not. A client that holds a reference uses this.
		 */
		if(base[0] == '#'){
			unsigned u;
			Node *x;

			u = strtoul(base + 1, nil, 16);
			x = nil;
			if(n->uid == u)
				x = n;
			else
				for(i = 0; i < n->nkid; i++)
					if(n->kid[i]->uid == u){
						x = n->kid[i];
						break;
					}
			if(x == nil){
				snprintf(err, errlen, "no node with uid %s", base + 1);
				return -1;
			}
			if(pred[0] != 0 || amp){
				snprintf(err, errlen, "predicate on a uid");
				return -1;
			}
			out->kind = VNode;
			out->node = x;
			return 0;
		}
		if(n->special == SStyle){
			int s = -1;
			if(strcmp(base, "default.css") == 0) s = 0;
			else if(strcmp(base, "site.css") == 0) s = 1;
			else if(strcmp(base, "user.css") == 0) s = 2;
			if(s >= 0){
				if(pred[0] != 0 || amp){
					snprintf(err, errlen, "not a directory");
					return -1;
				}
				out->kind = VSheet;
				out->node = n;
				out->sheet = s;
				return 0;
			}
		}
		if(!any && (base[0] == '@' || strcmp(base, "text()") == 0 ||
		    strncmp(base, ".", 1) == 0)){
			if(pred[0] != 0 || amp){
				snprintf(err, errlen, "predicate on a file");
				return -1;
			}
			return filestep(in, base, out, err, errlen);
		}
		memset(&pr, 0, sizeof pr);
		parsepred(pred, &pr, err, errlen);
		if(*err != 0)
			return -1;
		nth = pr.kind == PPos ? pr.nth : 0;
		x = nil;
		for(i = 0, j = 0; i < n->nkid; i++){
			if(!tagmatch(n->kid[i], base, any))
				continue;
			if(pr.kind == PPos){
				j++;
				if(j == nth){
					x = n->kid[i];
					break;
				}
				continue;
			}
			if(node_matches(n->kid[i], pred, err, errlen)){
				x = n->kid[i];
				break;
			}
			if(*err != 0)
				return -1;
		}
		if(x == nil){
			snprintf(err, errlen, "no match: %s", name);
			return -1;
		}
		if(!amp){
			out->kind = VNode;
			out->node = x;
			return 0;
		}
		set = nil;
		nset = 0;
		expand_desc(&set, &nset, x);
		setout(set, nset, out);
		return 0;
	}

	/* numeric name selects a listing entry, 0-based */
	if(pred[0] == 0 && !any && alldigits(base)){
		int idx = atoi(base);
		if(idx < 0 || idx >= in->nset){
			snprintf(err, errlen, "index out of range");
			return -1;
		}
		x = in->set[idx];
		set = nil;
		nset = 0;
		if(amp)
			expand_desc(&set, &nset, x);
		else
			set_union(&set, &nset, &x, 1);
		setout(set, nset, out);
		return 0;
	}

	/* context step */
	set = nil;
	nset = 0;
	for(i = 0; i < in->nset; i++){
		n = in->set[i];
		v = nil;
		nv = 0;
		for(j = 0; j < n->nkid; j++)
			if(tagmatch(n->kid[j], base, any)){
				nv++;
				v = realloc(v, nv * sizeof *v);
				v[nv-1] = n->kid[j];
			}
		if(nv > 0){
			set_union(&set, &nset, v, nv);
			free(v);
		}
	}
	if(nset == 0){
		free(set);
		snprintf(err, errlen, "no match: %s", name);
		return -1;
	}
	/* predicate on the union */
	parsepred(pred, &pr, err, errlen);
	if(*err != 0){
		free(set);
		return -1;
	}
	if(pr.kind == PPos){
		if(pr.nth < 1 || pr.nth > nset){
			free(set);
			snprintf(err, errlen, "position out of range");
			return -1;
		}
		x = set[pr.nth-1];
		free(set);
		set = nil;
		nset = 0;
		set_union(&set, &nset, &x, 1);
	}else if(pr.kind != PNone){
		nv = 0;
		for(i = 0; i < nset; i++)
			if(node_matches(set[i], pred, err, errlen))
				set[nv++] = set[i];
		nset = nv;
		if(nset == 0){
			free(set);
			snprintf(err, errlen, "no match: %s", name);
			return -1;
		}
	}
	if(amp){
		v = nil;
		nv = 0;
		for(i = 0; i < nset; i++)
			expand_desc(&v, &nv, set[i]);
		free(set);
		set = v;
		nset = nv;
	}
	setout(set, nset, out);
	return 0;
}

int
eval_path(const char *path, Val *out, char *err, int errlen)
{
	char buf[1024], *p, *s;
	Val cur, next;
	int r;

	snprintf(buf, sizeof buf, "%s", path);
	cur.kind = VNode;
	cur.node = domroot;
	*err = 0;
	s = buf;
	while(*s == '/')
		s++;
	while(*s != 0){
		p = strchr(s, '/');
		if(p != nil)
			*p++ = 0;
		if(*s != 0){
			r = val_step(&cur, s, &next, err, errlen);
			val_free(&cur);
			if(r < 0)
				return -1;
			cur = next;
		}
		if(p == nil)
			break;
		s = p;
		while(*s == '/')
			s++;
	}
	*out = cur;
	return 0;
}
