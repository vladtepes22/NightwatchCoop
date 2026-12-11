using System.Net;
using System.Net.Sockets;
using System.Text;

namespace BloodborneLauncher.Core.Online;

/// <summary>Which code a decoded value came from.</summary>
public enum CodeKind
{
    /// <summary>"BBG1-": a guest's IPv4 UDP endpoint (host side "Connect a guest"; also the relay code "Join through a member").</summary>
    Guest4,
    /// <summary>"BBG6-": a guest's IPv6 UDP endpoint.</summary>
    Guest6,
    /// <summary>"BBP3-": a party code (optionally with the "+6" IPv6 tail).</summary>
    Party,
}

/// <summary>A guest code's endpoint. <see cref="Code"/> is the canonical text (what goes to the game).</summary>
public sealed record GuestEndpoint(CodeKind Kind, IPAddress Address, int Port)
{
    public string Code => Kind == CodeKind.Guest4 ? GuestCodes.EncodeGuest4(Address, Port) : GuestCodes.EncodeGuest6(Address, Port);
}

/// <summary>A BBP3 party code. <see cref="Ipv4"/> is the full address, or for a LAN code only its last octet (the other
/// three zero, <see cref="Lan"/> set). <see cref="Secret"/> is 6 bytes, or 4 with <see cref="Password"/>.</summary>
public sealed record PartyCodeInfo(bool Lan, bool Password, bool RelayOnly, byte[] Ipv4, int Port, byte[] Secret, byte[]? Ipv6)
{
    public string Code => GuestCodes.EncodeParty(this);
    public IPAddress Address4 => new(Ipv4);
    public IPAddress? Address6 => Ipv6 == null ? null : new IPAddress(Ipv6);
}

/// <summary>Strict decoders for the codes the online pieces carry, ported from the engine so they accept exactly what it
/// writes: BBG1 / BBG6 (engine/gpu/shim/party/party_rudp.cpp encode_guest_code / encode_guest_code6: crc8 poly 0x07 init
/// 0x5A, network-order address then port) and BBP3 (party_code.cpp encode_v3: flags nibble, address, port unless default,
/// secret, CRC of 8..12 bits, init all ones; the "+6" tail: 16 address bytes + crc8 poly 0x07 init 0). Relay codes are BBG1
/// codes (party_netroute.cpp parse_relay_token).
///
/// Stricter than the engine's typing-friendly decoders, because these values come from other machines, not a keyboard:
/// the prefix must be exact, only the alphabet's symbols and '-' (any case) are allowed (no blanks, no I / L / O stand-ins),
/// the symbol count is exact, the CRC must match, padding bits must be zero, port 0 is refused, and the value must
/// re-encode to the same symbols (one canonical spelling per value: e.g. a BBP3 code that writes port 9307 out instead of
/// setting the default-port flag is refused). Older BBP2 / BBP1 codes and "host:port" are not accepted here.</summary>
public static class GuestCodes
{
    private const string Alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    public const int DefaultPort = 9307;
    private const int FlagLan = 1, FlagPassword = 2, FlagRelayOnly = 4, FlagDefaultPort = 8;
    private const int MaxText = 128;

    // ---------------------------------------------------------------- BBG1 / BBG6

    private static byte Crc8Guest(ReadOnlySpan<byte> data) => Crc8(data, 0x5a);

    private static byte Crc8(ReadOnlySpan<byte> data, byte init)
    {
        var crc = init;
        foreach (var b in data)
        {
            crc ^= b;
            for (var i = 0; i < 8; i++) crc = (byte)((crc & 0x80) != 0 ? crc << 1 ^ 0x07 : crc << 1);
        }
        return crc;
    }

    public static string EncodeGuest4(IPAddress address, int port)
    {
        if (address.AddressFamily != AddressFamily.InterNetwork || port is < 1 or > 65535) throw new ArgumentException("not an IPv4 endpoint");
        var b = new byte[7];
        address.GetAddressBytes().CopyTo(b, 0);
        b[4] = (byte)(port >> 8);
        b[5] = (byte)port;
        b[6] = Crc8Guest(b.AsSpan(0, 6));
        ulong v = 0;
        foreach (var x in b) v = v << 8 | x;
        var s = new StringBuilder();
        for (var i = 11; i >= 0; i--) s.Append(Alphabet[(int)(v >> (5 * i) & 31)]);
        return "BBG1-" + s.ToString(0, 4) + "-" + s.ToString(4, 4) + "-" + s.ToString(8, 4);
    }

