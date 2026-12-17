using System.Buffers.Binary;
using System.IO;
using System.IO.Pipes;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

namespace BloodborneLauncher.Core
{
    /// <summary>
    /// The Discord status while the game runs ("Playing Nightwatcher" on the player's profile), on the project's own Discord
    /// app, through the Discord desktop app's local connection (the named pipe discord-ipc-0..9: frames of a little-endian
    /// opcode and length, then JSON; 0 = handshake, 1 = command). Nothing leaves the PC but what the Discord app sends; no
    /// Discord running: looked for again every 20 s.
    ///
    /// What it shows comes from the game's status line (<see cref="LiveGame"/>: area, boss, level, deaths, NG cycle) and the
    /// party status file (role, members, the party's size limit, the chalice of the dungeon). The look is built every 2 s
    /// and sent when it changed, at most every 15 s (Discord's rate); the play timer starts with the game.
    /// Settings: discord_status_on, discord_show_place, discord_show_stats, discord_show_party (all on by default).
    /// </summary>
    public static class DiscordPresence
    {
        /// <summary>The Nightwatcher app (discord.com/developers). Discord shows its name in bold and its icon as the
        /// picture: no art assets are used.</summary>
        public const string AppId = "1563170906518458479";

        /// <summary>The app's name as Discord shows it (the preview only; Discord takes it from the app).</summary>
        public const string AppName = "Nightwatcher";

        /// <summary>What the status shows; the launcher's preview draws the same. PartySize / PartyMax: 0 = no party line.</summary>
        public sealed record Look(string Details, string State, int PartySize, int PartyMax, string PartyId);

        /// <summary>The party as the status needs it: role "host" / "guest", members connected (self included), the size
        /// limit (0 unknown), the chalice goods id of the dungeon this player is in (0 none / unknown).</summary>
        public sealed record PartyInfo(string Role, int Connected, int Max, uint Chalice, string Id);

        public sealed record Options(bool Place, bool Stats, bool Party);

        public static Options OptionsOf(LauncherSettings s) =>
            new(s.Bool("discord_show_place"), s.Bool("discord_show_stats"), s.Bool("discord_show_party"));

        /// <summary>No status line for this long after a world was seen (a loading screen): the last place stays.</summary>
        public static readonly TimeSpan LoadingGrace = TimeSpan.FromSeconds(45);

        /// <summary>The lines for a game state. game null: no character in a world (title, loading).</summary>
        public static Look Build(Options o, LiveGameInfo? game, PartyInfo? party)
        {
            var details = game == null ? "In the menus" : o.Place ? Place(game, party?.Chalice ?? 0) : "On the hunt";
            var state = o.Stats && game != null ? Stats(game) : "";
            var showParty = o.Party && party != null && party.Max >= 2 && party.Connected >= 1;
            if (state.Length == 0 && showParty) state = party!.Role == "host" ? "Hosting a party" : "In a party";
            return showParty
                ? new Look(details, state, Math.Min(party!.Connected, party.Max), party.Max, party.Id)
                : new Look(details, state, 0, 0, "");
        }

        private static string Place(LiveGameInfo game, uint chalice)
        {
            if (game.BossName.Length > 0) return $"Fighting {game.BossName}";
            var area = game.Map >> 24;
            if (area == 29)
                return AreaNames.ChaliceName(chalice) is { Length: > 0 } name ? $"Delving the {name}" : "Delving a Chalice Dungeon";
            if (area == 21 && ((game.Map >> 16) & 0xff) == 0) return "In the Hunter's Dream";
            return AreaNames.Name(game.Map & 0xffff0000) is { Length: > 0 } where ? $"Exploring {where}" : "On the hunt";
        }

        private static string Stats(LiveGameInfo game)
        {
            var parts = new List<string> { $"Level {game.Level}" };
            if (game.Ng > 0) parts.Add($"NG+{game.Ng}");
            if (game.Deaths >= 0) parts.Add(game.Deaths == 1 ? "1 death" : $"{game.Deaths:N0} deaths");
            return string.Join(" \u00b7 ", parts);
        }

        /// <summary>The party from the game's party status; null when not in a party.</summary>
        public static PartyInfo? PartyOf(SeamlessSession.Status? s)
        {
            if (s == null || s.role is not ("host" or "guest")) return null;
            if (s.state is not ("hosting" or "waiting_for_world" or "ringing_bell" or "joined" or "travelling")) return null;
            var connected = s.members.Count(m => m.connected);
            var chalice = s.members.FirstOrDefault(m => m.local)?.chalice ?? 0;
            // One id for the whole party (Discord groups its members): from the names, never the names themselves.
            var names = string.Join("\n", s.members.Select(m => m.name).Order(StringComparer.Ordinal));
            var id = Convert.ToHexString(SHA256.HashData(Encoding.UTF8.GetBytes("nw-party\n" + names)))[..24].ToLowerInvariant();
            return new PartyInfo(s.role, Math.Max(1, connected), s.max, chalice, id);
        }

        /// <summary>The look for the settings preview (an example game while none runs); null when the status is off.</summary>
        public static Look? PreviewOf(LauncherSettings s)
        {
            if (!s.Bool("discord_status_on")) return null;
            var running = Workspace.Current.Game.Running;
            var party = running ? PartyOf(SeamlessSession.Read(s)) : new PartyInfo("host", 2, 4, 0, "preview");
            return Build(OptionsOf(s), running ? LiveGame.Current : LiveGame.Example, party);
        }

        private static string Cut(string text, int max) => text.Length > max ? text[..max] : text;

