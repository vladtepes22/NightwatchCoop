using System.IO;
using System.Windows.Threading;

namespace BloodborneLauncher.Core
{
    public enum LogLevel { Info, Step, Good, Warn, Bad }

    /// <summary>
    /// The launcher's shared state: settings, bbport.ini, the game process and its output, and the
    /// activity log. Every edit calls SaveSoon, so nothing waits for the window to close and an
    /// in-game change to bbport.ini is only overwritten by a change made here.
    /// </summary>
    public sealed class Workspace
    {
        public static Workspace Current { get; } = new();

        public const int MaxOutputLines = 5000;

        public LauncherSettings Settings { get; } = new();
        public IniFile Ini { get; } = new();
        public GameRunner Game { get; } = new();
        public TrophyTracker Trophies { get; } = new();

        /// <summary>A trophy was unlocked (or the saves folder, and so the list, changed).</summary>
        public event Action? TrophiesChanged;

        private DispatcherTimer? _trophyTimer;
        private DispatcherTimer? _outputTimer;
        private readonly System.Collections.Concurrent.ConcurrentQueue<string> _pendingOutput = new();

        /// <summary>The game's output so far (this run), oldest first.</summary>
        public List<string> OutputLines { get; } = new();

        public event Action<string, LogLevel>? Logged;
        public event Action? Saved;
        public event Action? GameStateChanged;
        /// <summary>New output lines, in batches (on the UI thread).</summary>
        public event Action<IReadOnlyList<string>>? GameOutput;
        public event Action? OutputCleared;
        /// <summary>The port folder changed: pages that show paths or files reload.</summary>
        public event Action? PortChanged;
        /// <summary>bbport.ini holds values someone else wrote (the game's menu): pages showing it are built again.</summary>
        public event Action? IniChanged;

        private DispatcherTimer? _saveTimer;
        private DispatcherTimer? _playBackupTimer;
        private bool _iniWarned;

        /// <summary>The session being played, then the last one played (null before the first).</summary>
        public SessionStats? Session { get; private set; }
        /// <summary>The game ended by itself with an error (not stopped from here): exit code and session.</summary>
        public event Action<int, SessionStats>? GameCrashed;
        private bool _stopping;

        public void Initialise()
        {
            // A refused write (a settings file that could not be read) shows once in the activity log.
            SettingsFile.Warned -= OnSettingsWarned;
            SettingsFile.Warned += OnSettingsWarned;
            Settings.Load();
            if (SeamlessSettings.MoveDiscoveryPort(Settings))
            {
                Log(L.F($"The party port was {PartyDiscovery.Port}, which is used to find parties on your network: it is {NetworkRoute.DefaultPort} now."), LogLevel.Warn);
                SaveSoon();
            }
            ResolvePort();
            MoveWorldSaves();

            // Trophies: what the saves folder already holds is read silently; new unlocks after
            // this are announced. trophies.log and last_run.log are checked every two seconds, so
            // games started without the launcher (Play Bloodborne.exe, Steam) are announced too.
            Trophies.SetUserDir(GameEnvironment.UserDir(Settings));
            _trophyTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
            _trophyTimer.Tick += (_, _) =>
            {
                var userDir = GameEnvironment.UserDir(Settings);
                if (!string.Equals(Trophies.LogPath, System.IO.Path.Combine(userDir, TrophyTracker.LogName), StringComparison.OrdinalIgnoreCase))
                {
                    Trophies.SetUserDir(userDir);
                    TrophiesChanged?.Invoke();
                }
                Announce(Trophies.Poll(readRunLog: !Game.Running));
                if ((Paths.IsPortDir(Paths.PortDir) || Environment.GetEnvironmentVariable("BB_CONFIG") is { Length: > 0 }) && Ini.Reload())
                    IniChanged?.Invoke();
            };
            _trophyTimer.Start();

            _playBackupTimer = new DispatcherTimer { Interval = SaveBackups.PlayEvery };
            _playBackupTimer.Tick += (_, _) => BackUpDuringPlay();
            _playBackupTimer.Start();

            // Output arrives on the reader threads, often thousands of lines at once (the engine's
            // statistics when it exits): it is queued and handed on in batches, ten times a second.
            Game.Output += line => _pendingOutput.Enqueue(line);
            _outputTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
            _outputTimer.Tick += (_, _) => FlushOutput();
            _outputTimer.Start();
            Game.Exited += code => Dispatch(() =>
            {
                Log(code == 0 ? L.T("The game exited normally.") : L.F($"The game exited with code {code}."),
                    code == 0 ? LogLevel.Good : LogLevel.Warn);
                _pendingOutput.Enqueue(L.F($"— the game exited (code {code}) —"));
                FlushOutput();
                if (_hdrBefore.Count > 0 && WindowsHdr.Restore(_hdrBefore) is > 0 and var restored)
                    Log(restored == 1 ? L.T("Windows HDR was switched off during the game; turned it back on.")
                                      : L.F($"Windows HDR was switched off on {restored} displays during the game; turned it back on."), LogLevel.Info);
                _hdrBefore = new();
                SecureSaves();
                var stopped = _stopping;
                _stopping = false;
                if (Session is { } session)
                {
                    session.Finish();
                    if (session.Length > TimeSpan.FromSeconds(10))
                    {
                        SessionStats.AddPlaytime(Settings, PlayerProfiles.Current(Settings), session.Length);
                        SaveSoon();
                        Log(L.T("Session: ") + session.Summary, LogLevel.Info);
                    }
                    if (code != 0 && !stopped)
                        GameCrashed?.Invoke(code, session);
                }
                GameStateChanged?.Invoke();
            });
        }

