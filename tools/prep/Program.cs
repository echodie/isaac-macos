using System.CommandLine;
using Prep.Features.Eos;
using Prep.Features.Icon;
using Prep.Features.Lift;
using Prep.Features.Scan;
using Prep.Features.Steam;
using Prep.Features.Symbols;
using Prep.Features.Verify;

var root = new RootCommand("prepares The Binding of Isaac: Repentance+ for the macOS build")
{
    new ScanCommand(),
    new LiftCommand(),
    new SymbolsCommand(),
    new VerifyCommand(),
    new SteamCommand(),
    new EosCommand(),
    new IconCommand(),
};

return root.Parse(args).Invoke();
