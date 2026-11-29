using System.CommandLine;
using System.Text.RegularExpressions;
using Prep.Common;
using Prep.Common.Pe;
using Prep.Features.Eos.Models;

namespace Prep.Features.Eos;

internal sealed partial class EosCommand : Command
{
    private const string Dll = "EOSSDK-Win32-Shipping.dll";

    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Option<DirectoryInfo> _sdk = new("--sdk") { Description = "the SDK folder of the EOS SDK for the Mac", Required = true };
    private readonly Option<DirectoryInfo> _output = new("--output") { Description = "where the bridge goes", Required = true };

    internal EosCommand() : base("eos", "generate the bridge from the game's EOS imports to the Mac SDK")
    {
        Arguments.Add(_executable);
        Options.Add(_sdk);
        Options.Add(_output);
        SetAction(result => Run(result.GetValue(_executable)!, result.GetValue(_sdk)!, result.GetValue(_output)!));
    }

    private static void Run(FileInfo executable, DirectoryInfo sdk, DirectoryInfo output)
    {
        var image = PeImage.Load(executable.FullName);
        var include = Path.Combine(sdk.FullName, "Include");
        Compatible(executable, include);

        output.Create();
        var headers = EosHeaders.Read(include, Path.Combine(output.FullName, "probe"));
        var functions = Imported(image, headers);

        var writer = new EosWriter(headers, functions);
        var (source, header) = writer.Write();
        Output.Write(Path.Combine(output.FullName, "eos_bridge.c"), source);
        Output.Write(Path.Combine(output.FullName, "eos_bridge.h"), header);

        Console.WriteLine($"{functions.Length} functions");

        foreach (var reason in writer.Unsupported)
            Console.WriteLine($"  not bridged: {reason}");
    }

    // an sdk takes the structs of the ones before it, not of newer ones
    private static void Compatible(FileInfo executable, string include)
    {
        var shipped = PeImage.Load(Path.Combine(executable.DirectoryName!, Dll)).FileVersion();
        var game = new Version(shipped.Major, shipped.Minor, shipped.Build);
        var parts = VersionDefine().Matches(File.ReadAllText(Path.Combine(include, "eos_version.h")))
            .ToDictionary(static match => match.Groups["part"].Value, static match => int.Parse(match.Groups["value"].Value));
        var sdk = new Version(parts["MAJOR"], parts["MINOR"], parts["PATCH"]);

        if (sdk < game)
            throw new InvalidOperationException($"the SDK is EOS {sdk}, older than the game's {game}");
    }

    private static EosFunction[] Imported(PeImage image, EosHeaders headers) =>
        image.Imports
            .Where(static import => import.Dll.Equals(Dll, StringComparison.OrdinalIgnoreCase))
            .Select(import => Decorated().Match(import.Name ?? "") is { Success: true } match
                ? (Name: match.Groups["name"].Value, Bytes: int.Parse(match.Groups["bytes"].Value))
                : throw new InvalidOperationException($"the EOS import {import.Name} is not an stdcall name"))
            .DistinctBy(static import => import.Name)
            .OrderBy(static import => import.Name, StringComparer.Ordinal)
            .Select(import => headers.Functions.TryGetValue(import.Name, out var declared)
                ? new EosFunction(import.Name, declared.ReturnType, declared.Parameters, import.Bytes)
                : throw new InvalidOperationException($"the SDK does not declare {import.Name}"))
            .ToArray();

    [GeneratedRegex(@"^_(?<name>EOS_\w+)@(?<bytes>\d+)$")]
    private static partial Regex Decorated();

    [GeneratedRegex(@"^#define EOS_(?<part>MAJOR|MINOR|PATCH)_VERSION\s+(?<value>\d+)", RegexOptions.Multiline)]
    private static partial Regex VersionDefine();
}
