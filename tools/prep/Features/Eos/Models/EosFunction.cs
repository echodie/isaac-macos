namespace Prep.Features.Eos.Models;

internal sealed record EosParameter(
    string Name,
    string Type);

internal sealed record EosFunction(
    string Name,
    string ReturnType,
    EosParameter[] Parameters,
    int Bytes);
