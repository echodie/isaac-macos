using System.CommandLine;
using System.Diagnostics;
using System.Text;
using Prep.Common;
using Prep.Common.Pe;

namespace Prep.Features.Lift;

internal sealed class LiftCommand : Command
{
    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Option<DirectoryInfo> _output = new("--output") { Description = "where the C sources go", Required = true };
    private readonly Option<int> _units = new("--units") { Description = "how many C files the functions are spread over", DefaultValueFactory = static _ => 64 };

    internal LiftCommand() : base("lift", "translate the executable's functions into C")
    {
        Arguments.Add(_executable);
        Options.Add(_output);
        Options.Add(_units);
        SetAction(result => Run(result.GetValue(_executable)!, result.GetValue(_output)!, result.GetValue(_units)));
    }

    private static void Run(FileInfo executable, DirectoryInfo output, int units)
    {
        var clock = Stopwatch.StartNew();
        var image = PeImage.Load(executable.FullName);
        var functions = new Discovery(image).Run();
        var translator = new Translator(functions, image.Imports.ToDictionary(static import => import.Slot));

        output.Create();
        Output.Write(Path.Combine(output.FullName, "functions.h"), Declarations(functions.Keys, image));
        ImageWriter.Write(image, output.FullName);
        DispatchWriter.Write(functions.Keys, output.FullName);
        ImportWriter.Write(image, output.FullName);

        var entries = functions.Keys.Order().ToArray();
        var perUnit = (entries.Length + units - 1) / units;

        Parallel.For(0, units, unit =>
        {
            var local = new Translator(functions, image.Imports.ToDictionary(static import => import.Slot));
            var code = new StringBuilder();
            code.AppendLine("#include \"lifted.h\"");
            code.AppendLine("#include \"functions.h\"");
            code.AppendLine("#line 1 \"isaac-ng.exe\"");

            foreach (var entry in entries.Skip(unit * perUnit).Take(perUnit))
                code.Append(local.Translate(functions[entry]));

            Output.Write(Path.Combine(output.FullName, $"lifted_{unit:d2}.c"), code.ToString());

            lock (translator.Unsupported)
                foreach (var (mnemonic, count) in local.Unsupported)
                    translator.Unsupported[mnemonic] = translator.Unsupported.GetValueOrDefault(mnemonic) + count;
        });

        Console.WriteLine($"{functions.Count} functions in {units} units in {clock.Elapsed.TotalSeconds:F1} s");
        Console.WriteLine($"{translator.Unsupported.Values.Sum()} instructions not translated yet:");

        foreach (var (mnemonic, count) in translator.Unsupported.OrderByDescending(static pair => pair.Value))
            Console.Write($" {mnemonic.ToString().ToLowerInvariant()}:{count}");

        Console.WriteLine();
    }

    private static string Declarations(IEnumerable<uint> entries, PeImage image)
    {
        var code = new StringBuilder("#pragma once\n\n");

        foreach (var entry in entries.Order())
            code.AppendLine($"void {Translator.Name(entry)}(Cpu *c);");

        var imports = image.Imports.Where(static import => !Translator.IsData(import))
            .DistinctBy(static import => (Translator.ImportName(import), Translator.LinkName(import))).ToArray();

        if (imports.GroupBy(Translator.ImportName).FirstOrDefault(static group => group.Count() > 1) is { } clash)
            throw new InvalidDataException($"imports {string.Join(", ", clash.Select(static import => import.Name))} share the name {clash.Key}");

        foreach (var import in imports.OrderBy(Translator.ImportName, StringComparer.Ordinal))
            code.AppendLine(Translator.LinkName(import) is { } link
                ? $"void {Translator.ImportName(import)}(Cpu *c) __asm__(\"{link}\");"
                : $"void {Translator.ImportName(import)}(Cpu *c);");

        return code.ToString();
    }
}
