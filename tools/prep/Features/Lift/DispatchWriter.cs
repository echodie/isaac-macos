using System.Text;
using Prep.Common;

namespace Prep.Features.Lift;

// guest address -> function table for indirect calls, hashed at build time
internal static class DispatchWriter
{
    internal const int Bits = 16;
    internal const uint Multiplier = 0x9e3779b1;

    internal static void Write(IEnumerable<uint> entries, string directory)
    {
        var size = 1 << Bits;
        var keys = new uint[size];

        foreach (var entry in entries)
        {
            var slot = Slot(entry);

            while (keys[slot] != 0)
                slot = (slot + 1) & (size - 1);

            keys[slot] = entry;
        }

        var code = new StringBuilder()
            .AppendLine("#include \"lifted.h\"")
            .AppendLine("#include \"functions.h\"")
            .AppendLine()
            .AppendLine($"const uint32_t rt_dispatch_keys[{size}] = {{");

        for (var slot = 0; slot < size; slot++)
            if (keys[slot] != 0)
                code.AppendLine($"    [{slot}] = 0x{keys[slot]:x8}u,");

        code.AppendLine("};").AppendLine().AppendLine($"Lifted *const rt_dispatch_functions[{size}] = {{");

        for (var slot = 0; slot < size; slot++)
            if (keys[slot] != 0)
                code.AppendLine($"    [{slot}] = {Translator.Name(keys[slot])},");

        code.AppendLine("};");
        Output.Write(Path.Combine(directory, "dispatch.c"), code.ToString());
    }

    private static int Slot(uint va) => (int)((va * Multiplier) >> (32 - Bits));
}
