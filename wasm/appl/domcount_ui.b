implement DomCountUI;

include "sys.m";
include "draw.m";

# The applet knows only the semantic namespace the outer layer binds:
# a counter text file and an increment event.  There is no page tree,
# no XPath and no DOM name here.
COUNTPATH: con "/ui/count/text";
INCPATH: con "/ui/inc/event";

DomCountUI: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys := load Sys Sys->PATH;
	text := sys->open(COUNTPATH, Sys->OWRITE);
	if(text == nil)
		raise "fail:open count";
	event := sys->open(INCPATH, Sys->OREAD);
	if(event == nil)
		raise "fail:open inc";

	# initialise the drawn widget, then report through the console
	z := array of byte "0";
	if(sys->write(text, z, len z) != len z)
		raise "fail:init count";
	sys->print("count 0\n");

	buf := array[64] of byte;
	count := 0;
	for(;;) {
		n := sys->read(event, buf, len buf);
		if(n <= 0)
			break;
		count++;
		s := sys->sprint("%d", count);
		b := array of byte s;
		if(sys->write(text, b, len b) != len b)
			break;
		sys->print("count %d\n", count);
	}
}
