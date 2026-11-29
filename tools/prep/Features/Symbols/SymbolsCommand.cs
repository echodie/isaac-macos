using System.CommandLine;
using System.Text;
using System.Text.RegularExpressions;
using Prep.Common;
using Prep.Common.Pe;
using Prep.Features.Lift;

namespace Prep.Features.Symbols;

internal sealed partial class SymbolsCommand : Command
{
    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Argument<FileInfo> _patterns = new("patterns") { Description = "the symbols, each with the bytes that find it once" };
    private readonly Option<FileInfo> _output = new("--output") { Description = "the C header to write", Required = true };

    internal SymbolsCommand() : base("symbols", "find the symbols the host uses in the executable")
    {
        Arguments.Add(_executable);
        Arguments.Add(_patterns);
        Options.Add(_output);
        SetAction(result => Run(result.GetValue(_executable)!, result.GetValue(_patterns)!, result.GetValue(_output)!));
    }

    private static int Run(FileInfo executable, FileInfo patterns, FileInfo output)
    {
        var image = PeImage.Load(executable.FullName);
        var symbols = new List<(string Name, uint Value)>();
        var failed = false;

        foreach (var signature in Read(patterns.FullName))
        {
            var matches = signature.Find(image);

            if (matches.Count == 1)
                symbols.Add((signature.Name, signature.Value(image, matches[0])));
            else
            {
                Console.Error.WriteLine(matches.Count == 0
                    ? $"{signature.Name}: no match"
                    : $"{signature.Name}: {matches.Count} matches at {string.Join(", ", matches.Take(4).Select(static va => $"0x{va:x}"))}");
                failed = true;
            }
        }

        if (failed)
            return 1;

        output.Directory!.Create();
        Output.Write(output.FullName, Header(symbols, image));
        return 0;
    }

    private static List<Signature> Read(string path)
    {
        var signatures = new List<Signature>();
        var lines = File.ReadAllLines(path);

        for (var i = 0; i < lines.Length; i++)
        {
            var line = lines[i].Trim();

            if (line.Length == 0 || line.StartsWith('#'))
                continue;

            try
            {
                var entry = Entry().Match(line);

                if (!entry.Success)
                    throw new FormatException("expected a name and its bytes");

                var name = entry.Groups["name"].Value;

                if (signatures.Any(signature => signature.Name == name))
                    throw new FormatException($"{name} is already named");

                signatures.Add(new Signature(name, entry.Groups["bytes"].Value));
            }
            catch (FormatException error)
            {
                throw new InvalidDataException($"{path}:{i + 1}: {error.Message}");
            }
        }

        return signatures;
    }

    private static string Header(List<(string Name, uint Value)> symbols, PeImage image)
    {
        var code = new StringBuilder("#pragma once\n\n#include \"lifted.h\"\n\nenum {\n");

        foreach (var (name, value) in symbols)
            code.AppendLine($"    {name} = 0x{value:x},");

        code.AppendLine("};");
        code.AppendLine();

        foreach (var (name, value) in symbols.Where(symbol => image.SectionOf(symbol.Value)?.IsExecutable == true))
        {
            code.AppendLine($"void {Translator.Name(value)}(Cpu *c);");
            code.AppendLine($"#define f_{name} {Translator.Name(value)}");
        }

        return code.ToString();
    }

    [GeneratedRegex(@"^(?<name>[A-Za-z_][A-Za-z0-9_]*)\s+(?<bytes>.+)$")]
    private static partial Regex Entry();
}
