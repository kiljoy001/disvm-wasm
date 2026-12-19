using DisVM;
using System.Text;

if (args.Length < 1)
{
    Console.Error.WriteLine("usage: differential-runner module.dis [budget] [wordbits]");
    return 2;
}
int bits = args.Length > 2 ? int.Parse(args[2]) : 32;
WordSize wordSize = bits == 64 ? WordSize.Bits64 : WordSize.Bits32;
long budget = args.Length > 1 ? long.Parse(args[1]) : 10_000_000;
string sandbox = Path.Combine(Path.GetTempPath(), "disvm-diff-" + Guid.NewGuid().ToString("N"));
Directory.CreateDirectory(sandbox);
var output = new StringWriter();
var stdout = Console.OpenStandardOutput();
var stderr = Console.OpenStandardError();

void EmitStdout()
{
    byte[] bytes = Encoding.UTF8.GetBytes(output.ToString());
    stdout.Write(bytes, 0, bytes.Length);
    stdout.Flush();
}
void EmitErr(string s)
{
    byte[] bytes = Encoding.UTF8.GetBytes(s + "\n");
    stderr.Write(bytes, 0, bytes.Length);
    stderr.Flush();
}

try
{
    DisModule module;
    try
    {
        module = DisModule.Load(args[0], wordSize);
    }
    catch (Exception e)
    {
        EmitErr($"LOADFAIL {e.GetType().Name}: {e.Message}");
        return 0;
    }
    try
    {
        var vm = new DisVm(wordSize, output);
        vm.RegisterNativeModule(SysNative.Create(output, sandbox));
        vm.RegisterNativeModule(MathNative.Create());
        var result = vm.Run(module, budget, new[] { "test" });
        EmitStdout();
        EmitErr($"EXIT rc={result.ExitCode} msg={result.ExitMessage ?? ""}");
    }
    catch (Exception e)
    {
        EmitStdout();
        EmitErr($"THROW {e.GetType().Name}: {e.Message}");
    }
    return 0;
}
finally
{
    try { Directory.Delete(sandbox, true); } catch { }
}
