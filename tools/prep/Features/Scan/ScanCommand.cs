using System.CommandLine;
using System.Diagnostics;
using Prep.Common.Pe;
using Prep.Features.Lift;
using Prep.Features.Lift.Models;

namespace Prep.Features.Scan;

internal sealed class ScanCommand : Command
{
    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };

    internal ScanCommand() : base("scan", "report the functions found in the executable and the code left uncovered")
    {
        Arguments.Add(_executable);
        SetAction(result => Run(result.GetValue(_executable)!));
    }

    private static void Run(FileInfo executable)
    {
        var image = PeImage.Load(executable.FullName);
        var clock = Stopwatch.StartNew();
        var functions = new Discovery(image).Run().Values;
        var blocks = functions.SelectMany(static function => function.Blocks.Values).ToArray();

        Console.WriteLine($"{functions.Count} functions, {blocks.Length} blocks, " +
                          $"{blocks.Sum(static block => block.Instructions.Count)} instructions in {clock.Elapsed.TotalSeconds:F1} s");
        Console.WriteLine($"{functions.Count(static function => !function.Returns)} never return");

        foreach (var exit in Enum.GetValues<BlockExit>())
            Console.WriteLine($"  {exit,-12} {blocks.Count(block => block.Exit == exit)}");

        var coverage = new CodeCoverage(image, functions).Measure();
        Console.WriteLine($"{coverage.Covered:P2} of .text covered, {coverage.Unexplained.Count} unexplained gaps " +
                          $"of {coverage.Unexplained.Sum(static gap => gap.Length)} bytes");

        foreach (var (va, length) in coverage.Unexplained.OrderByDescending(static gap => gap.Length).Take(20))
            Console.WriteLine($"  0x{va:x8} {length}");
    }
}
