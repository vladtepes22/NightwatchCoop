using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text.Json;

namespace BloodborneLauncher.Core.Online;

/// <summary>The work a new identity brings to <c>/v1/id/register</c> (PROTOCOL.md 1.13): an 8-byte counter whose
/// <c>SHA-256("nw-pow-v1" || key_id || u32be(day) || counter)</c> starts with as many zero bits as the server asks. It is
/// good for this key id and that UTC day only. The server names the bits and the day in its refusal
/// (<c>{"error":"pow_required","pow":{"bits","day"}}</c>), so the launcher follows any number up to <see cref="MaxBits"/>.
/// The search runs on its own threads below normal priority, never on the caller's.</summary>
public static class RegisterWork
{
    /// <summary>More than this is refused: about 4 billion hashes, an hour on a slow PC.</summary>
    public const int MaxBits = 32;
    public const int CounterLength = 8;
    private const int MessageLength = 9 + OnlineCrypto.KeyIdLength + 4 + CounterLength;
    private const int CounterAt = MessageLength - CounterLength;

    /// <summary>What a refusal asks for.</summary>
    public sealed record Asked(int Bits, long Day);

    /// <summary>A found counter and what it proves.</summary>
    public sealed record Found(long Day, int Bits, byte[] Counter);

    /// <summary>The hashed bytes.</summary>
    public static byte[] Message(ReadOnlySpan<byte> keyId, long day, ReadOnlySpan<byte> counter)
    {
        if (keyId.Length != OnlineCrypto.KeyIdLength || counter.Length != CounterLength || day is < 0 or > uint.MaxValue)
            throw new ArgumentException("a 16-byte key id, a day and an 8-byte counter are expected");
        var message = new byte[MessageLength];
        "nw-pow-v1"u8.CopyTo(message);
        keyId.CopyTo(message.AsSpan(9));
        BinaryPrimitives.WriteUInt32BigEndian(message.AsSpan(9 + OnlineCrypto.KeyIdLength), (uint)day);
        counter.CopyTo(message.AsSpan(CounterAt));
        return message;
    }

    /// <summary>The leading zero bits of a hash.</summary>
    public static int ZeroBits(ReadOnlySpan<byte> hash)
    {
        var bits = 0;
        foreach (var b in hash)
        {
            if (b != 0) return bits + System.Numerics.BitOperations.LeadingZeroCount(b) - 24;
            bits += 8;
        }
        return bits;
    }

    /// <summary>The zero bits a counter proves for a key id and day.</summary>
    public static int Bits(ReadOnlySpan<byte> keyId, long day, ReadOnlySpan<byte> counter) => ZeroBits(SHA256.HashData(Message(keyId, day, counter)));

    /// <summary>The <c>pow</c> object of a "pow_required" answer, or null when it is absent or out of range.</summary>
    public static Asked? Read(StrictJson? answer)
    {
        if (answer?.Raw("pow") is not { ValueKind: JsonValueKind.Object } pow) return null;
        if (!pow.TryGetProperty("bits", out var b) || b.ValueKind != JsonValueKind.Number || !b.TryGetInt32(out var bits)) return null;
        if (!pow.TryGetProperty("day", out var d) || d.ValueKind != JsonValueKind.Number || !d.TryGetInt64(out var day)) return null;
        return bits is >= 0 and <= MaxBits && day is >= 0 and <= uint.MaxValue ? new Asked(bits, day) : null;
    }

    /// <summary>The first counter from <paramref name="start"/> upwards (big-endian) that proves <paramref name="bits"/>:
    /// one thread, the same answer every time (vectors and tests).</summary>
    internal static byte[] First(ReadOnlySpan<byte> keyId, long day, int bits, ulong start = 0)
    {
        var message = Message(keyId, day, new byte[CounterLength]);
        Span<byte> hash = stackalloc byte[32];
        for (var n = start; ; n++)
        {
            BinaryPrimitives.WriteUInt64BigEndian(message.AsSpan(CounterAt), n);
            SHA256.HashData(message, hash);
            if (Enough(hash, bits)) return message[CounterAt..];
        }
    }

    private static bool Enough(ReadOnlySpan<byte> hash, int bits) =>
        bits <= 0 || BinaryPrimitives.ReadUInt64BigEndian(hash) >> (64 - bits) == 0;

    /// <summary>How many threads search: every core but one (the window's), at most 8.</summary>
    public static int DefaultThreads => Math.Clamp(Environment.ProcessorCount - 1, 1, 8);

    /// <summary>Searches a counter that proves <paramref name="bits"/> (0..<see cref="MaxBits"/>). Null when cancelled.
    /// <paramref name="hashes"/> (tests, measurements) receives the hashes tried.</summary>
    public static Task<Found?> SolveAsync(byte[] keyId, long day, int bits, CancellationToken cancel, int threads = 0, Action<long>? hashes = null)
    {
        if (bits is < 0 or > MaxBits) throw new ArgumentOutOfRangeException(nameof(bits));
        var template = Message(keyId, day, new byte[CounterLength]);
        var done = new TaskCompletionSource<Found?>(TaskCreationOptions.RunContinuationsAsynchronously);
        if (threads <= 0) threads = DefaultThreads;
        byte[]? winner = null;
        long tried = 0;
        var running = threads;
        for (var t = 0; t < threads; t++)
        {
            var index = (byte)t;
            var thread = new Thread(() =>
            {
                // each thread has its own first counter byte, so no two try the same counter
                var message = template.ToArray();
                message[CounterAt] = index;
                var low = message.AsSpan(CounterAt + 1, 7);
                Span<byte> hash = stackalloc byte[32];
                Span<byte> wide = stackalloc byte[8];
                long mine = 0;
                for (ulong n = 0; ; n++)
                {
                    if ((n & 0xFFF) == 0 && (Volatile.Read(ref winner) != null || cancel.IsCancellationRequested)) break;
                    BinaryPrimitives.WriteUInt64BigEndian(wide, n);
                    wide[1..].CopyTo(low);
                    SHA256.HashData(message, hash);
                    mine++;
                    if (!Enough(hash, bits)) continue;
                    Interlocked.CompareExchange(ref winner, message[CounterAt..], null);
                    break;
                }
                Interlocked.Add(ref tried, mine);
                // the last thread out answers (the others stop within 4096 hashes of the first counter found)
                if (Interlocked.Decrement(ref running) != 0) return;
                hashes?.Invoke(Interlocked.Read(ref tried));
                done.TrySetResult(Volatile.Read(ref winner) is { } counter ? new Found(day, bits, counter) : null);
            })
            { IsBackground = true, Priority = ThreadPriority.BelowNormal, Name = "online registration" };
            thread.Start();
        }
        return done.Task;
    }
}
