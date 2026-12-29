
/*
 * The application profile's scheduler, appended to emu/port/dis.c.
 *
 * There is one thread and it belongs to the page, so no Prog may hold it.
 * A Prog that sleeps or reads input that has not come is parked: taken off
 * the run queue with its reply still to be written.  dis_step runs what can
 * run, for a slice, and says when it wants to be called again.
 */
extern int	app_mustwait(Chan*);
extern int	app_inputready(void);
extern int	app_takeinput(uchar*, int);

typedef struct Park Park;
struct Park
{
	Prog	*p;
	ulong	wake;		/* a sleep's end */
	Array	*buf;		/* a read's buffer, held until it is answered */
	int	n;
	WORD	*ret;
	Park	*next;
};

static Park	*parked;
static Park	*parking;	/* asked for by the instruction now running */
static int	rootpid;

static void
dis_ready(Prog *p)
{
	rootpid = p->pid;
}

static Park*
newpark(void)
{
	Park *k;

	k = mallocz(sizeof(Park), 1);
	if(k == nil)
		error(exNomem);
	k->p = currun();
	parking = k;
	R.IC = 1;	/* the slice ends with this instruction */
	return k;
}

void
dis_parksleep(int ms)
{
	Park *k;

	if(ms < 0)
		ms = 0;
	k = newpark();
	k->wake = osmillisec() + ms;
}

/* true if the read has to wait, and will be answered later */
int
dis_parkread(int fd, Array *buf, int n, WORD *ret)
{
	Fgrp *f;
	Park *k;
	Heap *h;

	f = up->env->fgrp;
	if(n == 0 || fd < 0 || fd > f->maxfd || f->fd[fd] == nil ||
	   (f->fd[fd]->mode != OREAD && f->fd[fd]->mode != ORDWR) || !app_mustwait(f->fd[fd]))
		return 0;
	k = newpark();
	h = D2H(buf);
	h->ref++;
	poolimmutable(h);	/* the frame that named it is about to go */
	k->buf = buf;
	k->n = n;
	k->ret = ret;
	return 1;
}

static void
freepark(Park *k)
{
	Heap *h;

	if(k->buf != nil){
		h = D2H(k->buf);
		poolmutable(h);
		destroy(k->buf);
	}
	free(k);
}

static void
wakepark(Park **l)
{
	Park *k;
	Prog *p;

	k = *l;
	*l = k->next;
	p = k->p;
	p->addrun = nil;
	addrun(p);
	freepark(k);
}

/* killprog calls this for a Prog that is parked: it runs again, to die */
static void
unpark(Prog *p)
{
	Park **l;

	for(l = &parked; *l != nil; l = &(*l)->next)
		if((*l)->p == p){
			wakepark(l);
			return;
		}
}

/* wake what is due; how long until the next sleep ends, or -1 */
static long
wakeparked(void)
{
	Park **l, *k;
	long left, least;
	ulong now;

	least = -1;
	now = osmillisec();
	for(l = &parked; (k = *l) != nil; ){
		if(k->buf != nil){
			if(app_inputready()){
				*k->ret = app_takeinput(k->buf->data, k->n);
				wakepark(l);
				continue;
			}
		}else{
			left = (long)(k->wake - now);
			if(left <= 0){
				wakepark(l);
				continue;
			}
			if(least < 0 || left < least)
				least = left;
		}
		l = &k->next;
	}
	return least;
}

static void
collect(void)
{
	up->type = BusyGC;
	pushrun(up->prog);
	rungc(isched.head);
	up->type = Interp;
	delrunq(up->prog);
}

int
dis_step(int ms)
{
	/* static: a local would not outlive a longjmp on wasm */
	static int begun, turns, gccounter;
	static ulong end;
	static Prog *r;
	Park **l;
	Osenv *o;
	long left;

	if(!begun){
		begun = 1;
		startup();
	}
	end = osmillisec() + ms;
	up->nerr = 0;
	while(waserror()){
		if(parking != nil){
			freepark(parking);
			parking = nil;
		}
		if(handler(up->env->errstr) == 0){
			propex(currun(), up->env->errstr);
			progexit();
		}
		up->env = &up->defenv;
	}
	for(;;){
		if(progpid(rootpid) == nil){
			up->nerr = 0;
			cleanexit(0);
		}
		if((++turns&7) == 0 || isched.runhd == nil || parked != nil){
			left = wakeparked();
			if(isched.runhd == nil){
				up->nerr = 0;
				if(parked == nil)
					exits("all processes are blocked (deadlock)");
				/* idle: a good time to look for cycles */
				if((++gccounter&7) == 0 && isched.head != nil)
					collect();
				return left;
			}
			if((long)(osmillisec() - end) >= 0){
				up->nerr = 0;
				return 0;
			}
		}
		r = isched.runhd;
		o = r->osenv;
		up->env = o;
		FPrestore(&o->fpu);
		r->xec(r);
		FPsave(&o->fpu);
		if(parking != nil){
			parking->p = r;
			delrun(Pdebug);
			r->addrun = unpark;
			for(l = &parked; *l != nil; l = &(*l)->next)
				;
			*l = parking;
			parking = nil;
		}else if(r == isched.runhd && isched.runhd != isched.runtl){
			isched.runhd = r->link;
			r->link = nil;
			isched.runtl->link = r;
			isched.runtl = r;
		}
		up->env = &up->defenv;
		if(isched.runhd != nil && ((++gccounter&0xFF) == 0 || memlow()))
			collect();
	}
}

/* give the program its arguments: init(ctxt: ref Draw->Context, args: list of string) */
void
dis_args(char *args, int nargs)
{
	Prog *p;
	List *head, *l, **tail;
	Heap *h;
	int i;

	p = progpid(rootpid);
	if(p == nil || p->R.M->m->entryt->size < 40)
		return;
	head = H;
	tail = &head;
	for(i = 0; i < nargs; i++){
		h = nheap(sizeof(List) + IBY2WD - sizeof(((List*)0)->data));
		h->t = &Tlist;
		Tlist.ref++;
		l = H2D(List*, h);
		l->t = &Tptr;
		Tptr.ref++;
		l->tail = H;
		*(String**)l->data = c2string(args, strlen(args));
		*tail = l;
		tail = &l->tail;
		args += strlen(args) + 1;
	}
	*(List**)(p->R.FP + 36) = head;
}
