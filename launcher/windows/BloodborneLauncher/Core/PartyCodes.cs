using System.IO;
using System.Net;
using System.Security.Cryptography;

namespace BloodborneLauncher.Core;

/// <summary>The host's party codes before the game starts: the same BBP3 codes the engine writes to party_code.txt
/// (engine/gpu/shim/party/party_code.cpp: encode_v3, fit_secret_to_code), from the saved secret (party_secret.txt, the
/// file the engine reads at every launch), the party port, whether a password is set and an address: the local network /
/// VPN address for the LAN code, the Nightwatch VPN tunnel address for a lobby row on the VPN route. The Internet code
/// comes only from the engine's party_code.txt while it hosts (it also knows UPnP and adds the IPv6 tail when party_ipv6
/// is on); the launcher shows no Internet code of its own (an Online party has none on the Host tab).</summary>
public static class PartyCodes
{
    public const string DefaultStun = "stun.l.google.com:19302";
    private const string Alphabet = "0123456789ABCDEFGHJKMNPQRSTVWXYZ";
    private static readonly uint[] Polynomials = { 0x07, 0x119, 0x233, 0x385, 0x80F };  // check widths 8..12
    private const int SecretBytes = 6, SecretBytesWithPassword = 4;

    /// <summary>"BBP3-XXXX-XXXX-...". lan: only the address's last octet is carried (the guest takes the rest from its own network).</summary>
    public static string Encode(bool lan, bool password, byte[] ipv4, int port, byte[] secret)
    {
        var wire = (lan ? 1 : 0) | (password ? 2 : 0) | (port == NetworkRoute.DefaultPort ? 8 : 0);
        var bits = new List<byte>();
        Put(bits, (uint)wire, 4);
        if (lan) Put(bits, ipv4[3], 8);
        else foreach (var b in ipv4) Put(bits, b, 8);
        if ((wire & 8) == 0) Put(bits, (uint)port, 16);
        for (var i = 0; i < (password ? SecretBytesWithPassword : SecretBytes); i++) Put(bits, secret[i], 8);
        var payload = bits.Count;
        var symbols = (payload + 8 + 4) / 5;
        var k = symbols * 5 - payload;  // 8..12 check bits
        Put(bits, Crc(bits, k), k);
        var text = new System.Text.StringBuilder("BBP3");
        for (var i = 0; i < symbols; i++)
        {
            if (i % 4 == 0) text.Append('-');
            var value = 0;
            for (var b = 0; b < 5; b++) value = value << 1 | bits[i * 5 + b];
            text.Append(Alphabet[value]);
        }
        return text.ToString();
    }


    private static void Put(List<byte> bits, uint value, int count)
    {
        for (var i = count - 1; i >= 0; i--) bits.Add((byte)(value >> i & 1));
    }

    private static uint Crc(List<byte> bits, int k)
    {
        var poly = Polynomials[k - 8];
        var mask = (1u << k) - 1;
        var register = mask;
        foreach (var bit in bits)
        {
            var top = (register >> (k - 1) & 1) ^ bit;
            register = register << 1 & mask;
            if (top != 0) register ^= poly;
        }
        return register;
    }

    /// <summary>party_secret.txt: 16 hex digits, 8 bytes, not all zero. Null for anything else.</summary>
    public static byte[]? ParseSecret(string? text)
    {
        text = text?.Trim();
        if (text is not { Length: 16 }) return null;
        try
        {
            var secret = Convert.FromHexString(text);
            return secret.Any(b => b != 0) ? secret : null;
        }
        catch (FormatException) { return null; }
    }

    /// <summary>The secret as a code carries it: 4 bytes with a password (the password keeps strangers out), 6 without. A
    /// stored secret of the other size is shortened or lengthened and a missing one made, as the engine does at start-up
    /// (fit_secret_to_code), so the code shown here is the one the game writes. Null / invalid in: a new random secret.</summary>
    public static byte[] FitSecret(byte[]? stored, bool password)
    {
        var s = new byte[8];
        if (stored is { Length: 8 } && stored.Any(b => b != 0)) stored.CopyTo(s, 0);
        var want = password ? SecretBytesWithPassword : SecretBytes;
        if (s.All(b => b == 0))
            do RandomNumberGenerator.Fill(s.AsSpan(0, want)); while (s.Take(want).All(b => b == 0));
        else if (s[6] != 0 || s[7] != 0 || password && (s[4] != 0 || s[5] != 0))
            Array.Clear(s, want, s.Length - want);
        else if (!password && s[4] == 0 && s[5] == 0)
            do RandomNumberGenerator.Fill(s.AsSpan(4, 2)); while (s[4] == 0 && s[5] == 0);
        return s;
    }