        /// <summary>The engine folder: the package this launcher is in, else the setting, else one
        /// beside the game folder.</summary>
        public void ResolvePort()
        {
            var chosen = Settings.Str("port_dir");
            var game = Paths.Expand(Settings.Str("game_dir"));
            // The Bloodborne PC package this launcher ships in always wins: it has everything.
            if (Paths.DetectPortDir() is { } own)
                Paths.PortDir = own;
            else if (Paths.IsPortDir(chosen))
                Paths.PortDir = chosen;
            else if ((Paths.PortBesideGame(game) ?? Paths.PortNearGame(game) ?? Paths.DetectPortDir()) is { } found)
            {
                // Remembered, so moving the game folder later does not lose it.
                Paths.PortDir = found;
                Settings.Set("port_dir", found);
            }
            else
                Paths.PortDir = chosen;

            if (Settings.Str("game_dir").Length == 0 && Paths.IsPortDir(Paths.PortDir))
            {
                var guess = Path.Combine(Directory.GetParent(Paths.PortDir)?.FullName ?? Paths.PortDir, "CUSA03173");
                Settings.Set("game_dir", guess);
            }

            Ini.Load();
            // settings_rev 8 (user, 10 Dec 2026): the Host tab's party types became "Online" and "Local", once per player.
            var moved = Ini.MigrateRev() < HostTypes.Rev &&
                HostTypes.MigrateSettings(Settings, Ini.Get("party_vpn", "auto"), GameRunner.SessionLog);
            // The old route's keys go once, whatever the rev (0.3.4 betas wrote them after rev 8).
            if (HostTypes.DropOldRoute(Settings)) moved = true;
            if (File.Exists(Paths.IniPath) && HostTypes.DropOldRouteIni(Ini.Get, (k, v) => Ini.Set(k, v))) moved = true;
            // settings_rev 8 too (user, 10 Dec 2026): an Online party is always listed, so Local's "Show my party" moves from
            // party_discovery to the settings once. Keyed on the missing key, not the rev: installs that ran rev 8 before this
            // step get it as well.
            if (File.Exists(Paths.IniPath) && CoopHostMode.MigrateLanListed(Settings, Ini.Get("party_discovery", "1"))) moved = true;
            if (moved) SaveSoon();
            // The DLSS model moved from the launcher's settings to bbport.ini (dlss_preset), where the
            // in-game menu changes it live: an older launcher's choice is carried over once.
            if (Paths.IsPortDir(Paths.PortDir) && Settings.Str("dlss_preset") is { Length: > 0 } dlss && dlss != "k")
            {
                Ini.Set("dlss_preset", dlss);
                Settings.Set("dlss_preset", "k");
                SaveSoon();
            }
            // NVIDIA dropped the CNN presets E and F: the game runs a saved one as auto, so the file says so too.
            if (Paths.IsPortDir(Paths.PortDir) && Environment.GetEnvironmentVariable("BB_DLSS_PRESET_RULES") != "0" &&
                Ini.Raw("dlss_preset")?.ToLowerInvariant() is "e" or "f")
            {
                Ini.Set("dlss_preset", "auto");
                SaveSoon();
            }
            // The game's co-op switches moved to bbport.ini too (SeamlessSettings.GameSwitches).
            if (Paths.IsPortDir(Paths.PortDir) && SeamlessSettings.MoveToIni(Settings, Ini))
                SaveSoon();
            _iniWarned = false;
            PortChanged?.Invoke();
        }

