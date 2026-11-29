using System.Text;
using Prep.Common;
using Prep.Common.Pe;

namespace Prep.Features.Lift;

// iat slots plus a weak fatal stub per import; a host definition replaces the stub
internal static class ImportWriter
{
    internal static void Write(PeImage image, string directory)
    {
        var code = new StringBuilder()
            .AppendLine("#include \"lifted.h\"")
            .AppendLine("#include \"functions.h\"")
            .AppendLine("#include \"runtime.h\"")
            .AppendLine()
            .AppendLine("const RtImport rt_imports[] = {");

        foreach (var import in image.Imports)
            code.AppendLine($"    {{ 0x{import.Slot:x8}u, \"{import.Dll}\", \"{import.Name}\", {(Translator.IsData(import) ? "0" : Translator.ImportName(import))} }},");

        code.AppendLine("};")
            .AppendLine($"const uint32_t rt_import_count = {image.Imports.Length};")
            .AppendLine();

        foreach (var import in image.Imports.Where(static import => !Translator.IsData(import)).DistinctBy(Translator.ImportName))
            code.AppendLine($"__attribute__((weak)) void {Translator.ImportName(import)}(Cpu *c) {{ rt_missing(c, \"{import.Dll}\", \"{import.Name}\"); }}");

        Output.Write(Path.Combine(directory, "imports.c"), code.ToString());
    }
}