    public static string EncodeGuest6(IPAddress address, int port)
    {
        if (address.AddressFamily != AddressFamily.InterNetworkV6 || address.ScopeId != 0 || port is < 1 or > 65535)
            throw new ArgumentException("not an IPv6 endpoint");
        var b = new byte[19];
        address.GetAddressBytes().CopyTo(b, 0);
        b[16] = (byte)(port >> 8);
        b[17] = (byte)port;
        b[18] = Crc8Guest(b.AsSpan(0, 18));
        return "BBG6" + Grouped(ToSymbols(b));
    }

    /// <summary>A BBG1 or BBG6 code, strictly; null for anything else.</summary>
    public static GuestEndpoint? DecodeGuest(string? text) => DecodeGuest4(text) ?? DecodeGuest6(text);

    public static GuestEndpoint? DecodeGuest4(string? text)
    {
        if (Symbols(text, "BBG1") is not { Length: 12 } values) return null;
        ulong v = 0;
        foreach (var x in values) v = v << 5 | (uint)x;
        if (v >> 56 != 0) return null;
        var b = new byte[7];
        for (var i = 6; i >= 0; i--, v >>= 8) b[i] = (byte)v;
        if (Crc8Guest(b.AsSpan(0, 6)) != b[6]) return null;
        var port = b[4] << 8 | b[5];
        return port == 0 ? null : new GuestEndpoint(CodeKind.Guest4, new IPAddress(b.AsSpan(0, 4)), port);
    }

    public static GuestEndpoint? DecodeGuest6(string? text)
    {
        if (Symbols(text, "BBG6") is not { Length: 31 } values || FromSymbols(values, 19) is not { } b) return null;
        if (Crc8Guest(b.AsSpan(0, 18)) != b[18]) return null;
        var port = b[16] << 8 | b[17];
        return port == 0 ? null : new GuestEndpoint(CodeKind.Guest6, new IPAddress(b.AsSpan(0, 16)), port);
    }

    // ---------------------------------------------------------------- BBP3

    /// <summary>The engine's encode_v3 (and the "+6" tail), every flag included.</summary>
    public static string EncodeParty(PartyCodeInfo code)
    {
        var wire = (code.Lan ? FlagLan : 0) | (code.Password ? FlagPassword : 0) | (code.RelayOnly ? FlagRelayOnly : 0) |
                   (code.Port == DefaultPort ? FlagDefaultPort : 0);
        if (code.Port is < 1 or > 65535 || code.Ipv4.Length != 4 || code.Secret.Length != (code.Password ? 4 : 6) ||
            code.Ipv6 is { Length: not 16 })
            throw new ArgumentException("not a BBP3 party code");
        var bits = new List<byte>();
        Put(bits, (uint)wire, 4);
        if (code.Lan) Put(bits, code.Ipv4[3], 8);
        else foreach (var b in code.Ipv4) Put(bits, b, 8);
        if ((wire & FlagDefaultPort) == 0) Put(bits, (uint)code.Port, 16);
        foreach (var b in code.Secret) Put(bits, b, 8);
        var payload = bits.Count;
        var symbols = PartySymbols(wire);
        var k = symbols * 5 - payload;
        Put(bits, CrcBits(bits, payload, k), k);
        var text = new StringBuilder("BBP3");
        for (var i = 0; i < symbols; i++)
        {
            if (i % 4 == 0) text.Append('-');
            var value = 0;
            for (var b = 0; b < 5; b++) value = value << 1 | bits[i * 5 + b];
            text.Append(Alphabet[value]);
        }
        if (code.Ipv6 != null)
        {
            var raw = new byte[17];
            code.Ipv6.CopyTo(raw, 0);
            raw[16] = Crc8(raw.AsSpan(0, 16), 0);
            text.Append("+6").Append(Grouped(ToSymbols(raw)));
        }
        return text.ToString();
    }