        // ---------------------------------------------------------------- updates

        /// <summary>The latest release when it is newer than this build.</summary>
        public Updater.Release? Update { get; private set; }
        public Updater.Release? Latest { get; private set; }
        public DateTime? CheckedAt { get; private set; }
        public event Action? UpdateStateChanged;

        private bool _serverLineRefused;

        public async Task CheckForUpdatesAsync(bool quiet)
        {
            try
            {
                var beta = Updater.BetaChannel(Settings);
                Latest = await Updater.LatestAsync(beta);
                CheckedAt = DateTime.Now;
                // The online server a release names (optional, only inside the project's domain): used from the next
                // start. Anything else is refused and said once per run; the address in use stays.
                if (Updater.OnlineServerFrom(Latest?.Notes, out var refused) is { } online)
                {
                    if (online != Settings.Str(Online.OnlineService.ServerSettingKey))
                    {
                        Settings.Set(Online.OnlineService.ServerSettingKey, online);
                        SaveSoon();
                        Log(L.F($"Online features: the server address changed to {online} (from the release notes); it is used from the next start."));
                    }
                }
                else if (refused && !_serverLineRefused)
                {
                    _serverLineRefused = true;
                    Log(L.F($"Online features: the release notes name a server outside {Online.OnlineOptions.ProjectDomain}; it was ignored."), LogLevel.Warn);
                }
                // On stable with a beta installed, the latest stable release is offered even when it is
                // older: that is the way back.
                Update = Latest != null && (Latest.IsNewerThan(Updater.Current, Updater.CurrentBeta) ||
                                            !beta && Updater.CurrentBeta > 0 && Latest.Beta == 0)
                    ? Latest
                    : null;
                if (Update != null)
                    Log(L.F($"Launcher update available: {Update.Tag} (you have {Updater.CurrentLabel})."), LogLevel.Good);
                else if (!quiet)
                    Log(Latest == null ? L.T("No launcher release is published yet.") : L.F($"The launcher is up to date ({Updater.CurrentLabel})."), LogLevel.Good);
            }
            catch (Exception e)
            {
                if (!quiet) Log(L.T("Could not check for updates: ") + e.GetBaseException().Message, LogLevel.Warn);
            }
            UpdateStateChanged?.Invoke();
        }

        /// <summary>Trophies the loaded save had already earned: one line in the log, and a notification
        /// only for a platinum they complete.</summary>
        private void AnnounceFromSave(List<int> ids)
        {
            if (ids.Count == 0) return;
            var names = ids.Where(id => id != TrophyTracker.PlatinumId && TrophyTracker.ById.ContainsKey(id))
                .Select(id => TrophyTracker.ById[id].Name).ToList();
            if (names.Count > 0) Log(L.F($"Trophies already earned in this save: {string.Join(", ", names)}"), LogLevel.Good);
            Announce(ids.Where(id => id == TrophyTracker.PlatinumId).ToList());
            TrophiesChanged?.Invoke();
        }

        private void Announce(List<int> ids)
        {
            if (ids.Count == 0) return;
            foreach (var id in ids)
            {
                if (!TrophyTracker.ById.TryGetValue(id, out var trophy)) continue;
                Log(L.F($"Trophy unlocked: {trophy.Name} ({Trophy.GradeName(trophy.Grade)})"), LogLevel.Good);
                if (Settings.Bool("trophy_notifications"))
                    Views.TrophyToast.Announce(trophy);
            }
            TrophiesChanged?.Invoke();
        }

        public void SaveSoon()
        {
            if (_saveTimer == null)
            {
                _saveTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
                _saveTimer.Tick += (_, _) =>
                {
                    _saveTimer.Stop();
                    SaveNow();
                };
            }
            _saveTimer.Stop();
            _saveTimer.Start();
        }

