using System.Buffers.Binary;
using System.IO.Compression;
using System.Text;

namespace Prep.Features.Icon;

// 8-bit rgba, the png windows keeps its large icons in
internal readonly record struct Png(int Width, int Height, byte[] Pixels)
{
    private static ReadOnlySpan<byte> Signature => [0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a];

    internal static Png Decode(ReadOnlySpan<byte> file)
    {
        if (!file.StartsWith(Signature))
            throw new InvalidDataException("the icon is not a png");

        var (width, height) = (0, 0);
        using var compressed = new MemoryStream();

        for (var at = 8; at < file.Length;)
        {
            var length = BinaryPrimitives.ReadInt32BigEndian(file[at..]);
            var body = file.Slice(at + 8, length);

            switch (Encoding.ASCII.GetString(file.Slice(at + 4, 4)))
            {
                case "IHDR" when body[8] != 8 || body[9] != 6 || body[12] != 0:
                    throw new InvalidDataException("the icon is not an 8-bit rgba png");
                case "IHDR":
                    (width, height) = (BinaryPrimitives.ReadInt32BigEndian(body), BinaryPrimitives.ReadInt32BigEndian(body[4..]));
                    break;
                case "IDAT":
                    compressed.Write(body);
                    break;
            }
            at += 12 + length;
        }

        var stride = width * 4;
        var filtered = new byte[(stride + 1) * height];
        compressed.Position = 0;
        using (var inflate = new ZLibStream(compressed, CompressionMode.Decompress))
            inflate.ReadExactly(filtered);

        var pixels = new byte[stride * height];

        for (var y = 0; y < height; y++)
        {
            var filter = filtered[y * (stride + 1)];

            for (var x = 0; x < stride; x++)
            {
                int left = x >= 4 ? pixels[y * stride + x - 4] : 0;
                int up = y > 0 ? pixels[(y - 1) * stride + x] : 0;
                int corner = x >= 4 && y > 0 ? pixels[(y - 1) * stride + x - 4] : 0;

                pixels[y * stride + x] = (byte)(filtered[y * (stride + 1) + 1 + x] + filter switch
                {
                    0 => 0,
                    1 => left,
                    2 => up,
                    3 => (left + up) / 2,
                    4 => Paeth(left, up, corner),
                    _ => throw new InvalidDataException($"the icon uses png filter {filter}"),
                });
            }
        }
        return new Png(width, height, pixels);
    }

    // nearest neighbour, which keeps pixel art sharp
    internal Png Scaled(int size)
    {
        var pixels = new byte[size * size * 4];

        for (var y = 0; y < size; y++)
            for (var x = 0; x < size; x++)
                Pixels.AsSpan((y * Height / size * Width + x * Width / size) * 4, 4).CopyTo(pixels.AsSpan((y * size + x) * 4));

        return new Png(size, size, pixels);
    }

    internal byte[] Encode()
    {
        using var compressed = new MemoryStream();
        using (var deflate = new ZLibStream(compressed, CompressionLevel.SmallestSize))
            for (var y = 0; y < Height; y++)
            {
                deflate.WriteByte(0);
                deflate.Write(Pixels, y * Width * 4, Width * 4);
            }

        var header = new byte[13];
        BinaryPrimitives.WriteInt32BigEndian(header, Width);
        BinaryPrimitives.WriteInt32BigEndian(header.AsSpan(4), Height);
        header[8] = 8;
        header[9] = 6;

        using var file = new MemoryStream();
        file.Write(Signature);
        Chunk(file, "IHDR", header);
        Chunk(file, "IDAT", compressed.ToArray());
        Chunk(file, "IEND", []);
        return file.ToArray();
    }

    private static int Paeth(int left, int up, int corner)
    {
        var estimate = left + up - corner;
        var (toLeft, toUp, toCorner) = (Math.Abs(estimate - left), Math.Abs(estimate - up), Math.Abs(estimate - corner));
        return toLeft <= toUp && toLeft <= toCorner ? left : toUp <= toCorner ? up : corner;
    }

    private static void Chunk(Stream file, string type, ReadOnlySpan<byte> body)
    {
        var chunk = new byte[12 + body.Length];
        BinaryPrimitives.WriteInt32BigEndian(chunk, body.Length);
        Encoding.ASCII.GetBytes(type, chunk.AsSpan(4));
        body.CopyTo(chunk.AsSpan(8));
        BinaryPrimitives.WriteUInt32BigEndian(chunk.AsSpan(8 + body.Length), Crc(chunk.AsSpan(4, 4 + body.Length)));
        file.Write(chunk);
    }

    private static uint Crc(ReadOnlySpan<byte> data)
    {
        var crc = ~0u;

        foreach (var value in data)
        {
            crc ^= value;
            for (var bit = 0; bit < 8; bit++)
                crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
        }
        return ~crc;
    }
}
