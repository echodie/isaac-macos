using Prep.Common.Pe.Models;

namespace Prep.Features.Lift;

internal static class NoReturnImports
{
    private static readonly HashSet<string> Names =
    [
        "exit",
        "_exit",
        "_Exit",
        "quick_exit",
        "abort",
        "terminate",
        "__std_terminate",
        "_invalid_parameter_noinfo_noreturn",
        "_invoke_watson",
        "_CxxThrowException",
        "longjmp",
        "ExitProcess",
        "TerminateProcess",
        "ExitThread",
        "FreeLibraryAndExitThread",
    ];

    internal static bool Contains(PeImport import) =>
        import.Name is { } name &&
        (Names.Contains(name) ||
         import.Dll.StartsWith("msvcp") && (name.StartsWith("?_X") || name.StartsWith("?_Throw_")));
}
