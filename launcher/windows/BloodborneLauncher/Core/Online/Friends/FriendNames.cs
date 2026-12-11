using System.IO;
using System.Text.Json;
using System.Text.Json.Nodes;

namespace BloodborneLauncher.Core.Online.Friends;

/// <summary>
/// What this launcher remembers about its friends' names between starts (online-friend-names.json in the launcher's config
/// dir; no file: memory only). Per friend key id: the name of the last status that carried one with that status's time
/// (an offline friend's row shows it: the note of the request / accept only holds the name of that day), and the own name
/// the note this player sent that friend carries (<see cref="FriendsService"/> sends a new note where it differs). A
/// friend that leaves the list leaves the file. Used on the friends service's thread only.
/// </summary>
public sealed class FriendNames
{
    private sealed record Entry(string Seen, long SeenT, string Sent);

    private readonly string? _file;
    private Dictionary<string, Entry>? _all;

    public FriendNames(string? file) => _file = file;

    /// <summary>The name of the friend's last status with a name and its time (Unix ms, the friend's clock), or null.</summary>
    public (string Name, long T)? Seen(string keyId) =>
        All().TryGetValue(keyId, out var e) && e.Seen.Length > 0 ? (e.Seen, e.SeenT) : null;

    public void SetSeen(string keyId, string name, long t)
    {
        var e = All().GetValueOrDefault(keyId) ?? new Entry("", 0, "");
        if (e.Seen == name && e.SeenT == t) return;
        All()[keyId] = e with { Seen = name, SeenT = t };
        Save();
    }

    /// <summary>The own name in the note this friend holds, as far as this launcher knows ("" unknown).</summary>
    public string Sent(string keyId) => All().TryGetValue(keyId, out var e) ? e.Sent : "";

    public void SetSent(IEnumerable<string> keyIds, string name)
    {
        var changed = false;
        foreach (var keyId in keyIds)
        {
            var e = All().GetValueOrDefault(keyId) ?? new Entry("", 0, "");
            if (e.Sent == name) continue;
            All()[keyId] = e with { Sent = name };
            changed = true;
        }
        if (changed) Save();
    }

    /// <summary>Only these friends stay (the list as the server gave it).</summary>
    public void Keep(ICollection<string> keyIds)
    {
        var gone = All().Keys.Where(k => !keyIds.Contains(k)).ToList();
        if (gone.Count == 0) return;
        foreach (var k in gone) All().Remove(k);
        Save();
    }

    public void Forget(string keyId)
    {
        if (All().Remove(keyId)) Save();
    }

    private Dictionary<string, Entry> All()
    {
        if (_all != null) return _all;
        _all = new Dictionary<string, Entry>(StringComparer.Ordinal);
        try
        {
            if (_file == null || !File.Exists(_file) || new FileInfo(_file).Length > 256 * 1024) return _all;
            using var doc = JsonDocument.Parse(File.ReadAllBytes(_file));
            if (doc.RootElement.ValueKind != JsonValueKind.Object) return _all;
            foreach (var p in doc.RootElement.EnumerateObject())
            {
                if (_all.Count >= FriendLimits.MaxFriends) break;
                if (FriendCrypto.KeyIdOf(p.Name) == null || p.Value.ValueKind != JsonValueKind.Array || p.Value.GetArrayLength() != 3) continue;
                if (StrictJson.ElementStr(p.Value[0]) is not { } seen || !p.Value[1].TryGetInt64(out var t) || StrictJson.ElementStr(p.Value[2]) is not { } sent) continue;
                _all[p.Name] = new Entry(seen.Length > 0 ? NameRules.Clean(seen) : "", Math.Max(0, t), sent.Length > 0 ? NameRules.Clean(sent) : "");
            }
        }
        catch (Exception) { }  // a damaged file reads as nothing remembered, never a throw
        return _all;
    }

    private void Save()
    {
        if (_file == null) return;
        var o = new JsonObject();
        foreach (var (keyId, e) in All()) o[keyId] = new JsonArray(e.Seen, e.SeenT, e.Sent);
        try
        {
            Directory.CreateDirectory(Path.GetDirectoryName(_file)!);
            File.WriteAllText(_file + ".tmp", o.ToJsonString());
            File.Move(_file + ".tmp", _file, true);
        }
        catch (Exception e) when (e is IOException or UnauthorizedAccessException) { }
    }
}
