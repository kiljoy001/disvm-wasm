implement StackDepth;
include "sys.m";
	sys: Sys;
include "draw.m";

StackDepth: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

recurse(n: int): int
{
	if(n <= 0)
		return 0;
	return 1 + recurse(n - 1);
}

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	sys->print("stack %d\n", recurse(2000));
}
