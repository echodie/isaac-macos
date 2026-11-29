using System.Diagnostics;
using System.Text;
using Prep.Features.Verify.Models;

namespace Prep.Features.Verify;

internal sealed class Harness(string directory, string runtime)
{
    private const string Faults =
        """
        static Cpu c;
        static jmp_buf fault;

        void rt_call(Cpu *cpu) { (void)cpu; longjmp(fault, 1); }
        void rt_jump(Cpu *cpu) { (void)cpu; longjmp(fault, 1); }
        void rt_cpuid(Cpu *cpu) { (void)cpu; longjmp(fault, 1); }
        void rt_return_mismatch(Cpu *cpu, uint32_t expected) { (void)cpu; (void)expected; longjmp(fault, 1); }
        void rt_unreachable(Cpu *cpu, uint32_t va) { (void)cpu; (void)va; longjmp(fault, 1); }
        void rt_unsupported(Cpu *cpu, uint32_t va) { (void)cpu; (void)va; longjmp(fault, 1); }
        void rt_breakpoint(Cpu *cpu, uint32_t va) { (void)cpu; (void)va; longjmp(fault, 1); }
        void rt_interrupt(Cpu *cpu, uint32_t va, uint8_t vector) { (void)cpu; (void)va; (void)vector; longjmp(fault, 1); }
        void rt_illegal(Cpu *cpu, uint32_t va) { (void)cpu; (void)va; longjmp(fault, 1); }
        void rt_divide_error(Cpu *cpu, uint32_t va) { (void)cpu; (void)va; longjmp(fault, 1); }
        """;

    private const string Main =
        """
        static uint32_t take(FILE *in) { uint32_t v = 0; fread(&v, 4, 1, in); return v; }
        static void give(FILE *out, uint32_t v) { fwrite(&v, 4, 1, out); }

        int main(int argc, char **argv)
        {
            if (argc != 3 || mmap((void *)GUEST_BASE, 1ull << 32, PROT_READ | PROT_WRITE,
                                  MAP_PRIVATE | MAP_ANON | MAP_FIXED | MAP_NORESERVE, -1, 0) != (void *)GUEST_BASE)
                return 2;

            FILE *in = fopen(argv[1], "rb"), *out = fopen(argv[2], "wb");
            uint32_t cases = take(in);

            for (uint32_t i = 0; i < cases; i++) {
                uint32_t probe = take(in), *registers = &c.eax, address[8], length[8];

                memset(&c, 0, sizeof c);
                for (int r = 0; r < 8; r++)
                    registers[r] = take(in);
                c.eflags = take(in);
                c.fs = take(in);
                fread(c.xmm, 1, sizeof c.xmm, in);
                fread(c.mm, 1, sizeof c.mm, in);
                fread(c.st, 1, sizeof c.st, in);
                c.top = take(in);
                c.fsw = (uint16_t)take(in);
                c.fcw = 0x027f;
                c.mxcsr = 0x1f80;

                uint32_t windows = take(in);
                for (uint32_t w = 0; w < windows; w++) {
                    address[w] = take(in);
                    length[w] = take(in);
                    fread((void *)GUEST(address[w]), 1, length[w], in);
                }

                volatile uint32_t faulted = 0;
                if (setjmp(fault))
                    faulted = 1;
                else
                    probes[probe](&c);

                give(out, faulted);
                for (int r = 0; r < 8; r++)
                    give(out, registers[r]);
                give(out, c.eip);
                give(out, c.eflags);
                fwrite(c.xmm, 1, sizeof c.xmm, out);
                fwrite(c.mm, 1, sizeof c.mm, out);
                fwrite(c.st, 1, sizeof c.st, out);
                give(out, c.top);
                give(out, c.fsw);
                for (uint32_t w = 0; w < windows; w++) {
                    fwrite((const void *)GUEST(address[w]), 1, length[w], out);
                    memset((void *)GUEST(address[w]), 0, length[w]);
                }
            }

            fclose(out);
            return 0;
        }
        """;

