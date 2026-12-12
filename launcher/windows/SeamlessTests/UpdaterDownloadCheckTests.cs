using BloodborneLauncher.Core;

/// <summary>The launcher update's download check: size always, SHA-256 when GitHub gives a "sha256:" digest.</summary>
internal static class UpdaterDownloadCheckTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Updater download check: " + what);
    }

    internal static void Run()
    {
        const string hash = "AB12CD34EF56AB12CD34EF56AB12CD34EF56AB12CD34EF56AB12CD34EF56AB12";
        Check(Updater.CheckDownload(100, "sha256:" + hash, 100, hash) == null, "match");
        Check(Updater.CheckDownload(100, "sha256:" + hash, 99, hash) != null, "size mismatch");
        Check(Updater.CheckDownload(100, "sha256:" + hash, 100, new string('0', 64)) != null, "digest mismatch");
        Check(Updater.CheckDownload(100, null, 100, null) == null, "digest absent: size decides (ok)");
        Check(Updater.CheckDownload(100, null, 99, null) != null, "digest absent: size decides (bad)");
        Check(Updater.CheckDownload(100, "sha256:" + hash.ToLowerInvariant(), 100, hash) == null, "digest in other case");
        Check(Updater.CheckDownload(100, "md5:abcd", 100, null) == null, "non-sha256 digest is treated as absent");
        Check(Updater.CheckDownload(100, "garbage", 100, "x") == null, "malformed digest is treated as absent");
        Console.WriteLine("PASS: updater download check (size and SHA-256)");
    }
}
