using System.IO;
using BloodborneLauncher.Core;

/// <summary>Clinic NW-9c4f91d: the game folder check names empty game files and map archives without their data
/// half (both make an endless loading screen), leaves a complete folder alone, and lets a non-empty file of the
/// update beside the game stand in for the game's.</summary>
internal static class DamagedFilesTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Damaged game files: " + what);
    }

    private static void Write(string path, string text)
    {
        Directory.CreateDirectory(Path.GetDirectoryName(path)!);
        File.WriteAllText(path, text);
    }

    public static void Run()
    {
        var tmp = Path.Combine(Path.GetTempPath(), "nw-damaged-" + Guid.NewGuid().ToString("N"));
        try
        {
            var game = Path.Combine(tmp, "CUSA03173");
            var map = Path.Combine(game, "dvdroot_ps4", "map");
            Write(Path.Combine(game, "eboot.bin"), "eboot");
            Write(Path.Combine(map, "m24", "m24_0000.tpfbhd"), "header");
            Write(Path.Combine(map, "m24", "m24_0000.tpfbdt"), "data");
            Write(Path.Combine(map, "m24", "m24_envmap.tpf.dcx"), "envmap");
            Write(Path.Combine(game, "dvdroot_ps4", "chr", "c0000.chrbnd.dcx"), "chr");
            Check(GameCheck.DamagedFiles(game).Total == 0, "a complete folder was named");
            Check(GameCheck.DamagedFilesText(game) == null, "a complete folder has a warning");

            Write(Path.Combine(map, "m24", "m24_envmap.tpf.dcx"), "");
            Write(Path.Combine(game, "dvdroot_ps4", "chr", "c0000.chrbnd.dcx"), "");
            File.Delete(Path.Combine(map, "m24", "m24_0000.tpfbdt"));
            Write(Path.Combine(map, "m32", "m32_0002.tpfbhd"), "header");
            Write(Path.Combine(map, "m32", "m32_0002.tpfbdt"), "");
            var (shown, total) = GameCheck.DamagedFiles(game);
            string Rel(params string[] parts) => Path.Combine(new[] { "dvdroot_ps4" }.Concat(parts).ToArray());
            Check(total == 4, $"{total} damaged files named, not 4: {string.Join(", ", shown)}");
            Check(shown.Contains(Rel("map", "m24", "m24_envmap.tpf.dcx")), "an empty map file was not named");
            Check(shown.Contains(Rel("chr", "c0000.chrbnd.dcx")), "an empty file outside the map folder was not named");
            Check(shown.Contains(Rel("map", "m24", "m24_0000.tpfbdt")), "a missing data half was not named");
            Check(shown.Contains(Rel("map", "m32", "m32_0002.tpfbdt")), "an empty data half was not named");
            var text = GameCheck.DamagedFilesText(game);
            Check(text != null && text.Contains("m24_envmap.tpf.dcx"), "the warning does not name the file");
            Check(GameCheck.DamagedFiles(game, max: 2) is { Shown.Count: 2, Total: 4 }, "the list is not cut at max");

            // the update beside the game holds the file: the engine lays it over the game
            var update = Path.Combine(tmp, "CUSA03173-UPDATE");
            Write(Path.Combine(update, "eboot.bin"), "1.09");
            Write(Path.Combine(update, "dvdroot_ps4", "chr", "c0000.chrbnd.dcx"), "1.09 chr");
            Check(GameCheck.DamagedFiles(game).Total == 3, "a file the update holds was named");
        }
        finally
        {
            Directory.Delete(tmp, recursive: true);
        }
    }
}
