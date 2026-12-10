using System.Security.Cryptography;
using Org.BouncyCastle.Asn1.X9;
using Org.BouncyCastle.Crypto.Agreement;
using Org.BouncyCastle.Crypto.Digests;
using Org.BouncyCastle.Crypto.Generators;
using Org.BouncyCastle.Crypto.Parameters;
using Org.BouncyCastle.Crypto.Signers;
using Org.BouncyCastle.Math;
using Org.BouncyCastle.Security;
using BcPoint = Org.BouncyCastle.Math.EC.ECPoint;

namespace BloodborneLauncher.Core.Online;

/// <summary>The P-256 operations the online protocol needs (PROTOCOL.md 1.1): key pairs, ECDSA-SHA256 in the 64-byte
/// r || s form, and ECDH that yields the 32-byte X coordinate. A private key travels as its 32-byte scalar, a public key as
/// SEC1 uncompressed (65 bytes, 0x04 || X || Y).
///
/// Two backends give the same bytes: CNG (.NET's ECDsa / ECDiffieHellman) on Windows and BouncyCastle (managed code)
/// under Wine / Proton, whose CNG cannot make or load a P-256 key (see <see cref="Core.VpnKey"/>). BB_ONLINE_KEYS=bc / cng
/// forces one; the tests run both and cross-check them.</summary>
public interface IP256
{
    string Name { get; }
    /// <summary>A fresh pair: (32-byte private scalar, 65-byte public key).</summary>
    (byte[] Private, byte[] Public) NewKeyPair();
    /// <summary>ECDSA-SHA256 over <paramref name="data"/>, IEEE P1363 (r || s, 64 bytes).</summary>
    byte[] Sign(byte[] privateKey, ReadOnlySpan<byte> data);
    /// <summary>True when <paramref name="signature"/> (64 bytes, r || s; high S accepted) verifies. False for any malformed input.</summary>
    bool Verify(byte[] publicKey, ReadOnlySpan<byte> data, ReadOnlySpan<byte> signature);
    /// <summary>The X coordinate (32 bytes) of private * peer. Throws <see cref="CryptographicException"/> for a peer key that is
    /// not a valid point.</summary>
    byte[] Agree(byte[] privateKey, byte[] peerPublic);
}

public static class P256
{
    public const int PrivateLength = 32, PublicLength = 65, SignatureLength = 64;

    internal static readonly X9ECParameters Curve = ECNamedCurveTable.GetByName("P-256");
    internal static readonly ECDomainParameters Domain = new(Curve.Curve, Curve.G, Curve.N, Curve.H, Curve.GetSeed());

    public static readonly IP256 Cng = new CngP256();
    public static readonly IP256 Bc = new BcP256();

    /// <summary>Tests only: replaces the choice below for this process.</summary>
    internal static IP256? Override;

    /// <summary>BB_ONLINE_KEYS=bc / cng forces a backend; otherwise BouncyCastle under Wine, CNG elsewhere.</summary>
    public static IP256 Current => Override ?? (Environment.GetEnvironmentVariable("BB_ONLINE_KEYS") switch
    {
        "bc" => Bc,
        "cng" => Cng,
        _ => WineHost.IsWine ? Bc : Cng,
    });

    /// <summary>A SEC1 uncompressed key that is a point on P-256 (not infinity). Compressed and hybrid forms are refused.</summary>
    public static bool IsValidPublic(ReadOnlySpan<byte> key) => DecodePoint(key) != null;

    internal static BcPoint? DecodePoint(ReadOnlySpan<byte> key)
    {
        if (key.Length != PublicLength || key[0] != 0x04) return null;
        try
        {
            var point = Curve.Curve.DecodePoint(key.ToArray());  // checks the curve equation
            return point.IsInfinity ? null : point;
        }
        catch (ArgumentException) { return null; }
    }

    /// <summary>The public key of a private scalar (managed math, the same on every backend). Throws for a scalar outside
    /// [1, n-1].</summary>
    public static byte[] PublicOf(ReadOnlySpan<byte> privateKey)
    {
        var d = Scalar(privateKey);
        return Curve.G.Multiply(d).Normalize().GetEncoded(false);
    }

    internal static BigInteger Scalar(ReadOnlySpan<byte> privateKey)
    {
        if (privateKey.Length != PrivateLength) throw new CryptographicException("not a P-256 private key");
        var d = new BigInteger(1, privateKey.ToArray());
        if (d.SignValue <= 0 || d.CompareTo(Curve.N) >= 0) throw new CryptographicException("not a P-256 private key");
        return d;
    }

    internal static byte[] Fixed32(BigInteger value) => Org.BouncyCastle.Utilities.BigIntegers.AsUnsignedByteArray(32, value);

