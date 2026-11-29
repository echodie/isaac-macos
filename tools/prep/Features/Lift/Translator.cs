using System.Text;
using Iced.Intel;
using Prep.Common.Pe.Models;
using Prep.Features.Lift.Models;

namespace Prep.Features.Lift;

internal sealed partial class Translator(
    IReadOnlyDictionary<uint, Function> functions,
    IReadOnlyDictionary<uint, PeImport> imports)
{
    private static readonly string[] FlagNames = ["cf", "pf", "af", "zf", "sf", "of"];

    private readonly StringBuilder _body = new();
    private readonly HashSet<string> _flags = [];
    private Dictionary<uint, RflagsBits> _live = [];
    private Function _function = null!;

    internal Dictionary<Mnemonic, int> Unsupported { get; } = [];

    internal static string Name(uint entry) => $"f_{entry:x8}";

    internal static string ImportName(PeImport import) =>
        $"w32_{Library(import.Dll)}_{Identifier(import.Name ?? $"{import.Ordinal}")}";

    // decorated function names end in Z, variable names in their type's qualifiers
    internal static bool IsData(PeImport import) =>
        import.Name is ['?', .., >= 'A' and <= 'D'];

    // decorated c++ names aren't c identifiers, so the host links them by the raw name
    internal static string? LinkName(PeImport import) =>
        import.Name is { } name && Identifier(name) != name ? $"w32.{Library(import.Dll)}.{name}" : null;

    // all of the ucrt's api sets go to one library
    private static string Library(string dll) => Path.GetFileNameWithoutExtension(dll) switch
    {
        var name when name.StartsWith("api-ms-win-crt-") => "ucrt",
        "vcruntime140" => "vcruntime",
        "msvcp140" => "msvcp",
        "lua5.3.3r" => "lua",
        "openal32" => "openal",
        "eossdk-win32-shipping" => "eos",
        "steam_api" => "steam",
        "libcurl" => "curl",
        var name => Identifier(name),
    };

    internal string Translate(Function function)
    {
        _function = function;
        _live = FlagLiveness.LiveAfter(function);
        _body.Clear();
        _flags.Clear();

        var blocks = function.Blocks.Values;
        var targets = Targets(function);

        // the entry block isn't always the first one
        if (blocks[0].Start != function.Entry)
        {
            targets.Add(function.Entry);
            _body.AppendLine($"    goto L_{function.Entry:x8};");
        }

        for (var i = 0; i < blocks.Count; i++)
        {
            if (targets.Contains(blocks[i].Start))
                _body.AppendLine($"L_{blocks[i].Start:x8}:;");

            foreach (var insn in blocks[i].Instructions)
                if (!IsExit(insn) && !(blocks[i].Exit == BlockExit.Setjmp && insn.IP32 == blocks[i].Last.IP32))
                    Instruction(insn);

            Exit(blocks[i], i + 1 < blocks.Count ? blocks[i + 1].Start : 0);
        }

        var code = new StringBuilder();
        // weak so the host can replace a guest function
        code.AppendLine($"__attribute__((weak)) void {Name(function.Entry)}(Cpu *restrict c)");
        code.AppendLine("{");

        if (_flags.Count > 0)
            code.AppendLine($"    uint8_t {string.Join(", ", FlagNames.Where(_flags.Contains).Select(static flag => $"{flag} = 0"))};");

        code.AppendLine("    REGISTERS;");

        code.Append(_body);
        code.AppendLine("}");
        return code.ToString();
    }

    private static HashSet<uint> Targets(Function function)
    {
        var targets = new HashSet<uint>();
        var blocks = function.Blocks.Values;

        for (var i = 0; i < blocks.Count; i++)
        {
            var block = blocks[i];
            var next = i + 1 < blocks.Count ? blocks[i + 1].Start : 0;

            switch (block.Exit)
            {
                case BlockExit.Fallthrough or BlockExit.Jump when block.Target != next:
                    targets.Add(block.Target);
                    break;

                case BlockExit.Branch:
                    targets.Add(block.Target);
                    if (block.End != next)
                        targets.Add(block.End);
                    break;

                case BlockExit.Switch:
                    targets.UnionWith(block.Table!.Targets);
                    break;
            }
        }
        return targets;
    }

    private void Instruction(Instruction insn)
    {
        At(insn);

        if (!Translated(insn))
        {
            Unsupported[insn.Mnemonic] = Unsupported.GetValueOrDefault(insn.Mnemonic) + 1;
            Line($"{{ SPILL(); rt_unsupported(c, {Hex(insn.IP32)}); }}");
        }
    }

    private bool Translated(Instruction insn)
    {
        try
        {
            return Integer(insn) || Sse(insn) || X87(insn);
        }
        catch (NotSupportedException)
        {
            return false;
        }
    }

    private static bool IsExit(Instruction insn) =>
        insn.FlowControl is FlowControl.UnconditionalBranch or FlowControl.ConditionalBranch or
                            FlowControl.IndirectBranch or FlowControl.Return;

    private void At(Instruction insn) => _body.AppendLine($"#line {insn.IP32}");

    private void Line(string code) => _body.Append("    ").AppendLine(code);

    private void Line(params IEnumerable<string> statements)
    {
        var list = statements.ToList();
        Line(list.Count == 1 ? list[0] : $"{{ {string.Join(" ", list)} }}");
    }

    private RflagsBits Live(Instruction insn) => _live.GetValueOrDefault(insn.IP32);

    private string Flag(string name)
    {
        _flags.Add(name);
        return name;
    }

    private static string Identifier(string text)
    {
        var builder = new StringBuilder(text.Length);

        foreach (var character in text)
            builder.Append(char.IsAsciiLetterOrDigit(character) ? character : '_');

        return builder.ToString();
    }
}
