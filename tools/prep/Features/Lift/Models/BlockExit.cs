namespace Prep.Features.Lift.Models;

internal enum BlockExit
{
    Fallthrough,
    Jump,
    Branch,
    Switch,
    Return,
    IndirectJump,
    Setjmp,
    Frame,
    Stop,
}
