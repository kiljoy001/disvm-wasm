implement Tables;

# Initialised data: the loader fills these arrays from the module's data
# section, every element after the first included.

include "sys.m";
	sys: Sys;
include "draw.m";

Tables: module
{
	init:	fn(ctxt: ref Draw->Context, args: list of string);
};

words := array[] of {"zero", "one", "two", "three", "four"};
pairs := array[] of {("a", 1), ("b", 2), ("c", 3)};
mixed := array[] of {(1, "x", 2, "y"), (3, "z", 4, "w")};
bytes := array[] of {byte 1, byte 2, byte 3};
bigs := array[] of {big 1, big 16r100000000, big -1};
reals := array[] of {2.5, 1.5, -2.25};
ints := array[] of {10, 20, 30, 40};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	for(i := 0; i < len words; i++)
		sys->print("%s ", words[i]);
	sys->print("\n");
	for(i = 0; i < len pairs; i++){
		(s, n) := pairs[i];
		sys->print("%s=%d ", s, n);
	}
	sys->print("\n");
	for(i = 0; i < len mixed; i++){
		(a, b, c, d) := mixed[i];
		sys->print("%d%s%d%s ", a, b, c, d);
	}
	sys->print("\n");
	for(i = 0; i < len bytes; i++)
		sys->print("%d %bd %g %d\n", int bytes[i], bigs[i], reals[i], ints[i]);
}
