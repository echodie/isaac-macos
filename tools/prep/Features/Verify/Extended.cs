namespace Prep.Features.Verify;

internal static class Extended
{
    internal static byte[] FromDouble(double value)
    {
        var bits = BitConverter.DoubleToUInt64Bits(value);
        var fraction = bits & 0xfffffffffffffUL;
        var exponent = (uint)(bits >> 52) & 0x7ff;
        var (extended, mantissa) = exponent switch
        {
            0x7ff => (0x7fffu, 1UL << 63 | fraction << 11),
            0 when fraction == 0 => (0u, 0UL),
            0 => ((uint)(63 - ulong.LeadingZeroCount(fraction)) + 16383 - 1074, fraction << (int)ulong.LeadingZeroCount(fraction)),
            _ => (exponent - 1023 + 16383, 1UL << 63 | fraction << 11),
        };

        var bytes = new byte[10];
        BitConverter.TryWriteBytes(bytes, mantissa);
        BitConverter.TryWriteBytes(bytes.AsSpan(8), (ushort)(bits >> 63 << 15 | extended));
        return bytes;
    }

    internal static byte[] FromInteger(ulong value)
    {
        var bytes = new byte[10];
        BitConverter.TryWriteBytes(bytes, value);
        BitConverter.TryWriteBytes(bytes.AsSpan(8), (ushort)0xffff);
        return bytes;
    }

    internal static double ToDouble(ReadOnlySpan<byte> bytes)
    {
        var mantissa = BitConverter.ToUInt64(bytes);
        var word = BitConverter.ToUInt16(bytes[8..]);
        var sign = (ulong)(word >> 15) << 63;
        var exponent = word & 0x7fff;

        if (exponent == 0x7fff)
            return BitConverter.UInt64BitsToDouble(sign | 0x7ffUL << 52 | mantissa << 1 >> 12);

        if (mantissa == 0)
            return BitConverter.UInt64BitsToDouble(sign);

        var value = Math.ScaleB(mantissa, exponent - 16383 - 63);
        return sign != 0 ? -value : value;
    }

    internal static ulong Mantissa(ReadOnlySpan<byte> bytes) => BitConverter.ToUInt64(bytes);
}