    private string Binary => Path.Combine(directory, "harness");

    internal void Compile(IReadOnlyList<string> probes)
    {
        var source = new StringBuilder()
            .AppendLine("#include <setjmp.h>")
            .AppendLine("#include <stdio.h>")
            .AppendLine("#include <string.h>")
            .AppendLine("#include <sys/mman.h>")
            .AppendLine("#include \"lifted.h\"")
            .AppendLine()
            .AppendLine(Faults);

        foreach (var probe in probes)
            source.Append(probe);

        source.AppendLine($"static Lifted *const probes[] = {{ {string.Join(", ", probes.Select(static (_, i) => $"p{i}"))} }};");
        source.AppendLine(Main);

        var file = Path.Combine(directory, "harness.c");
        File.WriteAllText(file, source.ToString());
        Exec("clang", "-O2", "-std=gnu17", "-mcpu=apple-m1", "-ffp-contract=off", "-w", "-I", runtime, file, "-o", Binary);
    }

    internal Outcome[] Run(IReadOnlyList<Case> cases)
    {
        var input = Path.Combine(directory, "cases.bin");
        var output = Path.Combine(directory, "outcomes.bin");

        using (var writer = new BinaryWriter(File.Create(input)))
        {
            writer.Write(cases.Count);

            foreach (var test in cases)
            {
                writer.Write(test.Probe);

                foreach (var register in test.Input.Registers)
                    writer.Write(register);

                writer.Write(test.Input.Eflags);
                writer.Write(test.Input.Fs);
                writer.Write(test.Input.Xmm);

                foreach (var mm in test.Input.Mm)
                    writer.Write(mm);

                var physical = new double[8];
                for (var i = 0; i < test.Input.Depth; i++)
                    physical[(test.Input.Top + i) & 7] = test.Input.St[i];

                foreach (var value in physical)
                    writer.Write(value);

                writer.Write(test.Input.Top);
                writer.Write((uint)test.Input.Fsw);
                writer.Write(test.Memory.Length);

                foreach (var window in test.Memory)
                {
                    writer.Write(window.Address);
                    writer.Write(window.Bytes.Length);
                    writer.Write(window.Bytes);
                }
            }
        }

        Exec(Binary, input, output);

        using var reader = new BinaryReader(File.OpenRead(output));

        return [.. cases.Select(test =>
        {
            var faulted = reader.ReadUInt32() != 0;
            var registers = Enumerable.Range(0, 8).Select(_ => reader.ReadUInt32()).ToArray();
            var (eip, eflags) = (reader.ReadUInt32(), reader.ReadUInt32());
            var xmm = reader.ReadBytes(128);
            var mm = Enumerable.Range(0, 8).Select(_ => reader.ReadUInt64()).ToArray();
            var physical = Enumerable.Range(0, 8).Select(_ => reader.ReadDouble()).ToArray();
            var top = reader.ReadUInt32();
            var fsw = (ushort)reader.ReadUInt32();
            var pushed = (int)((test.Input.Top - top) & 7);
            var depth = pushed <= 4 ? test.Input.Depth + pushed : test.Input.Depth - (8 - pushed);
            var stack = Enumerable.Range(0, 8).Select(i => physical[(top + i) & 7]).ToArray();
            var state = new CpuState(registers, eip, eflags, test.Input.Fs, xmm, mm, stack, depth, top, fsw);
            var memory = test.Memory.Select(window => new Window(window.Address, reader.ReadBytes(window.Bytes.Length)));
            return new Outcome(faulted, state, [.. memory]);
        })];
    }

    private static void Exec(string program, params string[] arguments)
    {
        using var process = Process.Start(new ProcessStartInfo(program, arguments) { RedirectStandardError = true })!;
        var errors = process.StandardError.ReadToEnd();
        process.WaitForExit();

        if (process.ExitCode != 0)
            throw new InvalidOperationException($"{Path.GetFileName(program)} failed ({process.ExitCode}): {errors}");
    }
}
