implement DomTest;
include "sys.m";
	sys: Sys;
include "draw.m";

DomTest: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	sys->print("domtest start\n");
	fd := sys->open("/dom/html/body/div[1]/span[1]/text", Sys->OWRITE);
	if(fd == nil) {
		sys->print("open failed: %r\n");
		return;
	}
	sys->print("open ok\n");
	b := array of byte "7";
	if(sys->write(fd, b, len b) != len b)
		sys->print("write failed\n");
	else
		sys->print("wrote\n");
}
