using System.Buffers.Binary;
using System.IO;
using System.IO.Pipes;
using System.Text;
using System.Text.Json.Nodes;
using BloodborneLauncher.Core.Online;

namespace BloodborneLauncher.Core
{
    /// <summary>
    /// The Discord status while the game runs ("Playing Nightwatch" on the player's profile), on the project's own Discord
    /// app, through the Discord desktop app's local connection (the named pipe discord-ipc-0..9: frames of a little-endian
    /// opcode and length, then JSON; 0 = handshake, 1 = command). Nothing leaves the PC but what the Discord app sends; no
    /// Discord running: looked for again every 20 s.
    ///
    /// One line ("Hunting in Cathedral Ward", "Fighting Vicar Amelia") from the game's status line (<see cref="LiveGame"/>: area,
    /// the boss whose health bar is up) and, in a Chalice Dungeon, the chalice from the party status file. Built every 2 s,
    /// sent when it changed, at most every 15 s (Discord's rate); the play timer starts with the game.
    /// Settings: discord_status_on, discord_show_place (both on by default).
    /// </summary>
    public static class DiscordPresence
    {
        /// <summary>The Nightwatch app. Discord shows its name in bold and its icon as the picture: no art assets are used.</summary>
        public const string AppId = "1563170906518458479";

        /// <summary>The app's name as Discord shows it (the preview only; Discord takes it from the app).</summary>
        public const string AppName = "Nightwatch";

        /// <summary>What the status shows (one line); the launcher's preview draws the same.</summary>
        public sealed record Look(string Details);

        /// <summary>No status line for this long after a world was seen (a loading screen): the last place stays.</summary>
        public static readonly TimeSpan LoadingGrace = TimeSpan.FromSeconds(45);

        /// <summary>The line for a game state: "Fighting {boss}" while a boss's health bar is up, else "Resting in the Hunter's
        /// Dream" or "Hunting in {area}".
        /// game null: no character in a world (title, loading). chalice: the goods id of the Chalice Dungeon the player is in
        /// (0 none / unknown). place false: where the player is stays hidden.</summary>
        public static Look Build(bool place, LiveGameInfo? game, uint chalice = 0)
        {
            if (game == null) return new Look("In the menus");
            if (!place) return new Look("Hunting");
            if (game.BossName.Length > 0) return new Look($"Fighting {game.BossName}");
            if (game.Map >> 24 == 21 && ((game.Map >> 16) & 0xff) == 0) return new Look("Resting in the Hunter's Dream");
            var area = game.Map >> 24 == 29 ? AreaNames.Name(AreaNames.ChaliceArea(chalice)) : AreaNames.Name(game.Map & 0xffff0000);
            return new Look(area.Length > 0 ? $"Hunting in {area}" : "Hunting");
        }

        /// <summary>The chalice of the dungeon this player is in, from the game's party status (only a party has one); 0 none.</summary>
        public static uint ChaliceOf(SeamlessSession.Status? s) => s?.members.FirstOrDefault(m => m.local)?.chalice ?? 0;

        /// <summary>The look for the settings preview (an example game while none runs); null when the status is off.</summary>
        public static Look? PreviewOf(LauncherSettings s)
        {
            if (!s.Bool("discord_status_on")) return null;
            var running = Workspace.Current.Game.Running;
            return Build(s.Bool("discord_show_place"), running ? LiveGame.Current : LiveGame.Example,
                running ? ChaliceOf(SeamlessSession.Read(s)) : 0);
        }

        private static string Cut(string text, int max) => text.Length > max ? text[..max] : text;

        internal static JsonObject ToActivity(Look look, DateTime startedUtc)
        {
            var activity = new JsonObject
            {
                ["timestamps"] = new JsonObject { ["start"] = new DateTimeOffset(startedUtc).ToUnixTimeSeconds() },
            };
            // Discord wants a line 2 to 128 characters long, or leaves it out.
            if (look.Details.Length >= 2) activity["details"] = Cut(look.Details, 128);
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
            return (Build(s.Bool("discord_show_place"), LiveGame.Current, ChaliceOf(SeamlessSession.Read(s))), started.Value);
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
