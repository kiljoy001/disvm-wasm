implement MathCheck;
include "sys.m";
	sys: Sys;
include "math.m";
	math: Math;
include "draw.m";

MathCheck: module
{
	init: fn(nil: ref Draw->Context, nil: list of string);
};

check(name: string, got, want: real)
{
	if(got - want > 1e-10 || want - got > 1e-10)
		raise "fail:math-" + name;
}

init(nil: ref Draw->Context, nil: list of string)
{
	sys = load Sys Sys->PATH;
	math = load Math Math->PATH;
	if(math == nil)
		raise "fail:math-load";

	check("sin0", math->sin(0.0), 0.0);
	check("cos0", math->cos(0.0), 1.0);
	check("tan0", math->tan(0.0), 0.0);
	check("asin0", math->asin(0.0), 0.0);
	check("acos1", math->acos(1.0), 0.0);
	check("atan1", math->atan(1.0), math->Pi / 4.0);
	check("atan2", math->atan2(1.0, 1.0), math->Pi / 4.0);
	check("exp0", math->exp(0.0), 1.0);
	check("log1", math->log(1.0), 0.0);
	check("log10", math->log10(100.0), 2.0);
	check("pow10", math->pow10(3), 1000.0);
	check("pow", math->pow(2.0, 10.0), 1024.0);
	check("sqrt", math->sqrt(9.0), 3.0);
	check("cosh0", math->cosh(0.0), 1.0);
	check("sinh0", math->sinh(0.0), 0.0);
	check("tanh0", math->tanh(0.0), 0.0);
	check("cbrt", math->cbrt(27.0), 3.0);
	check("log1p", math->log1p(0.0), 0.0);
	check("expm1", math->expm1(0.0), 0.0);
	check("fmod", math->fmod(5.0, 3.0), 2.0);
	check("hypot", math->hypot(3.0, 4.0), 5.0);
	check("fabs", math->fabs(-2.5), 2.5);
	check("ceil", math->ceil(1.2), 2.0);
	check("floor", math->floor(1.8), 1.0);
	check("rint", math->rint(1.5), 2.0);
	check("copysign", math->copysign(2.0, -1.0), -2.0);
	check("fdim", math->fdim(5.0, 3.0), 2.0);
	check("fmax", math->fmax(2.0, 7.0), 7.0);
	check("fmin", math->fmin(2.0, 7.0), 2.0);
	check("log1p2", math->log1p(1.0), math->log(2.0));
	check("erf0", math->erf(0.0), 0.0);
	check("erfc0", math->erfc(0.0), 1.0);
	(ip, fp) := math->modf(3.5);
	if(ip != 3 || fp < 0.49 || fp > 0.51)
		raise "fail:math-modf";
	if(math->finite(1.0) != 1 || math->finite(1.0 / 0.0) != 0)
		raise "fail:math-finite";
	if(math->isnan(0.0) != 0 || math->isnan(math->NaN) == 0)
		raise "fail:math-isnan";
	xs := array[3] of real;
	xs[0] = 1.0; xs[1] = -2.0; xs[2] = 3.0;
	check("dot", math->dot(xs, xs), 14.0);
	check("norm1", math->norm1(xs), 6.0);
	check("norm2", math->norm2(xs), math->sqrt(14.0));
	if(math->iamax(xs) != 2)
		raise "fail:math-iamax";
	sys->print("mathcheck-ok\n");
}
