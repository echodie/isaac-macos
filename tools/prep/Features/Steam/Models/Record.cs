namespace Prep.Features.Steam.Models;

internal sealed record Record(
    string Name,
    int Size,
    RecordField[] Fields);
