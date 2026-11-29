using System.CommandLine;
using Prep.Common;
using Prep.Common.Pe;

namespace Prep.Features.Icon;

// the game's icon is pixel art, so every size is taken from its largest image pixel for pixel; 16
// points come from the 32 pixel one
internal sealed class IconCommand : Command
{
    private static readonly (string Name, int Size)[] Images =
    [
        ("icon_16x16@2x", 32), ("icon_32x32", 32), ("icon_32x32@2x", 64), ("icon_128x128", 128),
        ("icon_128x128@2x", 256), ("icon_256x256", 256), ("icon_256x256@2x", 512), ("icon_512x512", 512),
        ("icon_512x512@2x", 1024),
    ];

    private readonly Argument<FileInfo> _executable = new("executable") { Description = "the game's isaac-ng.exe, as steam installs it" };
    private readonly Option<DirectoryInfo> _output = new("--output") { Description = "the .iconset folder to write", Required = true };

    internal IconCommand() : base("icon", "write the game's icon as a macOS iconset")
    {
        Arguments.Add(_executable);
        Options.Add(_output);
        SetAction(result => Run(result.GetValue(_executable)!, result.GetValue(_output)!));
    }

    private static void Run(FileInfo executable, DirectoryInfo output)
    {
        var icon = Png.Decode(PeImage.Load(executable.FullName).LargestIcon());

        output.Create();
        foreach (var (name, size) in Images)
            Output.Write(Path.Combine(output.FullName, name + ".png"), icon.Scaled(size).Encode());
    }
}
