implement DomApp;

#
# The application layer. It does not know HTML, CSS or pixels: it opens
# the button's event file, blocks, and writes the count and a class back
# into the same tree. The server does the restyle.
#
#	domapp [address [mountpoint]]
#
include "sys.m";
include "draw.m";

sys: Sys;

DomApp: module
{
	PATH: con "/dis/domapp.dis";
	init: fn(nil: ref Draw->Context, args: list of string);
};

init(nil: ref Draw->Context, args: list of string)
{
	addr, mtpt: string;
	fd: int;
	c: Sys->Connection;
	ev, txt, cls: ref Sys->FD;
	buf: array of byte;
	r, n: int;
	s: string;

	sys = load Sys Sys->PATH;
	if(sys == nil)
		return;

	addr = "tcp!127.0.0.1!5642";
	mtpt = "/n/dom";
	args = tl args;
	if(args != nil){
		addr = hd args;
		args = tl args;
	}
	if(args != nil)
		mtpt = hd args;

	(fd, c) = sys->dial(addr, nil);
	if(fd < 0){
		sys->print("domapp: dial %s: %r\n", addr);
		return;
	}
	sys->create(mtpt, Sys->OREAD, Sys->DMDIR|8r777);
	if(sys->mount(c.dfd, nil, mtpt, Sys->MREPL, "") < 0){
		sys->print("domapp: mount %s: %r\n", mtpt);
		return;
	}
	ev = sys->open(mtpt+"/body/div[@id=\"app\"]/button/.event", Sys->OREAD);
	txt = sys->open(mtpt+"/body/div[@id=\"app\"]/p[1]/text()", Sys->OWRITE);
	cls = sys->open(mtpt+"/body/div[@id=\"app\"]/@class", Sys->OWRITE);
	if(ev == nil || txt == nil || cls == nil){
		sys->print("domapp: open: %r\n");
		return;
	}

	sys->print("domapp: %s at %s\n", addr, mtpt);
	buf = array[64] of byte;
	n = 0;
	for(;;){
		r = sys->read(ev, buf, len buf);
		if(r <= 0)
			break;
		n++;
		s = sys->sprint("%d", n);
		b := array of byte s;
		sys->write(txt, b, len b);
		if(n % 2 == 1)
			s = "card hot";
		else
			s = "card";
		b = array of byte s;
		sys->write(cls, b, len b);
		sys->print("domapp: count %d\n", n);
	}
}
