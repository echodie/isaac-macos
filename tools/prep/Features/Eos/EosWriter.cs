using System.Text;
using Prep.Features.Eos.Models;

namespace Prep.Features.Eos;

// generates a thunk per imported eos function plus converters for every struct on the way
internal sealed partial class EosWriter
{
    // eos.c answers these by hand
    private static readonly HashSet<string> Answered =
    [
        "EOS_Initialize",
        "EOS_Platform_Create",
        "EOS_IntegratedPlatformOptionsContainer_Add",
        "EOS_Logging_SetCallback",
        "EOS_Logging_SetLogLevel",
        "EOS_EResult_ToString",
    ];

    private static readonly (string Record, bool Output)[] AnsweredRecords =
    [
        ("EOS_InitializeOptions", false),
        ("EOS_Platform_Options", false),
        ("EOS_IntegratedPlatformOptionsContainer_AddOptions", false),
        ("EOS_IntegratedPlatform_Steam_Options", false),
        ("EOS_LogMessage", true),
    ];

    private readonly EosHeaders _headers;
    private readonly EosTypes _types;
    private readonly EosFunction[] _functions;
    private readonly List<string> _unsupported = [];
    private readonly SortedDictionary<string, EosType> _callbacks = new(StringComparer.Ordinal);

    internal EosWriter(EosHeaders headers, EosFunction[] functions)
    {
        _headers = headers;
        _types = new EosTypes(headers);
        _functions = functions;
    }

    internal IReadOnlyList<string> Unsupported => _unsupported;

    internal (string Source, string Header) Write()
    {
        var thunks = new StringBuilder();

        foreach (var function in _functions.Where(static function => !Answered.Contains(function.Name)))
            thunks.Append(Thunk(function));

        foreach (var (record, output) in AnsweredRecords)
            Want(record, output);

        var trampolines = new StringBuilder();

        foreach (var (name, callback) in _callbacks)
            trampolines.Append(Trampoline(name, callback.Target!.Spelling));

        var (definitions, declarations) = Records();

        var header = new StringBuilder()
            .AppendLine("#pragma once")
            .AppendLine()
            .AppendLine("#include \"eos.h\"")
            .AppendLine()
            .Append(declarations)
            .ToString();

        var source = new StringBuilder()
            .AppendLine("#include <string.h>")
            .AppendLine()
            .AppendLine("#include \"eos_bridge.h\"")
            .AppendLine()
            .Append(definitions)
            .Append(trampolines)
            .Append(thunks)
            .ToString();

        return (source, header);
    }

    // callbacks get their info struct in guest memory with the guest's client data; completions are
    // freed once final
    private string Trampoline(string name, string info)
    {
        Want(info, true);

        var guest = _headers.Guest[info];
        var client = guest.Fields.Single(static field => field.Name == "ClientData");
        var result = guest.Fields.Any(static field => field.Name == "ResultCode") ? "data->ResultCode" : "EOS_Success";

        return new StringBuilder()
            .AppendLine($"static void EOS_CALL eos_on_{name}(const {info} *data)")
            .AppendLine("{")
            .AppendLine("    EosCallback *callback = data->ClientData;")
            .AppendLine("    EosGuest memory = {0};")
            .AppendLine($"    uint32_t info = eos_out_new_{info}(&memory, data, 1);")
            .AppendLine()
            .AppendLine($"    st32(info + {client.Offset}, eos_client(callback));")
            .AppendLine("    eos_call(callback, info);")
            .AppendLine("    eos_guest_free(&memory);")
            .AppendLine($"    eos_finish(callback, {result});")
            .AppendLine("}")
            .AppendLine()
            .ToString();
    }
}
