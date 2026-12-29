#:property PublishAot=false
#:project ../../../draw9-sharp/Draw9/Draw9.csproj
// The reference pixels for run_draw9.py: each stream through Draw9MemoryTarget.
using System.Security.Cryptography;
using Draw9;

foreach (var file in args)
{
    var target = Draw9MemoryTarget.Create(1024, 600);
    int rc = Draw9Codec.Execute(new Draw9Connection(target), File.ReadAllBytes(file), out _);
    var px = target.Pixels(0, out _, out _)!;
    var rgba = new byte[px.Length * 4];
    for (int i = 0; i < px.Length; i++)
        System.Buffers.Binary.BinaryPrimitives.WriteUInt32BigEndian(rgba.AsSpan(i * 4), px[i]);
    Console.WriteLine($"{Path.GetFileName(file)} {Convert.ToHexStringLower(SHA256.HashData(rgba))} {(rc < 0 ? 1 : 0)}");
}
