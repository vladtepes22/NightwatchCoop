using System.IO;
using System.Text;
using System.Text.Json;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online.Friends;

namespace BloodborneLauncher.Core.Online.Lobby;

/// <summary>The lobby's transport over the running <see cref="OnlineService"/> (friends.md G): GET /v1/lobby through its
/// client, and the lobby frames of its presence socket (shared with the friends; opened here too once the identity is
/// registered, PROTOCOL 2.3). <see cref="Ready"/> after every "ready" and "resync"; <see cref="FrameReceived"/> for lobby_ok,
/// ask, ask_msg, ask_reply, ask_end and error frames whose ref is a lobby frame. Frames are never logged.</summary>
public sealed class OnlineLobbyTransport : ILobbyTransport, IDisposable
{
    public const int ListAnswerMax = 1 << 20;

    private static readonly HashSet<string> LobbyTypes = new(StringComparer.Ordinal) { "lobby_ok", "ask", "ask_msg", "ask_reply", "ask_end" };
    private static readonly HashSet<string> LobbyRefs = new(StringComparer.Ordinal) { "lobby_set", "lobby_clear", "ask", "ask_msg", "ask_reply", "ask_end" };

    private readonly OnlineService _service;
    private readonly IFriendsLink _link;
    private readonly CancellationTokenSource _stop = new();
    private volatile bool _connected;
    private bool _started;

    public OnlineLobbyTransport(OnlineService service) : this(service, new OnlineFriendsLink(service)) { }

    internal OnlineLobbyTransport(OnlineService service, IFriendsLink link)
    {
        _service = service;
        _link = link;
        _link.Ready += OnReady;
        _link.Frame += OnFrame;
        _link.Down += OnDown;
    }

    public bool Connected => _connected;
    public event Action? Ready;
    public event Action<string>? FrameReceived;

    /// <summary>Opens the presence socket once the identity is registered (idempotent).</summary>
    public void Start()
    {
        if (_started) return;
        _started = true;
        var token = _stop.Token;
        _ = Task.Run(async () =>
        {
            try
            {
                if (await _link.ReadyAsync(token).ConfigureAwait(false) != null && !token.IsCancellationRequested) _link.OpenPresence();
            }
            catch (OperationCanceledException) { }
            catch (Exception e) { OnlineFaults.Note("lobby start", e); }
        });
    }

    public void Dispose()
    {
        _stop.Cancel();
        _link.Ready -= OnReady;
        _link.Frame -= OnFrame;
        _link.Down -= OnDown;
        _link.ClosePresence();
        _connected = false;
    }

    private void OnReady(int sockets)
    {
        _connected = true;
        Ready?.Invoke();
    }

    private void OnDown() => _connected = false;

    private void OnFrame(ServerFrame frame)
    {
        if (frame.Type == "resync")
        {
            Ready?.Invoke();
            return;
        }
        if (LobbyTypes.Contains(frame.Type) || (frame.Type == "error" && frame.Str("ref") is { } r && LobbyRefs.Contains(r)))
            FrameReceived?.Invoke(Text(frame.Json));
    }

    /// <summary>A checked object as JSON text again (its fields in their order, values as received).</summary>
    internal static string Text(StrictJson json)
    {
        using var stream = new MemoryStream();
        using (var writer = new Utf8JsonWriter(stream))
        {
            writer.WriteStartObject();
            foreach (var name in json.Names)
            {
                writer.WritePropertyName(name);
                json.Raw(name)!.Value.WriteTo(writer);
            }
            writer.WriteEndObject();
        }
        return Encoding.UTF8.GetString(stream.ToArray());
    }

    public async Task<string?> FetchListAsync(CancellationToken cancel)
    {
        if (_service.Client is not { } client) return null;
        var answer = await client.GetAsync("/v1/lobby", cancel, ListAnswerMax).ConfigureAwait(false);
        return answer.Ok ? Text(answer.Body!) : null;
    }

    public async Task<bool> SendAsync(string frame, CancellationToken cancel)
    {
        JsonObject? o;
        try { o = JsonNode.Parse(frame) as JsonObject; }
        catch (Exception) { return false; }
        if (o == null) return false;
        try { return await _link.SendAsync(o).ConfigureAwait(false); }
        catch (ArgumentException) { return false; }
    }
}
