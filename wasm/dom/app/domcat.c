#include <u.h>
#include <libc.h>

enum { Width = 72 };

static char*
readfile(char *path)
{
	int fd, n, tot;
	char *b;

	fd = open(path, OREAD);
	if(fd < 0)
		return nil;
	b = malloc(8192);
	if(b == nil){
		close(fd);
		return nil;
	}
	tot = 0;
	while(tot < 8191 && (n = read(fd, b+tot, 8191-tot)) > 0)
		tot += n;
	close(fd);
	if(tot < 0){
		free(b);
		return nil;
	}
	b[tot] = 0;
	return b;
}

static char*
field(char *style, char *key, char *def)
{
	static char val[128];
	char *p;
	int k, n;

	if(style == nil || key == nil)
		return def;
	k = strlen(key);
	for(p = style; (p = strstr(p, key)) != nil; p += k){
		if(p != style && p[-1] != '\n')
			continue;
		p += k;
		while(*p == ' ')
			p++;
		n = 0;
		while(*p && *p != '\n' && n < (int)sizeof val - 1)
			val[n++] = *p++;
		val[n] = 0;
		return val;
	}
	return def;
}

static int
numfield(char *style, char *key, int def)
{
	char *v;

	v = field(style, key, nil);
	if(v == nil)
		return def;
	return atoi(v);
}

static void
spaces(int n)
{
	while(n-- > 0)
		print(" ");
}

static void
wrap(char *s, int ind, int width)
{
	char *p, *e;
	int n, first, save;

	if(width < 20)
		width = 20;
	first = 1;
	for(p = s; *p; ){
		while(*p == ' ' || *p == '\n' || *p == '\t')
			p++;
		if(*p == 0)
			break;
		e = p;
		while(*e && *e != ' ' && *e != '\n' && *e != '\t')
			e++;
		n = e - p;
		if(!first && ind + n > width){
			print("\n");
			spaces(ind);
			first = 1;
		}
		if(first){
			spaces(ind);
			first = 0;
		}else
			print(" ");
		save = *e;
		*e = 0;
		print("%s", p);
		*e = save;
		p = e;
	}
	print("\n");
}

static void
center(char *s, int ind)
{
	int n, pad;

	n = strlen(s);
	pad = (Width - n) / 2;
	if(pad < ind)
		pad = ind;
	spaces(pad);
	print("%s\n", s);
}

static void
render(char *path, int depth)
{
	char p[1024], c[1024], *style, *tag, *text, *disp, *align;
	int pl, ml, mb, ind, i, j, k;
	Dir *all;

	snprint(p, sizeof p, "%s/.style", path);
	style = readfile(p);
	if(style == nil)
		return;
	disp = field(style, "display", "block");
	if(strcmp(disp, "none") == 0){
		free(style);
		return;
	}
	snprint(p, sizeof p, "%s/.tag", path);
	tag = readfile(p);
	if(tag == nil)
		tag = strdup("?");
	snprint(p, sizeof p, "%s/text()", path);
	text = readfile(p);
	if(text == nil)
		text = strdup("");
	pl = numfield(style, "padding-left", 0);
	ml = numfield(style, "margin-left", 0);
	mb = numfield(style, "margin-bottom", 0);
	align = field(style, "text-align", "left");
	ind = depth * 2 + (pl + ml) / 8;

	if(*text){
		if(strcmp(align, "center") == 0){
			print("\n");
			center(text, ind);
			print("\n");
		}else if(strcmp(align, "right") == 0){
			spaces(Width - (int)strlen(text) > ind ? Width - (int)strlen(text) : ind);
			print("%s\n", text);
		}else if(strcmp(tag, "button") == 0){
			spaces(ind);
			print("[%s]\n", text);
		}else if(strcmp(tag, "li") == 0){
			spaces(ind);
			print("* %s\n", text);
		}else{
			wrap(text, ind, Width - ind);
			if(mb > 0)
				print("\n");
		}
	}

	i = open(path, OREAD);
	if(i >= 0){
		while((k = dirread(i, &all)) > 0){
			for(j = 0; j < k; j++){
				if((all[j].qid.type & QTDIR) == 0)
					continue;
				snprint(c, sizeof c, "%s/%s", path, all[j].name);
				render(c, depth + 1);
			}
			free(all);
		}
		close(i);
	}
	free(style);
	free(tag);
	free(text);
}

void
main(int argc, char **argv)
{
	char root[512];

	if(argc > 1)
		snprint(root, sizeof root, "%s/body", argv[1]);
	else
		snprint(root, sizeof root, "/n/dom/body");
	render(root, 0);
	exits(nil);
}
