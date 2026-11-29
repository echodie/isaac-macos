using System.Diagnostics;
using System.Text;
using System.Text.RegularExpressions;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

// struct layouts per side as clang computes them: 32-bit msvc and the mac
internal sealed partial class Layouts
{
    internal const string GuestTarget = "i686-pc-windows-msvc";
    internal const string HostTarget = "arm64-apple-macos14";

    internal Dictionary<string, Record> Records { get; } = [];
    internal Dictionary<string, string[]> VTables { get; } = [];

    internal static (Layouts Guest, Layouts Host) Measure(
        string headers,
        string work,
        IEnumerable<string> structs,
        IEnumerable<SteamInterface> interfaces)
    {
        Directory.CreateDirectory(Path.Combine(work, "shim"));

        // the guest target needs a few libc declarations the mac can't give it
        File.WriteAllText(Path.Combine(work, "shim", "string.h"),
            "#pragma once\n#include <stddef.h>\nextern \"C\" {\nvoid *memset(void *, int, size_t);\nvoid *memcpy(void *, const void *, size_t);\n" +
            "int memcmp(const void *, const void *, size_t);\nsize_t strlen(const char *);\nint strcmp(const char *, const char *);\n" +
            "char *strncpy(char *, const char *, size_t);\n}\n");
        File.WriteAllText(Path.Combine(work, "shim", "stdio.h"),
            "#pragma once\n#include <stddef.h>\nextern \"C\" int snprintf(char *, size_t, const char *, ...);\n");

        // records that are only declared have no layout, so their sizeof is skipped
        var probe = new StringBuilder("#include \"steam_api_flat.h\"\n\n")
            .AppendLine("template <class T, class = void> struct probe_layout { static constexpr int size = 0; };")
            .AppendLine("template <class T> struct probe_layout<T, decltype(void(sizeof(T)))> { static constexpr int size = sizeof(T); };")
            .AppendLine();

        foreach (var name in structs)
            probe.AppendLine($"int layout_{name} = probe_layout<{name}>::size;");

        foreach (var steam in interfaces)
        {
            var unique = steam.Methods.GroupBy(static method => method.Name).First(static group => group.Count() == 1).Key;
            probe.AppendLine($"auto vtable_{steam.Name} = &{steam.Name}::{unique};");
        }

        var source = Path.Combine(work, "probe.cpp");
        File.WriteAllText(source, probe.ToString());

        var guest = Parse(Clang(GuestTarget, headers, source, ["-isystem", Path.Combine(work, "shim"), "-Xclang", "-fdump-vtable-layouts"]));
        var host = Parse(Clang(HostTarget, headers, source, []));
        return (guest, host);
    }

    private static string Clang(
        string target,
        string headers,
        string source,
        string[] extra)
    {
        var start = new ProcessStartInfo("clang++")
        {
            RedirectStandardOutput = true,
            RedirectStandardError = true,
        };

        foreach (var argument in (string[])["-target", target, "-c", "-o", "/dev/null", "-std=c++17", "-fms-extensions", "-I", headers, "-I", Path.GetDirectoryName(headers)!,
                     "-Xclang", "-fdump-record-layouts-complete", .. extra, source])
            start.ArgumentList.Add(argument);

        using var clang = Process.Start(start)!;
        var output = clang.StandardOutput.ReadToEndAsync();
        var errors = clang.StandardError.ReadToEnd();
        clang.WaitForExit();

        if (clang.ExitCode != 0)
            throw new InvalidOperationException($"clang for {target} failed:\n{errors}");

        return output.Result;
    }

    // clang's dump: a record starts with 'Dumping AST Record Layout', its own fields one level in,
    // the size closes it; vtables list slots in order
    internal static Layouts Parse(string dump)
    {
        var layouts = new Layouts();
        var lines = dump.Split('\n');

        for (var i = 0; i < lines.Length; i++)
        {
            if (lines[i].Contains("Dumping AST Record Layout") && i + 1 < lines.Length && FieldLine().Match(lines[i + 1]) is { Success: true } head)
            {
                var name = RecordName(head.Groups["what"].Value);
                var fields = new List<RecordField>();
                var size = 0;

                for (i += 2; i < lines.Length && !lines[i].Contains("Dumping AST Record Layout"); i++)
                {
                    if (SizeLine().Match(lines[i]) is { Success: true } sized)
                    {
                        size = int.Parse(sized.Groups["size"].Value);
                        break;
                    }

                    if (FieldLine().Match(lines[i]) is { Success: true } field && field.Groups["indent"].Length == 2 &&
                        !field.Groups["what"].Value.EndsWith(')'))
                    {
                        var text = field.Groups["what"].Value;
                        var split = text.LastIndexOf(' ');
                        fields.Add(new RecordField(text[(split + 1)..], text[..split], int.Parse(field.Groups["offset"].Value)));
                    }
                }

                layouts.Records.TryAdd(name, new Record(name, size, fields.ToArray()));
                continue;
            }

            if (VTableLine().Match(lines[i]) is { Success: true } vtable)
            {
                var slots = new List<string>();

                for (i++; i < lines.Length && SlotLine().Match(lines[i]) is { Success: true } slot; i++)
                    slots.Add(slot.Groups["method"].Value);

                layouts.VTables[vtable.Groups["name"].Value] = slots.ToArray();
            }
        }

        return layouts;
    }

    private static string RecordName(string text) =>
        text.Split(' ', 2) is [("struct" or "class" or "union"), var name] ? name : text;

    [GeneratedRegex(@"^\s*(?<offset>\d+)(:\d+-\d+)? \| (?<indent>\s*)(?<what>\S.*)$")]
    private static partial Regex FieldLine();

    [GeneratedRegex(@"\[sizeof=(?<size>\d+)")]
    private static partial Regex SizeLine();

    [GeneratedRegex(@"^VFTable indices for '(?<name>[^']+)'")]
    private static partial Regex VTableLine();

    [GeneratedRegex(@"^\s+\d+ \| (?<method>.+)$")]
    private static partial Regex SlotLine();
}
