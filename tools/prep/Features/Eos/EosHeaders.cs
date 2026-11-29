using System.Diagnostics;
using System.Text.Json;
using Prep.Features.Eos.Models;
using Prep.Features.Steam;
using Prep.Features.Steam.Models;

namespace Prep.Features.Eos;

// reads the sdk through clang: declarations from the json ast, record layouts for both targets
internal sealed class EosHeaders
{
    private const string GuestTarget = "i686-pc-windows-msvc";
    private const string HostTarget = "arm64-apple-macos14";

    internal Dictionary<string, (string ReturnType, EosParameter[] Parameters)> Functions { get; } = [];
    internal Dictionary<string, string> Typedefs { get; } = [];
    internal Dictionary<string, Record> Guest { get; } = [];
    internal Dictionary<string, Record> Host { get; } = [];

    // eos_sdk.h plus every interface with a _types header; the rest are x-macro lists
    internal static EosHeaders Read(string include, string work)
    {
        Directory.CreateDirectory(work);

        var headers = Directory.GetFiles(include, "eos_*_types.h")
            .Select(static types => Path.GetFileName(types).Replace("_types.h", ".h"))
            .Where(header => File.Exists(Path.Combine(include, header)))
            .Append("eos_sdk.h")
            .Append("eos_logging.h")
            .Distinct()
            .Order(StringComparer.Ordinal);

        var source = Path.Combine(work, "probe.c");
        File.WriteAllLines(source, headers.Select(static header => $"#include \"{header}\""));

        var read = new EosHeaders();
        read.Declarations(Clang(HostTarget, include, source, ["-Xclang", "-ast-dump=json"]));
        Measure(read.Guest, Clang(GuestTarget, include, source, ["-ffreestanding", "-Wno-missing-prototype-for-cc", "-Xclang", "-fdump-record-layouts-complete"]));
        Measure(read.Host, Clang(HostTarget, include, source, ["-Xclang", "-fdump-record-layouts-complete"]));
        return read;
    }

    private void Declarations(string json)
    {
        using var document = JsonDocument.Parse(json, new JsonDocumentOptions { MaxDepth = 512 });

        foreach (var node in document.RootElement.GetProperty("inner").EnumerateArray())
        {
            if (!node.TryGetProperty("name", out var name) || name.GetString() is not { } text || !text.StartsWith("EOS_") ||
                !node.TryGetProperty("type", out var typed))
                continue;

            var type = typed.GetProperty("qualType").GetString()!;

            switch (node.GetProperty("kind").GetString())
            {
                case "TypedefDecl":
                    Typedefs[text] = type;
                    break;

                case "FunctionDecl":
                    var parameters = node.TryGetProperty("inner", out var inner)
                        ? inner.EnumerateArray()
                            .Where(static child => child.GetProperty("kind").GetString() == "ParmVarDecl")
                            .Select(static child => new EosParameter(child.GetProperty("name").GetString()!,
                                child.GetProperty("type").GetProperty("qualType").GetString()!))
                            .ToArray()
                        : [];
                    Functions[text] = (type[..type.IndexOf('(')].Trim(), parameters);
                    break;
            }
        }
    }

    // EOS_STRUCT names its records _tagEOS_X
    private static void Measure(Dictionary<string, Record> records, string dump)
    {
        foreach (var (name, record) in Layouts.Parse(dump).Records)
            records[name.StartsWith("_tag") ? name[4..] : name] = record;
    }

    private static string Clang(string target, string include, string source, string[] extra)
    {
        var start = new ProcessStartInfo("clang")
        {
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };

        foreach (var argument in (string[])["-target", target, "-fsyntax-only", "-I", include, .. extra, source])
            start.ArgumentList.Add(argument);

        using var clang = Process.Start(start)!;
        var output = clang.StandardOutput.ReadToEndAsync();
        var errors = clang.StandardError.ReadToEnd();
        clang.WaitForExit();

        if (clang.ExitCode != 0)
            throw new InvalidOperationException($"clang for {target} failed:\n{errors}");

        return output.Result;
    }
}
