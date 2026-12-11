namespace BloodborneLauncher.Core;

/// <summary>The host kicked this player (engine party_link.cpp: the kick bans the name, the resume token and the public
/// address until the host hosts again): the game's status reads role "guest", state "error", detail "kicked by the host",
/// whether the kick came in the session or a later join of any kind (a friend's, the lobby's, a pasted code, a plain
/// address) hit the ban. Told once per game run; <see cref="Reset"/> when the game stops.</summary>
public sealed class KickWatch
{
    public const string Detail = "kicked by the host";
    private bool _told;

    public static bool Kicked(SeamlessSession.Status? s) =>
        s is { role: "guest", state: "error" } && (s.detail ?? "").StartsWith(Detail, StringComparison.Ordinal);

    /// <summary>True the first time this run's status shows the kick.</summary>
    public bool Observe(SeamlessSession.Status? s)
    {
        if (_told || !Kicked(s)) return false;
        _told = true;
        return true;
    }

    public void Reset() => _told = false;
}
