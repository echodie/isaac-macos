using System.Text;
using Prep.Features.Steam.Models;

namespace Prep.Features.Steam;

internal sealed partial class BridgeWriter
{
    private sealed class Thunk
    {
        internal List<string> Before { get; } = [];
        internal List<string> Arguments { get; } = [];
        internal List<string> After { get; } = [];
        internal int Words { get; set; }
    }

    private static string ThunkName(SteamMethod method) => method.FlatName["SteamAPI_".Length..];

    // virtual call: this in ecx, args as 32-bit stack words, a returned struct through a hidden
    // first pointer
    private string Method(SteamInterface steam, SteamMethod method)
    {
        var signature = $"// {method.ReturnType} {steam.Name}::{method.Name}({string.Join(", ", method.Parameters.Select(static p => $"{p.Type} {p.Name}"))})";
        var thunk = new Thunk();
        var returned = _types.Classify(method.ReturnType);

        if (returned.Kind == ValueKind.Record)
            thunk.Words = 1;

        foreach (var parameter in method.Parameters)
            if (!Parameter(thunk, parameter))
                return Unbridged(steam, method, signature, $"its parameter {parameter.Name} of {parameter.Type}");

        var call = $"{method.FlatName}({string.Join(", ", thunk.Arguments.Prepend($"steam_host<{steam.Name}>(c)"))})";
        var result = Result(returned, method, call, thunk.Words);

        if (result is null)
            return Unbridged(steam, method, signature, $"its result of {method.ReturnType}");

        var code = new StringBuilder()
            .AppendLine(signature)
            .AppendLine($"__attribute__((weak)) void {ThunkName(method)}(Cpu *c)")
            .AppendLine("{");

        foreach (var line in thunk.Before)
            code.AppendLine($"    {line}");

        code.AppendLine($"    {result.Value.Call}");

        foreach (var line in thunk.After)
            code.AppendLine($"    {line}");

        return code.AppendLine($"    {result.Value.Return}").AppendLine("}").AppendLine().ToString();
    }

    private string Unbridged(SteamInterface steam, SteamMethod method, string signature, string reason)
    {
        _unsupported.Add($"{steam.Name}::{method.Name}: {reason}");
        return $"{signature}\n__attribute__((weak)) void {ThunkName(method)}(Cpu *c)\n{{\n    rt_fatal(\"{steam.Name}::{method.Name} is not bridged\");\n}}\n\n";
    }

    private bool Parameter(Thunk thunk, SteamParameter parameter)
    {
        var value = _types.Classify(parameter.Type);
        var word = thunk.Words;
        var local = $"p_{parameter.Name}";

        switch (value.Kind)
        {
            case ValueKind.Bool:
                thunk.Arguments.Add($"(arg(c, {word}) & 0xff) != 0");
                thunk.Words += 1;
                return true;

            case ValueKind.Integer when value.Size <= 4:
                thunk.Arguments.Add($"({parameter.FlatType})arg(c, {word})");
                thunk.Words += 1;
                return true;

            case ValueKind.Integer:
                thunk.Arguments.Add($"({parameter.FlatType})steam_arg64(c, {word})");
                thunk.Words += 2;
                return true;

            case ValueKind.Float:
                thunk.Arguments.Add($"f32_bits(arg(c, {word}))");
                thunk.Words += 1;
                return true;

            case ValueKind.Double:
                thunk.Arguments.Add($"f64_bits(steam_arg64(c, {word}))");
                thunk.Words += 2;
                return true;

            case ValueKind.Record when parameter.FlatType is "uint64_steamid" or "uint64_gameid":
                thunk.Arguments.Add($"steam_arg64(c, {word})");
                thunk.Words += 2;
                return true;

            case ValueKind.Record:
            {
                var name = SteamTypes.Bare(value.Spelling.Replace("const ", "").Trim());

                if (!Convertible(name))
                    return false;

                thunk.Before.Add($"{name} {local};");
                thunk.Before.Add(Differs(name)
                    ? $"{Identifier(name)}_to_host({local}, c->esp + {4 + 4 * word});"
                    : $"memcpy(&{local}, text(c->esp + {4 + 4 * word}), sizeof {local});");

                if (Differs(name))
                    RequireConverter(name);

                thunk.Arguments.Add(local);
                thunk.Words += (value.Size + 3) / 4;
                return true;
            }

            case ValueKind.Function when parameter.Type == "SteamAPIWarningMessageHook_t":
                thunk.Arguments.Add($"steam_warning_hook(arg(c, {word}))");
                thunk.Words += 1;
                return true;

            case ValueKind.Pointer:
                thunk.Words += 1;
                return Pointer(thunk, parameter, value, word, local);

            default:
                return false;
        }
    }

