/*
 * A small HTML subset loader: tags, attributes, text, comments.
 * Enough for the demo pages, not a conforming parser.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "dom.h"

#define nil NULL
typedef unsigned char uchar;
#define nelem(x) (sizeof(x)/sizeof((x)[0]))

static int
isname(int c)
{
	return isalnum(c) || c == '-' || c == '_' || c == ':' || c == '.';
}

/* script/style/textarea hold raw text until their close tag */
static int
israw(const char *tag)
{
	return strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 ||
	    strcmp(tag, "textarea") == 0;
}

static int
isvoid(const char *tag)
{
	return strcmp(tag, "br") == 0 || strcmp(tag, "img") == 0 ||
	    strcmp(tag, "hr") == 0 || strcmp(tag, "input") == 0 ||
	    strcmp(tag, "meta") == 0 || strcmp(tag, "link") == 0;
}

static void
unescape(char *s)
{
	char *r, *w;

	r = w = s;
	while(*r){
		if(strncmp(r, "&amp;", 5) == 0){ *w++ = '&'; r += 5; continue; }
		if(strncmp(r, "&lt;", 4) == 0){ *w++ = '<'; r += 4; continue; }
		if(strncmp(r, "&gt;", 4) == 0){ *w++ = '>'; r += 4; continue; }
		if(strncmp(r, "&quot;", 6) == 0){ *w++ = '"'; r += 6; continue; }
		if(strncmp(r, "&#39;", 5) == 0){ *w++ = '\''; r += 5; continue; }
		if(strncmp(r, "&nbsp;", 6) == 0){ *w++ = ' '; r += 6; continue; }
		*w++ = *r++;
	}
	*w = 0;
}

static void
addtext(Node *n, char *s)
{
	char *e, buf[4096];

	while(*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	e = s + strlen(s);
	while(e > s && (e[-1] == ' ' || e[-1] == '\t' ||
	    e[-1] == '\n' || e[-1] == '\r'))
		*--e = 0;
	if(*s == 0)
		return;
	if(n->text != nil && *n->text){
		snprintf(buf, sizeof buf, "%s %s", n->text, s);
		free(n->text);
		n->text = strdup(buf);
	}else{
		free(n->text);
		n->text = strdup(s);
	}
}

/*
 * Parse into `parent' as a fragment (parent != nil), or build a whole
 * page and set domroot (parent == nil). A fragment's top-level text
 * becomes the parent's text; its elements become the parent's children.
 */
static int
parse(const char *src, Node *parent, char *err, int errlen)
{
	char buf[8192], tag[64], an[64], av[256], text[4096];
	char *p, *q, *s;
	Node *stack[64], *n;
	int sp, self, i, qc, base;

	if(strlen(src) >= sizeof buf){
		snprintf(err, errlen, "fragment too large");
		return -1;
	}
	strcpy(buf, src);
	base = 0;
	if(parent != nil){
		stack[0] = parent;
		sp = 1;
		base = 1;
	}else{
		domroot = nil;
		sp = 0;
	}
	p = buf;
	while(*p){
		if(*p != '<'){
			s = p;
			while(*p && *p != '<')
				p++;
			if(sp > 0){
				i = p - s;
				if(i >= (int)sizeof text)
					i = sizeof text - 1;
				memmove(text, s, i);
				text[i] = 0;
				unescape(text);
				addtext(stack[sp-1], text);
			}
			continue;
		}
		if(p[1] == '!'){
			q = strstr(p, "-->");
			if(q != nil)
				p = q + 3;
			else{
				q = strchr(p, '>');
				p = q ? q + 1 : p + 2;
			}
			continue;
		}
		if(p[1] == '/'){
			p += 2;
			i = 0;
			while(isname((uchar)*p) && i < (int)sizeof tag - 1)
				tag[i++] = *p++;
			tag[i] = 0;
			while(*p && *p != '>')
				p++;
			if(*p)
				p++;
			while(sp > base){
				n = stack[--sp];
				if(strcmp(n->tag, tag) == 0)
					break;
			}
			continue;
		}
		p++;
		i = 0;
		while(isname((uchar)*p) && i < (int)sizeof tag - 1)
			tag[i++] = *p++;
		tag[i] = 0;
		if(tag[0] == 0){
			while(*p && *p != '>')
				p++;
			if(*p)
				p++;
			continue;
		}
		n = node_mk(tag, nil, sp > 0 ? stack[sp-1] : nil);
		if(domroot == nil)
			domroot = n;
		self = 0;
		for(;;){
			while(*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
				p++;
			if(*p == '>'){
				p++;
				break;
			}
			if(*p == '/' && p[1] == '>'){
				p += 2;
				self = 1;
				break;
			}
			if(*p == 0)
				break;
			i = 0;
			while(isname((uchar)*p) && i < (int)sizeof an - 1)
				an[i++] = *p++;
			an[i] = 0;
			while(*p == ' ' || *p == '\t')
				p++;
			av[0] = 0;
			if(*p == '='){
				p++;
				while(*p == ' ' || *p == '\t')
					p++;
				i = 0;
				if(*p == '"' || *p == '\''){
					qc = *p++;
					while(*p && *p != qc && i < (int)sizeof av - 1)
						av[i++] = *p++;
					av[i] = 0;
					if(*p == qc)
						p++;
				}else{
					while(*p && *p != ' ' && *p != '>' &&
					    *p != '/' && i < (int)sizeof av - 1)
						av[i++] = *p++;
					av[i] = 0;
				}
				unescape(av);
			}
			if(an[0])
				node_attr(n, an, av);
		}
		if(!self && !isvoid(tag) && israw(tag)){
			/*
			 * Raw text: no tags inside, no entities. Everything up
			 * to the close tag is the node's text, so a script can
			 * contain <, > and &.
			 */
			char close[32];
			char *e;

			snprintf(close, sizeof close, "</%s", tag);
			e = strstr(p, close);
			if(e == nil)
				e = p + strlen(p);
			i = e - p;
			if(i > 0){
				char *t = malloc(i + 1);
				if(t != nil){
					memmove(t, p, i);
					t[i] = 0;
					free(n->text);
					n->text = t;
				}
			}
			/* skip the close tag as well; script is not on the stack */
			e = strchr(e, '>');
			p = e != nil ? e + 1 : p + strlen(p);
			continue;
		}
		if(!self && !isvoid(tag) && sp < (int)nelem(stack))
			stack[sp++] = n;
	}
	if(parent == nil && domroot == nil){
		snprintf(err, errlen, "empty page");
		return -1;
	}
	return 0;
}

int
dom_parse_html(const char *src, char *err, int errlen)
{
	return parse(src, nil, err, errlen);
}

int
dom_parse_fragment(const char *src, Node *parent, char *err, int errlen)
{
	return parse(src, parent, err, errlen);
}