    /// <summary>A BBP3 code, strictly; null for anything else (BBP2 / BBP1 / host:port included).</summary>
    public static PartyCodeInfo? DecodeParty(string? text)
    {
        if (text == null || text.Length > MaxText) return null;
        var original = text;
        byte[]? ipv6 = null;
        var plus = text.IndexOf('+');
        if (plus >= 0)
        {
            var tail = text[(plus + 1)..];
            if (!tail.StartsWith('6') || Symbols(tail[1..], "") is not { Length: 28 } values6 || FromSymbols(values6, 17) is not { } raw ||
                Crc8(raw.AsSpan(0, 16), 0) != raw[16]) return null;
            ipv6 = raw[..16];
            text = text[..plus];
        }
        if (Symbols(text, "BBP3") is not { Length: > 0 } values) return null;
        var wire = values[0] >> 1;
        if (values.Length != PartySymbols(wire)) return null;
        var bits = new List<byte>(values.Length * 5);
        foreach (var v in values) Put(bits, (uint)v, 5);
        var payload = PartyPayloadBits(wire);
        var k = bits.Count - payload;
        var at = payload;
        if (Get(bits, ref at, k) != CrcBits(bits, payload, k)) return null;
        at = 4;
        var lan = (wire & FlagLan) != 0;
        var ipv4 = new byte[4];
        if (lan) ipv4[3] = (byte)Get(bits, ref at, 8);
        else for (var i = 0; i < 4; i++) ipv4[i] = (byte)Get(bits, ref at, 8);
        var port = (wire & FlagDefaultPort) != 0 ? DefaultPort : (int)Get(bits, ref at, 16);
        var password = (wire & FlagPassword) != 0;
        var secret = new byte[password ? 4 : 6];
        for (var i = 0; i < secret.Length; i++) secret[i] = (byte)Get(bits, ref at, 8);
        if (port == 0) return null;
        var code = new PartyCodeInfo(lan, password, (wire & FlagRelayOnly) != 0, ipv4, port, secret, ipv6);
        // one spelling per value: the explicit-port form of 9307 re-encodes with the default-port flag
        return Canonical(code.Code) == Canonical(original) ? code : null;
    }

    private static int PartyPayloadBits(int wire) =>
        4 + ((wire & FlagLan) != 0 ? 8 : 32) + ((wire & FlagDefaultPort) != 0 ? 0 : 16) + 8 * ((wire & FlagPassword) != 0 ? 4 : 6);

    private static int PartySymbols(int wire) => (PartyPayloadBits(wire) + 8 + 4) / 5;

    private static uint CrcBits(List<byte> bits, int n, int k)
    {
        uint[] polynomials = { 0x07, 0x119, 0x233, 0x385, 0x80F };
        uint poly = polynomials[k - 8], mask = (1u << k) - 1, register = mask;
        for (var i = 0; i < n; i++)
        {
            var top = (register >> (k - 1) & 1) ^ bits[i];
            register = register << 1 & mask;
            if (top != 0) register ^= poly;
        }
        return register;
    }

    // ---------------------------------------------------------------- symbols

    private static void Put(List<byte> bits, uint value, int count)
    {
        for (var i = count - 1; i >= 0; i--) bits.Add((byte)(value >> i & 1));
    }

    private static uint Get(List<byte> bits, ref int at, int count)
    {
        uint v = 0;
        for (var i = 0; i < count; i++) v = v << 1 | bits[at++];
        return v;
    }

    /// <summary>The symbol values after <paramref name="prefix"/> (exact, any case), '-' ignored; null for any other character
    /// or a missing prefix.</summary>
    private static int[]? Symbols(string? text, string prefix)
    {
        if (text == null || text.Length > MaxText || !text.StartsWith(prefix, StringComparison.OrdinalIgnoreCase)) return null;
        var values = new List<int>();
        foreach (var c in text.AsSpan(prefix.Length))
        {
            if (c == '-') continue;
            var v = c > 0x7f ? -1 : Alphabet.IndexOf(char.ToUpperInvariant(c));
            if (v < 0) return null;
            values.Add(v);
        }
        return values.ToArray();
    }

    private static string Canonical(string text) => text.Replace("-", "").ToUpperInvariant();

    private static string ToSymbols(byte[] raw)
    {
        var s = new StringBuilder();
        uint acc = 0;
        var bits = 0;
        foreach (var x in raw)
        {
            acc = acc << 8 | x;
            bits += 8;
            while (bits >= 5)
            {
                s.Append(Alphabet[(int)(acc >> (bits - 5) & 31)]);
                bits -= 5;
            }
        }
        if (bits > 0) s.Append(Alphabet[(int)(acc << (5 - bits) & 31)]);
        return s.ToString();
    }

    private static string Grouped(string symbols)
    {
        var s = new StringBuilder();
        for (var i = 0; i < symbols.Length; i++)
        {
            if (i % 4 == 0) s.Append('-');
            s.Append(symbols[i]);
        }
        return s.ToString();
    }

    /// <summary>Exactly <paramref name="n"/> bytes with zero padding bits, or null (the engine's from_symbols).</summary>
    private static byte[]? FromSymbols(int[] values, int n)
    {
        var raw = new byte[n];
        var got = 0;
        uint acc = 0;
        var bits = 0;
        foreach (var v in values)
        {
            acc = acc << 5 | (uint)v;
            bits += 5;
            if (bits >= 8)
            {
                if (got >= n) return null;
                raw[got++] = (byte)(acc >> (bits - 8));
                bits -= 8;
            }
        }
        return got == n && (acc & ((1u << bits) - 1)) == 0 ? raw : null;
    }
}