        /// <summary>The in-game settings menu speaks the launcher's language (Choices.MenuLanguage).</summary>
        public void SyncMenuLanguage() => Ini.Set("menu_language", Choices.MenuLanguage(Settings.Str("ui_language")));

        public void SaveNow()
        {
            _saveTimer?.Stop();
            try
            {
                Settings.Save();
                if (Paths.IsPortDir(Paths.PortDir) || Environment.GetEnvironmentVariable("BB_CONFIG") is { Length: > 0 })
                    Ini.Save();
                else if (!_iniWarned)
                {
                    _iniWarned = true;
                    Log("bbport.ini not written: the engine folder is not set (More › Engine › Launch).", LogLevel.Warn);
                }
                Saved?.Invoke();
            }
            catch (Exception e)
            {
                Log(L.T("Could not save settings: ") + e.Message, LogLevel.Bad);
            }
        }

        /// <summary>Windows' HDR state per display when the game started (restored after it exits).</summary>
        private List<WindowsHdr.Display> _hdrBefore = new();

        /// <summary>A safety copy of every profile's saves outside the saves folder (SaveGuard), on a
        /// worker thread: at each start and when the game exits, whatever Save backups says.</summary>
        public void SecureSaves()
        {
            var root = GameEnvironment.SavesRoot(Settings);
            System.Threading.Tasks.Task.Run(() =>
            {
                if (SaveGuard.Secure(root) > 0)
                    Log(L.F($"Saves: safety copy made in {SaveGuard.VaultDir}."), LogLevel.Info);
            });
        }

