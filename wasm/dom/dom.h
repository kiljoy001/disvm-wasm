#ifndef DOM_H
#define DOM_H

/* A small DOM and the path grammar from DOM-PATH.md. */

typedef struct Attr Attr;
struct Attr {
	char	*name;
	char	*val;
};

enum {
	DisplayBlock,
	DisplayInline,
	DisplayNone,
};

enum {
	AlignLeft,
	AlignCenter,
	AlignRight,
};

typedef struct Css Css;
struct Css {
	int	display;
	int	fontsize;
	int	fontweight;
	int	fontstyle;
	int	lineheight;
	unsigned color;		/* 0xRRGGBB */
	unsigned background;	/* 0xFFFFFFFF is transparent */
	int	textalign;
	int	margin[4];	/* top right bottom left */
	int	padding[4];
};

typedef struct Node Node;
struct Node {
	unsigned uid;
	unsigned gen;		/* this node's own version */
	unsigned sgen;		/* subtree version: latest change below */
	int	removed;	/* tombstone: uid is never reused */
	int	freed;		/* slot on the free list */
	int	special;	/* SStyle for the sheet directory */
	void	*evq;		/* host event queue, unused in the engine */
	Css	css;		/* computed style */
	unsigned cssgen;	/* style version */
	char	*tag;
	char	*text;
	Attr	attr[16];
	int	nattr;
	Node	*parent;
	Node	*kid[32];	/* an element's children, in document order */
	int	nkid;
	Node	*next;		/* free list */
};

enum {
	VNode,
	VCtx,
	VAttr,
	VText,
	VTag,
	VUid,
	VGen,
	VWait,
	VEvent,
	VStyle,
	VSheet,
	VHtml,
	VMove,
	VNew,
};

enum {
	SStyle = 1,	/* the style/ directory */
};

typedef struct Val Val;
struct Val {
	int	kind;
	Node	*node;
	char	*attr;
	int	sheet;		/* VSheet index */
	Node	**set;
	int	nset;
};

extern Node *domroot;
extern unsigned domstamp;

void	dom_init(void);
void	dom_reset(void);
void	dom_add_style(void);
int	dom_load(const char *html, char *err, int errlen);
int	dom_load_file(const char *path, char *err, int errlen);
int	dom_parse_html(const char *html, char *err, int errlen);
int	dom_parse_fragment(const char *html, Node *parent, char *err, int errlen);

void	val_free(Val*);
void	val_copy(Val*, const Val*);
int	val_step(const Val*, const char*, Val*, char*, int);
int	eval_path(const char*, Val*, char*, int);

/* node helpers */
Node*	node_mk(const char *tag, const char *text, Node *parent);
void	node_attr(Node *n, const char *name, const char *val);
Node*	node_child(Node *n, const char *tag, int any, int nth,
	    char *err, int errlen);
int	node_descendants(Node *n, Node ***out);
int	node_matches(Node *n, const char *pred, char *err, int errlen);

char*	node_attrval(Node *n, const char *name);
Node*	dom_by_id(Node *n, const char *id);
void	dom_touch(Node *n);
void	dom_settext(Node *n, const char *s);
void	dom_setattr(Node *n, const char *name, const char *val);
void	dom_remove(Node *n);

void	dom_restyle(void);
void	dom_rmattr(Node *n, const char *name);
void	dom_clear_children(Node *n);
int	dom_move(Node *n, Node *np);
int	dom_reclaim(int (*held)(Node*));
int	dom_resolve(const char *path, Val *out, char *err, int errlen);
extern void	(*domnotify)(void);	/* called after every touch */
int	css_format(Node *n, char *buf, int nbuf);

void	css_init(void);
void	css_set_sheet(int idx, const char *text);
char*	css_sheet(int idx);
char*	css_sheetname(int idx);

const char	*val_kindname(int kind);

#endif
