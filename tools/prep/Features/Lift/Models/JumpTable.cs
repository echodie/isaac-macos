namespace Prep.Features.Lift.Models;

internal sealed record JumpTable(
    uint Va,
    uint[] Targets);
