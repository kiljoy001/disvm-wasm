implement BigPrint;
include "sys.m";
	sys: Sys;
include "draw.m";

BigPrint: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	n := 5000;
	b := array[n] of byte;
	for(i := 0; i < n; i++)
		b[i] = byte ('a' + (i % 26));
	s := string b;
	sys->print("len %d\n", len s);
	sys->print("start %s\n", s[0:5]);
	sys->print("%s", s);
	sys->print("\n");
	t := sys->sprint("%s", s);
	sys->print("sprint %d %d\n", len t, int t[len t-1]);
}
