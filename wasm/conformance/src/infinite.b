implement InfiniteLoop;
include "sys.m";
	sys: Sys;
include "draw.m";

InfiniteLoop: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	n := 0;
	for(;;)
		n++;
}
