using System.CommandLine;
using System.Diagnostics;
using Iced.Intel;
using Prep.Common.Pe;
using Prep.Features.Lift;
using Prep.Features.Verify.Models;

namespace Prep.Features.Verify;

internal sealed class VerifyCommand : Command
{
    private static readonly HashSet<Mnemonic> Untestable =
    [
        Mnemonic.Cpuid, Mnemonic.Int, Mnemonic.Int3, Mnemonic.Ud2, Mnemonic.Hlt, Mnemonic.Xgetbv, Mnemonic.Rdtsc,
    ];

    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Option<FileInfo> _unicorn = new("--unicorn") { Description = "Unicorn 2.1.3's library, built for x86", Required = true };
    private readonly Option<DirectoryInfo> _runtime = new("--runtime") { Description = "the runtime the translations are compiled against", Required = true };
    private readonly Option<DirectoryInfo> _work = new("--work") { Description = "where the harness and its cases go", Required = true };
    private readonly Option<int> _samples = new("--samples") { Description = "encodings tried per instruction form", DefaultValueFactory = static _ => 8 };
    private readonly Option<int> _states = new("--states") { Description = "random states tried per encoding", DefaultValueFactory = static _ => 48 };
    private readonly Option<int> _seed = new("--seed") { Description = "seed of the random states", DefaultValueFactory = static _ => 1 };

    internal VerifyCommand() : base("verify", "check the translation of every instruction form against a reference x86")
    {
        Arguments.Add(_executable);
        Options.Add(_unicorn);
        Options.Add(_runtime);
        Options.Add(_work);
        Options.Add(_samples);
        Options.Add(_states);
        Options.Add(_seed);
        SetAction(result => Run(
            result.GetValue(_executable)!,
            result.GetValue(_unicorn)!,
            result.GetValue(_runtime)!,
            result.GetValue(_work)!,
            result.GetValue(_samples),
            result.GetValue(_states),
            result.GetValue(_seed)));
    }

    private static int Run(
        FileInfo executable,
        FileInfo unicorn,
        DirectoryInfo runtime,
        DirectoryInfo work,
        int samples,
        int states,
        int seed)
    {
        Unicorn.Use(unicorn.FullName);

        var clock = Stopwatch.StartNew();
        var image = PeImage.Load(executable.FullName);
        var functions = new Discovery(image).Run();
        var translator = new Translator(functions, image.Imports.ToDictionary(static import => import.Slot));

        var forms = functions.Values
            .SelectMany(static function => function.Blocks.Values)
            .SelectMany(static block => block.Instructions)
            .Where(static insn => !Untestable.Contains(insn.Mnemonic) && !ReadsSegment(insn))
            .GroupBy(static insn => insn.Code)
            .ToDictionary(static group => group.Key, group => Spread(group.OrderBy(static insn => insn.IP32).ToList(), samples));

        var probes = new List<string>();
        var cases = new List<Case>();
        var builder = new CaseBuilder(new Random(seed));
        var untranslated = 0;

        foreach (var insn in forms.Values.SelectMany(static sample => sample))
        {
            if (translator.Probe(insn, $"p{probes.Count}") is not { } probe)
            {
                untranslated++;
                continue;
            }

            var code = image.From(insn.IP32)[..insn.Length].ToArray();

            for (var i = 0; i < states; i++)
                if (builder.Build(probes.Count, insn, code) is { } test)
                    cases.Add(test);

            probes.Add(probe);
        }

        Console.WriteLine($"{forms.Count} forms, {probes.Count} encodings, {cases.Count} cases, {untranslated} encodings not translated yet");

        work.Create();
        var harness = new Harness(work.FullName, runtime.FullName);
        harness.Compile(probes);

        var expected = new Outcome[cases.Count];
        Parallel.ForEach(
            Partitioner(cases.Count),
            static () => new Reference(),
            (range, _, reference) =>
            {
                for (var i = range.Start; i < range.End; i++)
                    expected[i] = reference.Run(cases[i]);

                return reference;
            },
            static reference => reference.Dispose());

        var actual = harness.Run(cases);
        var failures = Enumerable.Range(0, cases.Count)
            .Select(i => (Case: cases[i], Difference: Comparison.Difference(cases[i], expected[i], actual[i])))
            .Where(static result => result.Difference is not null)
            .ToList();

        foreach (var form in failures.GroupBy(static failure => failure.Case.Instruction.Code).OrderByDescending(static form => form.Count()))
        {
            var first = form.First();
            Console.WriteLine($"{form.Key}: {form.Count()} of {cases.Count(test => test.Instruction.Code == form.Key)} cases differ");
            Console.WriteLine($"  0x{first.Case.Instruction.IP32:x8} {first.Case.Instruction}: {first.Difference}");
        }

        Console.WriteLine($"{cases.Count - failures.Count} of {cases.Count} cases agree, " +
                          $"{failures.Select(static failure => failure.Case.Instruction.Code).Distinct().Count()} forms differ, " +
                          $"{clock.Elapsed.TotalSeconds:F0} s");

        return failures.Count == 0 ? 0 : 1;
    }

    // segment selectors differ, ours are the wow64 values
    private static bool ReadsSegment(Instruction insn) =>
        Enumerable.Range(0, insn.OpCount).Any(i => insn.GetOpKind(i) == OpKind.Register && insn.GetOpRegister(i).IsSegmentRegister());

    private static List<Instruction> Spread(List<Instruction> instances, int count) =>
        instances.Count <= count
            ? instances
            : [.. Enumerable.Range(0, count).Select(i => instances[i * instances.Count / count])];

    private static IEnumerable<(int Start, int End)> Partitioner(int count)
    {
        const int chunk = 4096;

        for (var start = 0; start < count; start += chunk)
            yield return (start, Math.Min(count, start + chunk));
    }
}