        /// <summary>Copies the randomized worlds' saves of earlier launchers (profile\randomizer\CODE CHECK) to worlds\ on a
        /// worker thread, when no game runs (WorldSaves.MigrateAll: copy, check, then use; the old folders stay as backups).
        /// A game start waits for a copy in progress and copies the world it plays first (<see cref="MoveActiveWorldSaves"/>).</summary>
        private void MoveWorldSaves()
        {
            List<string> profiles;
            try
            {
                profiles = PlayerProfiles.All(Settings).Select(p => PlayerProfiles.Folder(Settings, p)).ToList();
                if (!profiles.Any(p => WorldSaves.LegacyFolders(p).Count > 0)) return;
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { return; }
            System.Threading.Tasks.Task.Run(() =>
            {
                var games = ProcessTree.GamesIn(Paths.EngineDir);
                var running = games.Length > 0;
                foreach (var game in games) game.Dispose();
                if (running) return;
                foreach (var moved in WorldSaves.MigrateAll(profiles))
                    LogMoved(moved);
            });
        }

        private void LogMoved(WorldSaves.Moved moved)
        {
            if (moved.To != null && !string.Equals(moved.From, moved.To, StringComparison.OrdinalIgnoreCase))
                Log(L.F($"Saves: a randomized world's saves were copied to {moved.To} (the old folder {moved.From} stays as a backup)."), LogLevel.Info);
            else if (moved.Error != null)
                Log(L.F($"Saves: a randomized world's saves could not be copied ({moved.Error}); the game keeps using {moved.From}."), LogLevel.Warn);
        }

        /// <summary>The world this start plays: its old save folder copied to worlds\ first, when it has one.</summary>
        private void MoveActiveWorldSaves()
        {
            try
            {
                if (Randomizer.Active(Settings) is not { } world) return;
                var profile = PlayerProfiles.Folder(Settings, PlayerProfiles.Current(Settings));
                if (WorldSaves.Find(profile, world.Code, world.Hash) != null || !Directory.Exists(WorldSaves.LegacyFolder(profile, world))) return;
                LogMoved(WorldSaves.MigrateWorld(profile, world));
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { }
        }

        public string? StartGame()
        {
            SyncMenuLanguage();
            SaveNow();
            OutputLines.Clear();
            OutputCleared?.Invoke();
            MoveActiveWorldSaves();
            SecureSaves();
            if (Settings.Bool("save_backups"))
            {
                // Copied on a worker thread: the game takes ~20 s to reach its first save, and a
                // large save folder held the launcher (Play looked stuck) while it was copied here.
                var settings = Settings;
                System.Threading.Tasks.Task.Run(() =>
                {
                    try
                    {
                        if (SaveBackups.Create(settings) != null)
                            Log(L.F($"Saves backed up before playing (the newest {SaveBackups.Keep} are kept)."), LogLevel.Step);
                    }
                    catch (Exception e)
                    {
                        Log(L.T("Could not back up the saves: ") + e.Message, LogLevel.Warn);
                    }
                });
            }
            var safeMode = Settings.Bool("safe_mode_next");
            Session = new SessionStats();
            _hdrBefore = WindowsHdr.Displays();
            var error = Game.Start(Settings);
            if (error != null)
            {
                Log(error, LogLevel.Bad);
                return error;
            }
            Log(GameRunner.Custom(Settings) ? L.T("Started the game with the custom command.") : L.T("Started Bloodborne."), LogLevel.Step);
            if (Settings.Bool("section_stats"))
            {
                // Timing every render stage costs frame rate: one game only.
                Settings.Set("section_stats", false);
                SaveSoon();
            }
            if (safeMode)
            {
                // One run only: the next start uses the settings as chosen again.
                Settings.Set("safe_mode_next", false);
                SaveSoon();
                Log(L.T("Safe mode for this run: experimental engine options and mods are off."), LogLevel.Step);
            }
            GameStateChanged?.Invoke();
            return null;
        }

        private void BackUpDuringPlay()
        {
            if (!Game.Running || !Settings.Bool("save_backups")) return;
            var settings = Settings;
            System.Threading.Tasks.Task.Run(() =>
            {
                try
                {
                    if (SaveBackups.CreateDuringPlay(settings) != null)
                        Log(L.F($"Saves backed up while playing (the newest {SaveBackups.PlayKeep} of these are kept)."), LogLevel.Step);
                }
                catch (Exception e)
                {
                    Log(L.T("Could not back up the saves: ") + e.Message, LogLevel.Warn);
                }
            });
        }

        public async Task StopGameAsync()
        {
            Log(L.T("Stopping the game…"), LogLevel.Step);
            _stopping = true;
            await Game.StopAsync();
            GameStateChanged?.Invoke();
        }

        public void ClearOutput()
        {
            OutputLines.Clear();
            OutputCleared?.Invoke();
        }

        private void OnSettingsWarned(string message) => Log(message, LogLevel.Warn);

        public void Log(string message, LogLevel level = LogLevel.Info)
        {
            Keep(message);
            Dispatch(() => Logged?.Invoke(message, level));
        }

        private static readonly object s_keep = new();
        private static bool s_keepStarted;

        /// <summary>The activity log on disk too (logs\launcher_activity.log beside the session log, started anew with each
        /// launcher start, at most 1 MB): what the launcher decided about a join or an invite is otherwise gone with its window.</summary>
        private static void Keep(string message)
        {
            try
            {
                var file = Path.Combine(Path.GetDirectoryName(GameRunner.SessionLog)!, "launcher_activity.log");
                lock (s_keep)
                {
                    Directory.CreateDirectory(Path.GetDirectoryName(file)!);
                    if (!s_keepStarted) { File.WriteAllText(file, ""); s_keepStarted = true; }
                    if (new FileInfo(file).Length < 1024 * 1024) File.AppendAllText(file, $"{DateTime.Now:HH:mm:ss} {message}\n");
                }
            }
            catch (Exception e) when (e is IOException or UnauthorizedAccessException or ArgumentException) { }
        }

        private void FlushOutput()
        {
            if (_pendingOutput.IsEmpty) return;
            var batch = new List<string>();
            while (_pendingOutput.TryDequeue(out var line)) batch.Add(line);
            foreach (var line in batch)
            {
                Announce(Trophies.Observe(line));
                AnnounceFromSave(Trophies.ObserveSave(line));
                Session?.Observe(line);
            }
            OutputLines.AddRange(batch);
            if (OutputLines.Count > MaxOutputLines)
                OutputLines.RemoveRange(0, OutputLines.Count - MaxOutputLines);
            GameOutput?.Invoke(batch);
        }

        internal static void Dispatch(Action action)
        {
            var dispatcher = System.Windows.Application.Current?.Dispatcher;
            if (dispatcher == null || dispatcher.CheckAccess())
                action();
            else
                dispatcher.BeginInvoke(action);
        }
    }
}
