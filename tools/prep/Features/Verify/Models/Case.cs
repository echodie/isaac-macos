using Iced.Intel;

namespace Prep.Features.Verify.Models;

internal sealed record Case(
    int Probe,
    Instruction Instruction,
    byte[] Code,
    CpuState Input,
    Window[] Memory);
