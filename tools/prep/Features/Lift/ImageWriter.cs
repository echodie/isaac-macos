using System.Text;
using Prep.Common;
using Prep.Common.Pe;
using Prep.Common.Pe.Models;

namespace Prep.Features.Lift;

internal static class ImageWriter
{
    internal static void Write(PeImage image, string directory)
    {
        Output.Write(Path.Combine(directory, "image.bin"), image.Memory.Span);

        var tls = image.Tls;
        var code = new StringBuilder()
            .AppendLine("#pragma once")
            .AppendLine()
            .AppendLine("#include <stdint.h>")
            .AppendLine()
            .AppendLine($"#define IMAGE_BASE 0x{image.ImageBase:x}u")
            .AppendLine($"#define IMAGE_SIZE 0x{image.SizeOfImage:x}u")
            .AppendLine($"#define IMAGE_ENTRY 0x{image.EntryPoint:x}u")
            .AppendLine($"#define IMAGE_STACK_RESERVE 0x{image.StackReserve:x}u")
            .AppendLine($"#define IMAGE_TLS_START 0x{tls?.DataStart ?? 0:x}u")
            .AppendLine($"#define IMAGE_TLS_END 0x{tls?.DataEnd ?? 0:x}u")
            .AppendLine($"#define IMAGE_TLS_INDEX 0x{tls?.IndexVa ?? 0:x}u")
            .AppendLine($"#define IMAGE_TLS_ZERO_FILL 0x{tls?.ZeroFill ?? 0:x}u")
            .AppendLine()
            .AppendLine($"static const uint32_t image_tls_callbacks[] = {{ {string.Join(", ", (tls?.Callbacks ?? []).Select(static va => $"0x{va:x}u").DefaultIfEmpty("0"))} }};")
            .AppendLine()
            .AppendLine("static const struct { uint32_t va, size; uint16_t protect; } image_sections[] = {");

        foreach (var section in image.Sections)
            code.AppendLine($"    {{ 0x{section.Va:x}u, 0x{section.Size:x}u, 0x{Protect(section):x2} }}, // {section.Name}");

        code.AppendLine("};");
        Output.Write(Path.Combine(directory, "image.h"), code.ToString());
    }

    private static uint Protect(PeSection section) => (section.IsExecutable, section.IsWritable) switch
    {
        (true, true) => 0x40,
        (true, false) => 0x20,
        (false, true) => 0x04,
        _ => 0x02,
    };
}
