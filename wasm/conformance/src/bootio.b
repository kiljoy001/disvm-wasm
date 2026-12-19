implement BootIO;
include "sys.m";
	sys: Sys;
include "draw.m";

BootIO: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	fd := sys->open("/boot/boundstest32.dis", Sys->OREAD);
	if(fd == nil)
		raise "fail:open";
	(ok, d) := sys->fstat(fd);
	if(ok < 0 || d.name != "boundstest32.dis" || d.length != big 1665)
		raise "fail:fstat";
	buf := array[8] of byte;
	n := sys->read(fd, buf, len buf);
	if(n != 8 || int buf[0] != 16rc0 || int buf[1] != 16r0c ||
	   int buf[2] != 16r80 || int buf[3] != 16r30)
		raise "fail:read";
	dir := sys->open("/boot", Sys->OREAD);
	if(dir == nil)
		raise "fail:dir-open";
	(cnt, dd) := sys->dirread(dir);
	if(cnt < 5 || dd == nil)
		raise "fail:dirread";
	found := 0;
	for(i := 0; i < cnt; i++)
		if(dd[i].name == "boundstest32.dis")
			found = 1;
	if(found == 0)
		raise "fail:dir-missing";
	sys->print("bootio-ok %d\n", cnt > 0);
}
