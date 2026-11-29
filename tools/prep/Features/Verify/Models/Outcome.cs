namespace Prep.Features.Verify.Models;

internal sealed record Outcome(
    bool Faulted,
    CpuState State,
    Window[] Memory,
    string Fault = "");
