implement Replay;

# Write recorded draw9 streams to the draw device, one file a write.

include "sys.m";
	sys: Sys;
include "draw.m";

Replay: module
{
	init:	fn(ctxt: ref Draw->Context, args: list of string);
};

init(nil: ref Draw->Context, args: list of string)
{
	sys = load Sys Sys->PATH;
	out := sys->open("/dev/draw/0/data", Sys->OWRITE);
	for(args = tl args; args != nil; args = tl args){
		fd := sys->open(hd args, Sys->OREAD);
		(ok, d) := sys->fstat(fd);
		if(ok < 0){
			sys->print("%s: %r\n", hd args);
			return;
		}
		b := array[int d.length] of byte;
		n := sys->readn(fd, b, len b);
		if(sys->write(out, b, n) != n)
			sys->print("%s: %r\n", hd args);
	}
}
