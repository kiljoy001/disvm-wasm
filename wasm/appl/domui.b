implement DomUI;
include "sys.m";
	sys: Sys;
include "draw.m";

DomUI: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	sys->print("domui start\n");
	fd := sys->open("/ui/count/text", Sys->OWRITE);
	if(fd == nil) {
		sys->print("ui open failed: %r\n");
		return;
	}
	sys->print("ui open ok\n");
	b := array of byte "11";
	if(sys->write(fd, b, len b) != len b)
		sys->print("ui write failed: %r\n");
	else
		sys->print("ui wrote\n");
}