    /// <summary>The host's secret for this password state, read from (and, when the game is not running, saved to) the
    /// profile's party_secret.txt. Saving what the engine would save keeps the code the same when the game starts.</summary>
    public static byte[] HostSecret(string userDir, bool password, bool save)
    {
        var path = Path.Combine(userDir, "party_secret.txt");
        string? stored = null;
        try { if (File.Exists(path)) stored = File.ReadAllText(path); }
        catch (IOException) { }
        var secret = FitSecret(ParseSecret(stored), password);
        var hex = Convert.ToHexString(secret).ToLowerInvariant();
        if (save && stored?.Trim().ToLowerInvariant() != hex)
        {
            try { Directory.CreateDirectory(userDir); File.WriteAllText(path, hex + "\n"); }
            catch (IOException) { }
            catch (UnauthorizedAccessException) { }
        }
        return secret;
    }

    /// <summary>A new random secret in the profile's party_secret.txt (the game is not hosting; while it hosts, its own
    /// "new_code" command does this): the next Host start has a new party code and so a new mailbox.</summary>
    public static byte[] RenewSecret(string userDir, bool password)
    {
        var secret = FitSecret(null, password);
        Directory.CreateDirectory(userDir);
        var path = Path.Combine(userDir, "party_secret.txt");
        File.WriteAllText(path + ".tmp", Convert.ToHexString(secret).ToLowerInvariant() + "\n");
        File.Move(path + ".tmp", path, true);
        return secret;
    }

    /// <summary>The code lines of the engine's party_code.txt ("internet=...", "lan=...") while hosting; "" for a missing one.</summary>
    public static (string Internet, string Lan) ReadFile(string userDir)
    {
        string internet = "", lan = "";
        try
        {
            foreach (var line in File.ReadAllLines(Path.Combine(userDir, "party_code.txt")))
            {
                if (line.StartsWith("internet=")) internet = line[9..].Trim();
                else if (line.StartsWith("lan=")) lan = line[4..].Trim();
            }
        }
        catch (IOException) { }
        catch (UnauthorizedAccessException) { }
        return (internet, lan);
    }

    /// <summary>The IPv4 address in a STUN Binding success response to the request with this transaction id
    /// (XOR-MAPPED-ADDRESS, or the old MAPPED-ADDRESS). Null for anything else.</summary>
    public static string? ParseBindingResponse(ReadOnlySpan<byte> data, ReadOnlySpan<byte> transaction) =>
        ParseBindingEndpoint(data, transaction)?.Address.ToString();

    private static readonly byte[] MagicCookie = { 0x21, 0x12, 0xA4, 0x42 };

    /// <summary>The IPv4 address and port in a STUN Binding success response (RFC 5389) to the request with this 12-byte
    /// transaction id: XOR-MAPPED-ADDRESS, else the old MAPPED-ADDRESS. The packet comes from the network, so everything is
    /// checked before it is read: the header, the magic cookie, the transaction id, the message length (a multiple of 4
    /// inside the packet) and every attribute's length (inside the message; an address attribute of IPv4 is exactly 8
    /// bytes). A malformed packet gives null, never an exception; IPv6 answers are skipped.</summary>
    public static IPEndPoint? ParseBindingEndpoint(ReadOnlySpan<byte> data, ReadOnlySpan<byte> transaction)
    {
        if (transaction.Length != 12 || data.Length < 20 || data[0] != 0x01 || data[1] != 0x01
            || !data.Slice(4, 4).SequenceEqual(MagicCookie) || !data.Slice(8, 12).SequenceEqual(transaction)) return null;
        var length = data[2] << 8 | data[3];
        if ((length & 3) != 0 || length > data.Length - 20) return null;
        var end = 20 + length;
        IPEndPoint? plain = null;
        for (var at = 20; at < end;)
        {
            if (end - at < 4) return null;
            var type = data[at] << 8 | data[at + 1];
            var size = data[at + 2] << 8 | data[at + 3];
            var value = at + 4;
            if (size > end - value) return null;
            if ((type == 0x0020 || type == 0x0001) && size >= 4 && data[value + 1] == 1)
            {
                if (size != 8) return null;
                var xor = type == 0x0020;
                var port = (data[value + 2] << 8 | data[value + 3]) ^ (xor ? 0x2112 : 0);
                var ip = new byte[4];
                for (var i = 0; i < 4; i++) ip[i] = (byte)(data[value + 4 + i] ^ (xor ? MagicCookie[i] : 0));
                var found = new IPEndPoint(new IPAddress(ip), port);
                if (xor) return found;
                plain ??= found;
            }
            var padded = size + 3 & ~3;
            if (padded > end - value) break;  // the last attribute's padding may be missing
            at = value + padded;
        }
        return plain;
    }
}