    /// <summary>The other valid signature of the same message: s replaced by n - s (tests: high S must verify).</summary>
    internal static byte[] FlipS(ReadOnlySpan<byte> signature)
    {
        var s = new BigInteger(1, signature[32..].ToArray());
        var flipped = new byte[64];
        signature[..32].CopyTo(flipped);
        Fixed32(Curve.N.Subtract(s)).CopyTo(flipped, 32);
        return flipped;
    }

    private sealed class CngP256 : IP256
    {
        public string Name => "cng";

        public (byte[], byte[]) NewKeyPair()
        {
            using var key = ECDsa.Create(ECCurve.NamedCurves.nistP256);
            var p = key.ExportParameters(true);
            try { return (Pad(p.D!), Public(p.Q)); }
            finally { CryptographicOperations.ZeroMemory(p.D); }
        }

        public byte[] Sign(byte[] privateKey, ReadOnlySpan<byte> data)
        {
            using var key = ECDsa.Create(Parameters(privateKey, PublicOf(privateKey)));
            return key.SignData(data, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
        }

        public bool Verify(byte[] publicKey, ReadOnlySpan<byte> data, ReadOnlySpan<byte> signature)
        {
            if (signature.Length != SignatureLength || !IsValidPublic(publicKey)) return false;
            try
            {
                using var key = ECDsa.Create(Parameters(null, publicKey));
                return key.VerifyData(data, signature, HashAlgorithmName.SHA256, DSASignatureFormat.IeeeP1363FixedFieldConcatenation);
            }
            catch (CryptographicException) { return false; }
        }

        public byte[] Agree(byte[] privateKey, byte[] peerPublic)
        {
            if (!IsValidPublic(peerPublic)) throw new CryptographicException("not a P-256 public key");
            using var own = ECDiffieHellman.Create(Parameters(privateKey, PublicOf(privateKey)));
            using var peer = ECDiffieHellman.Create(Parameters(null, peerPublic));
            return own.DeriveRawSecretAgreement(peer.PublicKey);
        }

        private static ECParameters Parameters(byte[]? privateKey, byte[] publicKey) => new()
        {
            Curve = ECCurve.NamedCurves.nistP256,
            D = privateKey?.ToArray(),
            Q = new ECPoint { X = publicKey[1..33], Y = publicKey[33..65] },
        };

        private static byte[] Public(ECPoint q)
        {
            var key = new byte[PublicLength];
            key[0] = 0x04;
            Pad(q.X!).CopyTo(key, 1);
            Pad(q.Y!).CopyTo(key, 33);
            return key;
        }

        private static byte[] Pad(byte[] value)
        {
            if (value.Length == 32) return value.ToArray();
            var padded = new byte[32];
            value.CopyTo(padded, 32 - value.Length);
            return padded;
        }
    }

    /// <summary>BouncyCastle. Signatures use RFC 6979 deterministic nonces (no dependence on the random source, and the
    /// generated vectors stay the same from run to run); verifiers do not care which nonce was used.</summary>
    private sealed class BcP256 : IP256
    {
        public string Name => "bc";

        public (byte[], byte[]) NewKeyPair()
        {
            var generator = new ECKeyPairGenerator();
            generator.Init(new ECKeyGenerationParameters(Domain, new SecureRandom()));
            var pair = generator.GenerateKeyPair();
            var d = ((ECPrivateKeyParameters)pair.Private).D;
            return (Fixed32(d), ((ECPublicKeyParameters)pair.Public).Q.Normalize().GetEncoded(false));
        }

        public byte[] Sign(byte[] privateKey, ReadOnlySpan<byte> data)
        {
            var signer = new ECDsaSigner(new HMacDsaKCalculator(new Sha256Digest()));
            signer.Init(true, new ECPrivateKeyParameters(Scalar(privateKey), Domain));
            var rs = signer.GenerateSignature(SHA256.HashData(data));
            var signature = new byte[SignatureLength];
            Fixed32(rs[0]).CopyTo(signature, 0);
            Fixed32(rs[1]).CopyTo(signature, 32);
            return signature;
        }

        public bool Verify(byte[] publicKey, ReadOnlySpan<byte> data, ReadOnlySpan<byte> signature)
        {
            if (signature.Length != SignatureLength || DecodePoint(publicKey) is not { } q) return false;
            var signer = new ECDsaSigner();
            signer.Init(false, new ECPublicKeyParameters(q, Domain));
            // VerifySignature refuses r or s outside [1, n-1]
            return signer.VerifySignature(SHA256.HashData(data), new BigInteger(1, signature[..32].ToArray()),
                new BigInteger(1, signature[32..].ToArray()));
        }

        public byte[] Agree(byte[] privateKey, byte[] peerPublic)
        {
            if (DecodePoint(peerPublic) is not { } q) throw new CryptographicException("not a P-256 public key");
            var agreement = new ECDHBasicAgreement();
            agreement.Init(new ECPrivateKeyParameters(Scalar(privateKey), Domain));
            return Fixed32(agreement.CalculateAgreement(new ECPublicKeyParameters(q, Domain)));
        }
    }
}
