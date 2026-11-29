using System.Text;
using Prep.Features.Eos.Models;

namespace Prep.Features.Eos;

internal sealed partial class EosWriter
{
    private sealed class Call
    {
        internal List<string> Before { get; } = [];
        internal List<string> Arguments { get; } = [];
        internal List<string> After { get; } = [];
        internal int Words { get; set; }
        internal bool Scratch { get; set; }
        internal bool Callback { get; set; }
    }

    private string Thunk(EosFunction function)
    {
        var signature = $"// {function.ReturnType} {function.Name}({string.Join(", ", function.Parameters.Select(static p => $"{p.Type} {p.Name}"))})";
        var thunk = new Call();
        var returned = _types.Classify(function.ReturnType);
        var notifies = returned.Spelling == "EOS_NotificationId";
        var client = -1;

        foreach (var parameter in function.Parameters)
        {
            var type = _types.Classify(parameter.Type);
            var at = $"arg(c, {thunk.Words})";

            if (parameter.Name == "ClientData" && type is { Kind: EosKind.Pointer, Target.Kind: EosKind.Void })
            {
                client = thunk.Words++;
                thunk.Arguments.Add("callback");
                continue;
            }

            if (!Parameter(function, thunk, parameter, type, at, client, notifies))
                return Unbridged(function, signature, $"its parameter {parameter.Name} of {parameter.Type}");
        }

        if (thunk.Words * 4 != function.Bytes)
            throw new InvalidOperationException($"{function.Name} takes {thunk.Words * 4} bytes here and {function.Bytes} in the game");

        var call = $"{function.Name}({string.Join(", ", thunk.Arguments)})";
        string result, give;

        switch (returned)
        {
            case { Kind: EosKind.Void }:
                result = $"{call};";
                give = $"stdcall_return(c, 0, {thunk.Words});";
                break;
            case { Kind: EosKind.Scalar, Size: <= 4 }:
                result = $"{returned.Spelling} result = {call};";
                give = $"stdcall_return(c, (uint32_t)result, {thunk.Words});";
                break;
            case { Kind: EosKind.Scalar, Size: 8 }:
                result = $"{returned.Spelling} result = {call};";
                give = $"eos_return64(c, result, {thunk.Words});";
                if (notifies && thunk.Callback)
                    thunk.After.Add("eos_notify(result, callback);");
                break;
            case { Kind: EosKind.Handle }:
                result = $"{returned.Spelling} result = {call};";
                give = $"stdcall_return(c, win32_object_number(result), {thunk.Words});";
                break;
            default:
                return Unbridged(function, signature, $"its result of {function.ReturnType}");
        }

        var code = new StringBuilder()
            .AppendLine(signature)
            .AppendLine($"void w32_eos_{function.Name}(Cpu *c) LINK(eos, \"_{function.Name}@{function.Bytes}\");")
            .AppendLine($"void w32_eos_{function.Name}(Cpu *c)")
            .AppendLine("{")
            .AppendLine("    eos_enter(c);");

        if (thunk.Scratch)
            code.AppendLine("    EosScratch scratch = {0};");

        foreach (var line in thunk.Before)
            code.AppendLine($"    {line}");

        code.AppendLine($"    {result}");

        if (thunk.Scratch)
            code.AppendLine("    eos_scratch_free(&scratch);");

        foreach (var line in thunk.After)
            code.AppendLine($"    {line}");

        return code.AppendLine($"    {give}").AppendLine("}").AppendLine().ToString();
    }

    private bool Parameter(EosFunction function, Call thunk, EosParameter parameter, EosType type, string at, int client, bool notifies)
    {
        var releases = function.Name.EndsWith("_Release");
        var output = $"out_{parameter.Name}";

        switch (type.Kind)
        {
            case EosKind.Callback when client >= 0:
                _callbacks[type.Spelling] = type;
                thunk.Callback = true;
                thunk.Before.Add($"EosCallback *callback = {at} ? eos_callback({at}, arg(c, {client}), {(notifies ? "true" : "false")}) : NULL;");
                thunk.Arguments.Add($"callback ? eos_on_{type.Spelling} : NULL");
                thunk.Words++;
                return true;

            case EosKind.Handle:
                thunk.Arguments.Add($"win32_object({at})");
                if (releases)
                    thunk.After.Add($"win32_object_forget({at});");
                thunk.Words++;
                return true;

            case EosKind.String:
                thunk.Arguments.Add($"eos_pointer({at})");
                thunk.Words++;
                return true;

            case EosKind.Scalar when type.Size <= 4:
                thunk.Arguments.Add($"({type.Spelling}){at}");
                thunk.Words++;
                return true;

            case EosKind.Scalar when type.Size == 8:
                thunk.Arguments.Add($"({type.Spelling})eos_arg64(c, {thunk.Words})");
                if (function.Name.Contains("_RemoveNotify"))
                    thunk.After.Add($"eos_unnotify(eos_arg64(c, {thunk.Words}));");
                thunk.Words += 2;
                return true;

            case EosKind.Pointer:
                var target = type.Target!;

                switch (target.Kind)
                {
                    case EosKind.Record when releases:
                        thunk.Arguments.Add($"eos_take({at})");
                        break;

                    case EosKind.Record when Plain(target.Spelling):
                        thunk.Arguments.Add($"eos_pointer({at})");
                        break;

                    case EosKind.Record when parameter.Type.StartsWith("const "):
                        Want(target.Spelling, false);
                        thunk.Scratch = true;
                        thunk.Arguments.Add($"eos_in_new_{target.Spelling}(&scratch, {at}, 1)");
                        break;

                    // copies stay paired with their host original until the guest releases them
                    case EosKind.Pointer when target.Target!.Kind == EosKind.Record:
                        var copied = target.Target.Spelling;
                        Want(copied, true);
                        thunk.Before.Add($"{copied} *{output} = NULL;");
                        thunk.Arguments.Add($"{at} ? &{output} : NULL");
                        thunk.After.Add($"if ({at}) {{");
                        thunk.After.Add("    EosGuest memory = {0};");
                        thunk.After.Add($"    uint32_t copy = eos_out_new_{copied}(&memory, {output}, 1);");
                        thunk.After.Add($"    eos_keep(copy, {output}, &memory);");
                        thunk.After.Add($"    st32({at}, copy);");
                        thunk.After.Add("}");
                        break;

                    case EosKind.Handle:
                        thunk.Before.Add($"{target.Spelling} {output} = NULL;");
                        thunk.Arguments.Add($"{at} ? &{output} : NULL");
                        thunk.After.Add($"if ({at})");
                        thunk.After.Add($"    st32({at}, win32_object_number({output}));");
                        break;

                    case EosKind.Scalar or EosKind.Void:
                        thunk.Arguments.Add($"eos_pointer({at})");
                        break;

                    default:
                        return false;
                }

                thunk.Words++;
                return true;

            default:
                return false;
        }
    }

    private string Unbridged(EosFunction function, string signature, string reason)
    {
        _unsupported.Add($"{function.Name}: {reason}");
        return $"{signature}\nvoid w32_eos_{function.Name}(Cpu *c) LINK(eos, \"_{function.Name}@{function.Bytes}\");\n" +
               $"void w32_eos_{function.Name}(Cpu *c)\n{{\n    rt_fatal(\"{function.Name} is not bridged\");\n}}\n\n";
    }
}
