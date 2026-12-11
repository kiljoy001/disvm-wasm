#include <stdio.h>
#include <string.h>
#include "dom.h"

static void
pval(Val *v)
{
	int i;

	switch(v->kind){
	case VNode:
		printf("node 0x%x <%s> \"%s\"\n", v->node->uid, v->node->tag,
		    v->node->text);
		break;
	case VCtx:
		printf("ctx %d\n", v->nset);
		for(i = 0; i < v->nset; i++)
			printf("  %08d 0x%x <%s> \"%s\"\n", i,
			    v->set[i]->uid, v->set[i]->tag, v->set[i]->text);
		break;
	case VAttr: {
		Node *n = v->node;
		char *val = "";
		for(i = 0; i < n->nattr; i++)
			if(strcmp(n->attr[i].name, v->attr) == 0)
				val = n->attr[i].val;
		printf("attr %s=%s\n", v->attr, val);
		break;
	}
	case VText:
		printf("text \"%s\"\n", v->node->text);
		break;
	case VTag:
		printf("tag %s\n", v->node->tag);
		break;
	case VUid:
		printf("uid 0x%x\n", v->node->uid);
		break;
	case VGen:
		printf("gen 0\n");
		break;
	case VEvent:
		printf("event\n");
		break;
	case VStyle: {
		char buf[512];
		css_format(v->node, buf, sizeof buf);
		printf("%s", buf);
		break;
	}
	case VSheet:
		printf("%s", css_sheet(v->sheet));
		break;
	}
}

int
main(int argc, char **argv)
{
	char err[256];
	Val v;
	int i;

	dom_init();
	if(argc < 2){
		printf("usage: domtest path ...\n");
		return 1;
	}
	for(i = 1; i < argc; i++){
		if(eval_path(argv[i], &v, err, sizeof err) < 0){
			printf("%s: %s\n", argv[i], err);
			continue;
		}
		printf("%s:\n", argv[i]);
		pval(&v);
		val_free(&v);
	}
	return 0;
}
