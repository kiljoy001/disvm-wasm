implement SchedulerStress;
include "sys.m";
	sys: Sys;
include "draw.m";

SchedulerStress: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

worker(c: chan of int, v: int)
{
	a := array[512] of byte;
	for(i := 0; i < len a; i++)
		a[i] = byte ((v + i) & 16rff);
	c <-= v*v + int a[0] - v;
}

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	c := chan of int;
	for(i := 0; i < 32; i++)
		spawn worker(c, i);
	sum := 0;
	for(i = 0; i < 32; i++)
		sum += <-c;
	sys->print("sched %d\n", sum);
}
