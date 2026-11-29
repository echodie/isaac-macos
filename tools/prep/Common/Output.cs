using System.Text;

namespace Prep.Common;

// a generated file keeps its date when nothing in it changed, so the build recompiles only what did
internal static class Output
{
    internal static void Write(string path, string text) => Write(path, Encoding.UTF8.GetBytes(text));

    internal static void Write(string path, ReadOnlySpan<byte> bytes)
    {
        if (File.Exists(path) && File.ReadAllBytes(path).AsSpan().SequenceEqual(bytes))
            return;

        File.WriteAllBytes(path, bytes.ToArray());
    }
}
