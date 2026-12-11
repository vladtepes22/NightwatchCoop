namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>The host's counters for asks and the password gate (friends-security.md 4 G), pure and clocked by the caller:
/// <list type="bullet">
/// <item>code asks: 10 an hour per guest identity, 60 an hour for the host (the per-address cap, 20 an hour, is the Worker's:
/// a host never sees a guest's address);</item>
/// <item>invade requests (each answer gives the host's address to a stranger): 3 per 10 minutes per asking identity, 40
/// an hour for the host, counted on top of the ask caps above (an invade request is an ask);</item>
/// <item>wrong passwords: 5 per guest identity per 15 minutes; 30 per party per hour, after which the gate closes for 15
/// minutes and <see cref="Closed"/> tells the host.</item>
/// </list>
/// The answer itself is checked in fixed time and answered after a fixed second (<see cref="LobbyHost"/>).</summary>
public sealed class LobbyGate
{
    public const int AsksPerGuest = 10, AsksPerHost = 60;
    public const int InvadesPerGuest = 3, InvadesPerHost = 40;
    public const int WrongPerGuest = 5, WrongPerParty = 30;
    public const long Hour = 3_600_000, GuestWindow = 15 * 60_000, CloseFor = 15 * 60_000, InvadeWindow = 10 * 60_000;
    public const int AnswerDelayMs = 1000;
    private const int MaxGuests = 4096;

    private readonly Dictionary<string, Queue<long>> _guestAsks = new(StringComparer.Ordinal);
    private readonly Queue<long> _hostAsks = new();
    private readonly Dictionary<string, Queue<long>> _guestWrong = new(StringComparer.Ordinal);
    private readonly Dictionary<string, Queue<long>> _guestInvades = new(StringComparer.Ordinal);
    private readonly Queue<long> _hostInvades = new();
    private readonly Queue<long> _partyWrong = new();

    public long ClosedUntil { get; private set; } = long.MinValue;
    public int TimesClosed { get; private set; }

    /// <summary>The gate just closed (30 wrong passwords in an hour).</summary>
    public event Action? Closed;

    public bool IsClosed(long now) => now < ClosedUntil;

    public enum AskVerdict { Ok, GuestLimit, HostLimit }

    /// <summary>Counts an ask when it is within the caps.</summary>
    public AskVerdict AdmitAsk(string guest, long now)
    {
        var mine = Window(_guestAsks, guest, now, Hour);
        Trim(_hostAsks, now, Hour);
        if (mine.Count >= AsksPerGuest) return AskVerdict.GuestLimit;
        if (_hostAsks.Count >= AsksPerHost) return AskVerdict.HostLimit;
        mine.Enqueue(now);
        _hostAsks.Enqueue(now);
        return AskVerdict.Ok;
    }

    /// <summary>Counts an invade answer when it is within the caps (after <see cref="AdmitAsk"/>); false: no answer now.</summary>
    public bool AdmitInvade(string guest, long now)
    {
        var mine = Window(_guestInvades, guest, now, InvadeWindow);
        Trim(_hostInvades, now, Hour);
        if (mine.Count >= InvadesPerGuest || _hostInvades.Count >= InvadesPerHost) return false;
        mine.Enqueue(now);
        _hostInvades.Enqueue(now);
        return true;
    }

    /// <summary>Wrong passwords this guest may still give now.</summary>
    public int TriesLeft(string guest, long now) => Math.Max(0, WrongPerGuest - Window(_guestWrong, guest, now, GuestWindow).Count);

    /// <summary>Seconds until this guest may try again (0 when it may now).</summary>
    public int GuestWaitSeconds(string guest, long now)
    {
        var wrong = Window(_guestWrong, guest, now, GuestWindow);
        if (wrong.Count < WrongPerGuest) return 0;
        var freeAt = wrong.ElementAt(wrong.Count - WrongPerGuest) + GuestWindow;
        return (int)Math.Ceiling((freeAt - now) / 1000.0);
    }

    public int ClosedWaitSeconds(long now) => IsClosed(now) ? (int)Math.Ceiling((ClosedUntil - now) / 1000.0) : 0;

    /// <summary>Records a wrong answer; returns the guest's tries left. The 30th wrong answer of the hour closes the gate.</summary>
    public int RecordWrong(string guest, long now)
    {
        var wrong = Window(_guestWrong, guest, now, GuestWindow);
        wrong.Enqueue(now);
        Trim(_partyWrong, now, Hour);
        _partyWrong.Enqueue(now);
        if (_partyWrong.Count >= WrongPerParty && !IsClosed(now))
        {
            ClosedUntil = now + CloseFor;
            TimesClosed++;
            _partyWrong.Clear();  // the hour starts again when the gate opens
            Closed?.Invoke();
        }
        return Math.Max(0, WrongPerGuest - wrong.Count);
    }

    private Queue<long> Window(Dictionary<string, Queue<long>> all, string key, long now, long span)
    {
        if (!all.TryGetValue(key, out var queue))
        {
            if (all.Count >= MaxGuests) Prune(all, now, span);
            queue = new Queue<long>();
            all[key] = queue;
        }
        Trim(queue, now, span);
        return queue;
    }

    private static void Trim(Queue<long> queue, long now, long span)
    {
        while (queue.Count > 0 && queue.Peek() <= now - span) queue.Dequeue();
    }

    private static void Prune(Dictionary<string, Queue<long>> all, long now, long span)
    {
        foreach (var key in all.Keys.ToList())
        {
            Trim(all[key], now, span);
            if (all[key].Count == 0) all.Remove(key);
        }
        // still full of live entries: the oldest guests go (a flood of identities cannot grow the host's memory)
        foreach (var key in all.OrderBy(p => p.Value.Count > 0 ? p.Value.Peek() : long.MinValue).Take(Math.Max(0, all.Count - MaxGuests + 1))
                     .Select(p => p.Key).ToList())
            all.Remove(key);
    }
}