        internal static JsonObject ToActivity(Look look, DateTime startedUtc)
        {
            var activity = new JsonObject
            {
                ["timestamps"] = new JsonObject { ["start"] = new DateTimeOffset(startedUtc).ToUnixTimeSeconds() },
            };
            // Discord wants each line 2 to 128 characters long, or leaves it out.
            if (look.Details.Length >= 2) activity["details"] = Cut(look.Details, 128);
            if (look.State.Length >= 2) activity["state"] = Cut(look.State, 128);
            if (look.PartyMax >= 2)
                activity["party"] = new JsonObject { ["id"] = look.PartyId, ["size"] = new JsonArray(look.PartySize, look.PartyMax) };
            return activity;
        }

        // ---- the connection ----

        private static readonly object Gate = new();
        private static LauncherSettings? _settings;
        private static DateTime? _startedUtc;  // the game runs (since); null: it does not
        private static CancellationTokenSource? _loop;

        /// <summary>The game started or stopped, or the settings changed.</summary>
        public static void Update(LauncherSettings s, bool gameRunning)
        {
            lock (Gate)
            {
                _settings = s;
                if (!gameRunning) _startedUtc = null;
                else _startedUtc ??= DateTime.UtcNow;
                if (_loop == null && gameRunning && s.Bool("discord_status_on"))
                {
                    _loop = new CancellationTokenSource();
                    var token = _loop.Token;
                    _ = Task.Run(() => Loop(token));
                }
            }
        }

        /// <summary>Clears the status (the launcher is closing).</summary>
        public static void Stop()
        {
            lock (Gate)
            {
                _loop?.Cancel();
                _loop = null;
            }
        }

        /// <summary>What to show now; null: nothing (off, or no game).</summary>
        private static (Look Look, DateTime Started)? Wanted()
        {
            LauncherSettings? s;
            DateTime? started;
            lock (Gate)
            {
                s = _settings;
                started = _startedUtc;
            }
            if (s == null || started == null || !s.Bool("discord_status_on")) return null;
            var game = LiveGame.Current;
            var party = PartyOf(SeamlessSession.Read(s));
            return (Build(OptionsOf(s), game, party), started.Value);
        }

        private static async Task Loop(CancellationToken token)
        {
            NamedPipeClientStream? pipe = null;
            Look? sent = null, held = null;
            var sentAt = DateTime.MinValue;
            var nextTry = DateTime.MinValue;
            try
            {
                while (!token.IsCancellationRequested)
                {
                    var wanted = Wanted();
                    if (wanted == null)
                    {
                        // Off or the game stopped: clear the status and let Discord go until the next game.
                        lock (Gate)
                        {
                            if (Wanted() == null)
                            {
                                _loop = null;
                                return;
                            }
                        }
                        continue;
                    }
                    var (look, started) = wanted.Value;
                    // A loading screen between areas: keep the last place a while instead of "In the menus".
                    if (LiveGame.Current == null && held != null && DateTime.UtcNow - LiveGame.WorldSeenUtc < LoadingGrace) look = held;
                    else if (LiveGame.Current != null) held = look;
                    try
                    {
                        if (pipe == null && DateTime.UtcNow >= nextTry)
                        {
                            pipe = Connect();
                            sent = null;
                            if (pipe == null) nextTry = DateTime.UtcNow.AddSeconds(20);
                        }
                        if (pipe != null && look != sent && (sent == null || DateTime.UtcNow - sentAt >= TimeSpan.FromSeconds(15)))
                        {
                            Send(pipe, 1, Command(ToActivity(look, started)));
                            Receive(pipe);  // the answer, so the pipe never fills up
                            sent = look;
                            sentAt = DateTime.UtcNow;
                        }
                    }
                    catch (Exception)
                    {
                        // Discord closed or restarted: connect again later and send the status again.
                        pipe?.Dispose();
                        pipe = null;
                        nextTry = DateTime.UtcNow.AddSeconds(5);
                    }
                    try { await Task.Delay(2_000, token); } catch (TaskCanceledException) { return; }
                }
            }
            finally
            {
                if (pipe != null)
                {
                    try
                    {
                        Send(pipe, 1, Command(null));
                        Receive(pipe);
                    }
                    catch (Exception) { }
                    pipe.Dispose();
                }
            }
        }

        private static NamedPipeClientStream? Connect()
        {
            for (var i = 0; i < 10; ++i)
            {
                var pipe = new NamedPipeClientStream(".", $"discord-ipc-{i}", PipeDirection.InOut, PipeOptions.None);
                try
                {
                    pipe.Connect(300);
                    Send(pipe, 0, new JsonObject { ["v"] = 1, ["client_id"] = AppId });
                    Receive(pipe);  // READY
                    return pipe;
                }
                catch (Exception)
                {
                    pipe.Dispose();
                }
            }
            return null;
        }

        private static JsonObject Command(JsonObject? activity) => new()
        {
            ["cmd"] = "SET_ACTIVITY",
            ["args"] = new JsonObject { ["pid"] = Environment.ProcessId, ["activity"] = activity },
            ["nonce"] = Guid.NewGuid().ToString(),
        };

        private static void Send(Stream pipe, int opcode, JsonObject body)
        {
            var json = Encoding.UTF8.GetBytes(body.ToJsonString());
            var frame = new byte[8 + json.Length];
            BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(0, 4), opcode);
            BinaryPrimitives.WriteInt32LittleEndian(frame.AsSpan(4, 4), json.Length);
            json.CopyTo(frame, 8);
            pipe.Write(frame);
            pipe.Flush();
        }

        private static void Receive(Stream pipe)
        {
            var header = new byte[8];
            pipe.ReadExactly(header);
            var length = BinaryPrimitives.ReadInt32LittleEndian(header.AsSpan(4, 4));
            if (length < 0 || length > 1 << 20) throw new IOException("bad Discord frame");
            var body = new byte[length];
            pipe.ReadExactly(body);
        }
    }
}
