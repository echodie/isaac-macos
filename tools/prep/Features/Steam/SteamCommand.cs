using System.CommandLine;
using Prep.Common;
using Prep.Common.Pe;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

internal sealed class SteamCommand : Command
{
    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Option<DirectoryInfo> _sdk = new("--sdk") { Description = "the Steamworks SDK the game was built with", Required = true };
    private readonly Option<DirectoryInfo> _output = new("--output") { Description = "where the bridge goes", Required = true };

    internal SteamCommand() : base("steam", "generate the bridge from the game's Steam interfaces to the Mac SDK")
    {
        Arguments.Add(_executable);
        Options.Add(_sdk);
        Options.Add(_output);
        SetAction(result => Run(result.GetValue(_executable)!, result.GetValue(_sdk)!, result.GetValue(_output)!));
    }

    private static void Run(FileInfo executable, DirectoryInfo sdk, DirectoryInfo output)
    {
        var headers = Path.Combine(sdk.FullName, "public", "steam");
        var image = PeImage.Load(executable.FullName);
        var api = SteamApi.Load(Path.Combine(headers, "steam_api.json"));
        var interfaces = Requested(image, api);

        output.Create();
        var (guest, host) = Layouts.Measure(headers, Path.Combine(output.FullName, "probe"),
            api.Structs.Select(static steam => steam.Name), interfaces);

        var writer = new BridgeWriter(api, guest, host, interfaces);
        Output.Write(Path.Combine(output.FullName, "steam_bridge.cpp"), writer.Write());

        Console.WriteLine($"{interfaces.Length} interfaces, {interfaces.Sum(static steam => steam.Methods.Length)} methods, " +
                          $"{api.Structs.Count(static steam => steam.CallbackId is not null)} callbacks");

        foreach (var reason in writer.Unsupported)
            Console.WriteLine($"  not bridged: {reason}");
    }

    // interfaces the game asks for: version strings its code references through relocations. one the
    // sdk has under another number means it isn't the sdk the game was built with
    private static SteamInterface[] Requested(PeImage image, SteamApi api)
    {
        var versions = api.Interfaces.ToDictionary(static steam => steam.Version);
        var unnumbered = api.Interfaces.DistinctBy(static steam => Unnumbered(steam.Version))
            .ToDictionary(static steam => Unnumbered(steam.Version), static steam => steam.Version);
        var requested = new Dictionary<string, SteamInterface>();

        foreach (var site in image.Relocations)
        {
            if (image.SectionOf(site) is not { IsExecutable: true })
                continue;

            var target = image.ReadU32(site);

            if (!image.Contains(target) || image.SectionOf(target) is not { IsExecutable: false })
                continue;

            var version = image.ReadCString(target);

            if (versions.TryGetValue(version, out var steam))
                requested.TryAdd(steam.Version, steam);
            else if (version.Length > 0 && char.IsAsciiDigit(version[^1]) && unnumbered.TryGetValue(Unnumbered(version), out var sdk))
                throw new InvalidOperationException($"the game asks for {version}, the SDK has {sdk}: it needs the SDK the game was built with");
        }

        return requested.Values.OrderBy(static steam => steam.Name, StringComparer.Ordinal).ToArray();
    }

    private static string Unnumbered(string version) => version.TrimEnd(Digits);

    private static readonly char[] Digits = "0123456789".ToCharArray();
}