    // same-layout pointers use guest memory directly; other structs get copied in, and back out
    // unless const
    private bool Pointer(
        Thunk thunk,
        SteamParameter parameter,
        SteamValue value,
        int word,
        string local)
    {
        var pointee = _types.Classify(value.Pointee!);
        var constant = value.Spelling.StartsWith("const ");
        var flat = SteamTypes.Normalize(parameter.FlatType)[..^1].Trim();

        if (value.Pointee == "SteamParamStringArray_t")
        {
            thunk.Before.Add($"SteamParamStringArray_t {local}_host;");
            thunk.Before.Add($"std::vector<const char *> {local}_strings;");
            thunk.Arguments.Add($"steam_strings(arg(c, {word}), {local}_host, {local}_strings)");
            return true;
        }

        switch (pointee.Kind)
        {
            case ValueKind.Void or ValueKind.Bool or ValueKind.Integer or ValueKind.Float or ValueKind.Double:
                thunk.Arguments.Add($"steam_guest<{flat}>(arg(c, {word}))");
                return true;

            case ValueKind.Pointer when value.Pointee == "char *" && !constant:
                thunk.Before.Add($"char *{local}_host = nullptr;");
                thunk.Arguments.Add($"arg(c, {word}) ? &{local}_host : nullptr");
                thunk.After.Add($"if (arg(c, {word})) st32(arg(c, {word}), {local}_host ? steam_guest_string({local}_host) : 0);");
                return true;

            case ValueKind.Record:
            {
                var name = SteamTypes.Bare(value.Pointee!);

                if (!Convertible(name))
                    return false;

                if (!Differs(name))
                {
                    thunk.Arguments.Add($"steam_guest<{flat}>(arg(c, {word}))");
                    return true;
                }

                if (parameter.Count is not null)
                    return false;

                RequireConverter(name);
                thunk.Before.Add($"{name} {local}_host{{}};");
                thunk.Before.Add($"if (arg(c, {word})) {Identifier(name)}_to_host({local}_host, arg(c, {word}));");
                thunk.Arguments.Add($"arg(c, {word}) ? &{local}_host : nullptr");

                if (!constant)
                    thunk.After.Add($"if (arg(c, {word})) {Identifier(name)}_to_guest(arg(c, {word}), {local}_host);");

                return true;
            }

            default:
                return false;
        }
    }

    private (string Call, string Return)? Result(
        SteamValue returned,
        SteamMethod method,
        string call,
        int words) => returned.Kind switch
    {
        ValueKind.Void => ($"{call};", $"steam_return(c, 0, {words});"),
        ValueKind.Bool => ($"bool result = {call};", $"steam_return(c, result, {words});"),
        ValueKind.Integer when returned.Size <= 4 => ($"auto result = {call};", $"steam_return(c, (uint32_t)result, {words});"),
        ValueKind.Integer => ($"auto result = {call};", $"steam_return64(c, (uint64_t)result, {words});"),
        ValueKind.Float or ValueKind.Double => ($"auto result = {call};", $"steam_return_x87(c, result, {words});"),
        ValueKind.Pointer when returned.Spelling == "const char *" =>
            ($"const char *result = {call};", $"steam_return(c, result ? steam_guest_string(result) : 0, {words});"),
        ValueKind.Record when method.FlatReturnType is "uint64_steamid" or "uint64_gameid" =>
            ($"st64(arg(c, 0), {call});", $"steam_return(c, arg(c, 0), {words});"),
        ValueKind.Record when ReturnRecord(returned) is { } name =>
            ($"{name} result = {call};", $"{Identifier(name)}_to_guest(arg(c, 0), result);\n    steam_return(c, arg(c, 0), {words});"),
        _ => null,
    };

    private string? ReturnRecord(SteamValue returned)
    {
        var name = SteamTypes.Bare(returned.Spelling.Replace("const ", "").Trim());

        if (!Convertible(name))
            return null;

        RequireConverter(name);
        return name;
    }
}
