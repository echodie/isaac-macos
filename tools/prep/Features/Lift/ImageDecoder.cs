using Iced.Intel;
using Prep.Common.Pe;

namespace Prep.Features.Lift;

internal sealed class ImageDecoder
{
    private readonly ImageCodeReader _reader;
    private readonly Decoder _decoder;
    private readonly uint _base;

    internal ImageDecoder(PeImage image)
    {
        _base = image.ImageBase;
        _reader = new ImageCodeReader(image.Memory);
        _decoder = Decoder.Create(32, _reader);
    }

    internal Instruction Decode(uint va)
    {
        _reader.Position = (int)(va - _base);
        _decoder.IP = va;
        return _decoder.Decode();
    }

    private sealed class ImageCodeReader(ReadOnlyMemory<byte> memory) : CodeReader
    {
        internal int Position { get; set; }

        public override int ReadByte() =>
            Position < memory.Length ? memory.Span[Position++] : -1;
    }
}
