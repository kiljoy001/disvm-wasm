implement Contain;

include "sys.m";
include "draw.m";

Contain: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys := load Sys Sys->PATH;
	sys->print("contain: start\n");

	fd := sys->open("/draw/count/text", Sys->OREAD);
	if(fd == nil)
		sys->print("contain: raw /draw refused: %r\n");
	else
		sys->print("contain: LEAK raw /draw\n");

	fd = sys->open("#D/draw/count/text", Sys->OREAD);
	if(fd == nil)
		sys->print("contain: raw #D/draw refused: %r\n");
	else
		sys->print("contain: LEAK raw #D/draw\n");

	fd = sys->open("/dom/html/body/div[1]/span[1]/text", Sys->OREAD);
	if(fd == nil)
		sys->print("contain: old XPath refused: %r\n");
	else
		sys->print("contain: LEAK old XPath\n");

	fd = sys->open("/ui/count/../../draw/count/text", Sys->OREAD);
	if(fd == nil)
		sys->print("contain: traversal refused: %r\n");
	else
		sys->print("contain: LEAK traversal\n");

	if(sys->bind("#D/draw/inc/event", "/ui/count", Sys->MREPL) < 0)
		sys->print("contain: raw bind refused: %r\n");
	else
		sys->print("contain: LEAK raw bind\n");

	fd = sys->open("/ui/count/text", Sys->OWRITE);
	if(fd == nil)
		sys->print("contain: bound path failed: %r\n");
	else {
		sys->print("contain: bound /ui/count/text ok\n");
		b := array of byte "42";
		sys->write(fd, b, len b);
	}
}
