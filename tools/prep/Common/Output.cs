using System.Text;

namespace Prep.Common;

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
