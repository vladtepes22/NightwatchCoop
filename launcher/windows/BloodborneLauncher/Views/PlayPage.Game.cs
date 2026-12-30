using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Threading;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views;

/// <summary>The Play page's top and its saves: the Play button with Solo / Host / Join beside it, the notices
/// (a game folder problem, the map being made, an engine update, the Discord), the game folder, and in the
/// Saves tab the saves folder and the single-player backups. The co-op tabs are in PlayPage.cs.</summary>
public sealed partial class PlayPage
{
    private InfoBar _problem = null!, _map = null!;
    private System.Windows.Controls.ProgressBar _mapProgress = null!;
    private Button _mapRetry = null!;
    private SettingRow _engineCard = null!;
    private TextBlock _backupHint = null!, _gameHint = null!, _userHint = null!;
    private Button _restoreButton = null!;
    private SymbolIcon _gameIcon = null!;
    private Button _play = null!, _resetUser = null!;
    private TextBlock _playStatus = null!;
    private readonly DispatcherTimer _clock = new() { Interval = TimeSpan.FromSeconds(1) };

    /// <summary>The Play button and the party mode beside it, in a glass pane, then the notices and the game folder.</summary>
    private Segmented BuildTop()
    {
        var summary = new Border
        {
            Margin = new Thickness(0, 14, 0, 0),
            Padding = new Thickness(18, 16, 18, 16),
            CornerRadius = new CornerRadius(16),
            BorderThickness = new Thickness(1),
        };
        summary.SetResourceReference(Border.BackgroundProperty, "GlassPaneBrush");
        summary.SetResourceReference(Border.BorderBrushProperty, "GlassPaneStrokeBrush");
        var stack = new StackPanel();
        _play = new Button
        {
            Appearance = ControlAppearance.Primary,
            Content = PlayLabel(),
            Icon = Icon(SymbolRegular.Play24),
            Padding = new Thickness(40, 13, 40, 13),
            FontSize = 17,
            FontWeight = FontWeights.SemiBold,
        };
        ShowPlayLabel(ModeVerb());
        _play.Click += async (_, _) => await MainWindow.Instance!.PlayOrStopAsync();
        // Solo, Host or Join: the party mode (party_mode), which also decides what the tabs below show.
        var mode = new Segmented(new[] { new Choice(L.T("Solo"), ""), new Choice(L.T("Host"), "host"), new Choice(L.T("Join"), "join") })
        {
            Width = 330,
            Margin = new Thickness(16, 0, 16, 0),
            VerticalAlignment = VerticalAlignment.Center,
        };
        mode.Select(S.Str("party_mode") switch { "host" => 1, "join" => 2, _ => 0 }, notify: false);
        mode.Changed += index =>
        {
            S.Set("party_mode", index switch { 1 => "host", 2 => "join", _ => "" });
            Ws.SaveSoon();
            ModeChanged();
        };
        // The picker in the middle of the pane: equal side columns keep it centred, the left one never narrower
        // than the Play button.
        var top = new Grid();
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star), MinWidth = 190 });
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        top.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        _play.HorizontalAlignment = HorizontalAlignment.Left;
        Grid.SetColumn(mode, 1);
        top.Children.Add(_play);
        top.Children.Add(mode);
        stack.Children.Add(top);
        _playStatus = Text("", "Muted");
        _playStatus.Margin = new Thickness(2, 10, 0, 0);
        stack.Children.Add(_playStatus);
        summary.Child = stack;
        Body.Children.Add(summary);

        _problem = new InfoBar
        {
            IsClosable = false,
            IsOpen = false,
            Margin = new Thickness(0, 12, 0, 0),
            // What is wrong and what to do, step by step.
            Content = SmallButton(L.T("Open the setup guide"), SymbolRegular.Lightbulb24, (_, _) => SetupGuide.Open()),
        };
        Body.Children.Add(_problem);

        // The in-game map, made once from this game (MapPrep): what it is doing, and that the
        // game can be played meanwhile.
        _mapProgress = new System.Windows.Controls.ProgressBar { Minimum = 0, Maximum = 100, Height = 4, Margin = new Thickness(0, 8, 0, 4), MinWidth = 320 };
        _mapRetry = SmallButton(L.T("Try again"), SymbolRegular.ArrowClockwise24, (_, _) => MapPrep.Start(S));
        var mapContent = new StackPanel();
        mapContent.Children.Add(_mapProgress);
        mapContent.Children.Add(_mapRetry);
        _map = new InfoBar { IsClosable = false, IsOpen = false, Margin = new Thickness(0, 12, 0, 0), Content = mapContent };
        Body.Children.Add(_map);
        MapPrep.Changed += ShowMap;
        OnRetire(() => MapPrep.Changed -= ShowMap);

        // A package from before this launcher's engine (it updated itself, the engine did not).
        _engineCard = Card(SymbolRegular.ArrowDownload24, L.T("Engine update available"),
            L.T("This package has an older engine than this launcher: the crash fixes since then are missing. ") +
            L.T("Updating downloads the latest package and keeps your settings, saves and mods."),
            SmallButton(L.T("Update engine"), SymbolRegular.ArrowDownload24, async (_, _) => await MainWindow.Instance!.UpdateEngineAsync(),
                ControlAppearance.Primary), out _);
        Body.Children.Add(Notice(_engineCard));

        // The community: help, news and people to play with. Hidden for good with the X
        // (Settings keeps the link).
        if (!S.Bool("discord_hidden"))
        {
            SettingRow? discord = null;
            discord = Card(SymbolRegular.PeopleCommunity24, L.T("Join the Discord"),
                L.T("Help, news, co-op partners and beta feedback"), Row(
                    SmallButton(L.T("Join"), SymbolRegular.Open24, (_, _) => OpenDiscord(), ControlAppearance.Primary),
                    IconButton(SymbolRegular.Dismiss24, L.T("Hide"), (_, _) =>
                    {
                        S.Set("discord_hidden", true);
                        Ws.SaveSoon();
                        Body.Children.Remove(discord!.Parent as UIElement);
                    })), out _);
            Body.Children.Add(Notice(discord));
        }

        // The game folder, and below it in the same card the setup guide and Steam (Bloodborne.exe as a
        // non-Steam game, Core/SteamShortcut.cs), kept apart from the folder's own buttons.
        Group(L.T("Game"));
        var gameCard = Card(SymbolRegular.Folder24, L.T("Game folder"), "", Row(
            SmallButton(L.T("Browse"), SymbolRegular.FolderOpen24, (_, _) => ChooseGame()),
            IconButton(SymbolRegular.Open24, L.T("Open in Explorer"), (_, _) => Paths.OpenFolder(GameEnvironment.GameDir(S)))),
            out _gameHint);
        _gameIcon = gameCard.Icon;
        gameCard.ShowIcon = true;
        Add(gameCard);
        Add(Card(SymbolRegular.Lightbulb24, L.T("Setup and Steam"), "", Row(
            SmallButton(L.T("Setup guide"), SymbolRegular.Lightbulb24, (_, _) => SetupGuide.Open()),
            Tip(SmallButton(L.T("Add to Steam"), SymbolRegular.Games24, (_, _) => AddToSteam()),
                L.T("Nightwatch Co-op as a non-Steam game in your Steam library: Steam Input, the overlay and Big Picture work with it"))),
            out _));

        _clock.Tick += (_, _) => UpdateRunning();
        Ws.PortChanged += RefreshGame;
        Ws.GameStateChanged += RefreshBackups;
        OnRetire(() => { Ws.PortChanged -= RefreshGame; Ws.GameStateChanged -= RefreshBackups; });
        return mode;
    }

    /// <summary>The player profile, the saves folder and the single-player save backups, at the top of the Saves tab.</summary>
    private void BuildSaves()
    {
        BuildProfile();
        _resetUser = IconButton(SymbolRegular.ArrowUndo24, L.T("Back to the default folder"), (_, _) =>
        {
            S.Set("user_dir", "");
            Ws.SaveSoon();
            RefreshGame();
        });
        // Browse: the player picks saves (never found for them), then imports them or plays from that folder.
        var browse = SmallButton(L.T("Browse"), SymbolRegular.FolderOpen24, (_, _) => ChooseSaves());
        browse.ToolTip = L.T("From shadPS4, another Bloodborne port, or a PS4 save exported decrypted (Apollo Save Tool, Save Wizard). You choose single player, multiplayer or both; saves that are replaced are backed up first.");
        Add(Card(SymbolRegular.Save24, L.T("Saves folder"), "", Row(
            browse,
            IconButton(SymbolRegular.Open24, L.T("Open in Explorer"), (_, _) => Paths.OpenFolder(GameEnvironment.SavesRoot(S))),
            _resetUser), out _userHint));

        // Save backups: made before each start when the saves changed (Workspace.StartGame).
        _restoreButton = SmallButton(L.T("Restore…"), SymbolRegular.History24, (_, _) => ShowBackupMenu());
        var backupToggle = new ToggleSwitch { IsChecked = S.Bool("save_backups"), VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(8, 0, 0, 0) };
        backupToggle.Click += (_, _) =>
        {
            S.Set("save_backups", backupToggle.IsChecked == true);
            Ws.SaveSoon();
            RefreshBackups();
        };
        Add(Card(SymbolRegular.ArrowSync24, L.T("Save backups"),
            L.F($"Before every start and every {SaveBackups.PlayEvery.TotalMinutes:0} minutes while playing, when your saves changed. The newest {SaveBackups.Keep} and {SaveBackups.PlayKeep} from play are kept"), Row(
            _restoreButton,
            IconButton(SymbolRegular.Open24, L.T("Open the backups folder"), (_, _) =>
            {
                Directory.CreateDirectory(SaveBackups.Folder(S));
                Paths.OpenFolder(SaveBackups.Folder(S));
            }),
            backupToggle), out _backupHint));
    }

    /// <summary>A notice row in its own pane, shown and hidden with the row.</summary>
    private static Border Notice(SettingRow row)
    {
        var pane = Pane(row);
        pane.Margin = new Thickness(0, 12, 0, 0);
        pane.SetBinding(VisibilityProperty, new System.Windows.Data.Binding(nameof(Visibility)) { Source = row });
        return pane;
    }

    /// <summary>The game folder's last check (null until the first one is done).</summary>
    private GameStatus? _status;
    private int _refreshes, _backupReads;

    /// <summary>Shows what is known at once, then checks the game folder (eboot.bin, param.sfo, an
    /// update folder beside it) on a worker thread: on a slow or sleeping disk that took seconds,
    /// with the whole launcher frozen.</summary>
    private void RefreshGame()
    {
        var gameDir = GameEnvironment.GameDir(S);
        SetHint(_gameHint, string.IsNullOrEmpty(gameDir) ? L.T("Not chosen") : gameDir);
        var custom = S.Str("user_dir").Length > 0;
        var root = GameEnvironment.SavesRoot(S);
        SetHint(_userHint, custom ? root : L.F($"Default: {root}"));
        _resetUser.IsEnabled = custom;
        RefreshProfile();
        RefreshBackups();
        _engineCard.Visibility = Updater.EngineOutdated ? Visibility.Visible : Visibility.Collapsed;
        UpdateRunning();
        _ = CheckGameAsync(gameDir);
    }

    private async Task CheckGameAsync(string gameDir)
    {
        var refresh = ++_refreshes;
        GameStatus status;
        try
        {
            status = await Task.Run(() => GameCheck.Inspect(gameDir));
        }
        catch (Exception e)
        {
            status = new GameStatus(Health.Warning, L.T("The game folder could not be read: ") + e.Message, "", "");
        }
        if (refresh != _refreshes) return; // a newer check is on its way
        ShowGame(status);
    }

    private void ShowGame(GameStatus status)
    {
        _status = status;
        _gameIcon.Symbol = status.Health == Health.Good ? SymbolRegular.CheckmarkCircle24 : SymbolRegular.Warning24;
        _gameIcon.SetResourceReference(ForegroundProperty, status.Health switch
        {
            Health.Good => "GoodTextBrush",
            Health.Warning => "WarningTextBrush",
            _ => "DangerTextBrush",
        });
        _gameIcon.ToolTip = status.Summary;

        _problem.IsOpen = status.Health != Health.Good;
        _problem.Severity = status.Health == Health.Bad ? InfoBarSeverity.Error : InfoBarSeverity.Warning;
        _problem.Title = status.Health == Health.Bad ? L.T("The game folder needs attention") : L.T("Check the game");
        _problem.Message = status.Summary;

        UpdateRunning();
        if (status.Health != Health.Bad) MapPrep.Start(S);
        ShowMap();
    }

    private bool _mapWasPreparing, _mapSawRunning;

    /// <summary>The map's card: shown while the maps are made, when that failed, and once when they
    /// became ready in this launcher session.</summary>
    private void ShowMap()
    {
        _mapProgress.Visibility = MapPrep.State == MapPrep.Phase.Preparing ? Visibility.Visible : Visibility.Collapsed;
        _mapRetry.Visibility = MapPrep.State == MapPrep.Phase.Failed ? Visibility.Visible : Visibility.Collapsed;
        switch (MapPrep.State)
        {
            case MapPrep.Phase.Preparing:
                _mapWasPreparing = true;
                _map.Severity = InfoBarSeverity.Informational;
                _map.Title = L.F($"Making the map: {MapPrep.Percent}%");
                _map.Message = MapPrep.Step + "\n" + (Ws.Game.Running
                    ? L.T("The game is running: the map turns on in it by itself when this is done, no restart needed.")
                    : L.T("Once, from your game files, a few minutes. You can play meanwhile: the map turns on in the game by itself when it is ready, no restart needed."));
                _mapProgress.Value = MapPrep.Percent;
                _map.IsOpen = true;
                break;
            case MapPrep.Phase.Failed:
                _map.Severity = InfoBarSeverity.Warning;
                _map.Title = L.T("The map could not be made");
                _map.Message = MapPrep.Error + "\n" + L.T("The game plays as usual without it.");
                _map.IsOpen = true;
                break;
            case MapPrep.Phase.Ready when _mapWasPreparing:
                _map.Severity = InfoBarSeverity.Success;
                _map.Title = L.T("Map ready");
                _map.Message = Ws.Game.Running
                    ? L.T("It is on in the running game now (no restart): hold Options / Start or press M. Change the button under Controls.")
                    : L.T("In the game, hold Options / Start or press M. Change the button under Controls.");
                _map.IsOpen = true;
                break;
            default:
                _map.IsOpen = false;
                break;
        }
    }

    /// <summary>The Play button's word for the mode picked beside it: Play, Host or Join.</summary>
    /// <summary>The button's text: all its words stacked in one cell, only one shown, so the button keeps the
    /// width of the longest word in this language and does not change size between Play, Host, Join and Stop.</summary>
    private static Grid PlayLabel()
    {
        var cell = new Grid();
        foreach (var word in new[] { L.T("Play"), L.T("Host"), L.T("Join"), L.T("Stop") })
            cell.Children.Add(new TextBlock { Text = word, HorizontalAlignment = HorizontalAlignment.Center, Visibility = Visibility.Hidden });
        return cell;
    }

    private void ShowPlayLabel(string word)
    {
        foreach (TextBlock label in ((Grid)_play.Content).Children)
            label.Visibility = label.Text == word ? Visibility.Visible : Visibility.Hidden;
    }

    private static string ModeVerb() => S.Str("party_mode") switch { "host" => L.T("Host"), "join" => L.T("Join"), _ => L.T("Play") };

    public void UpdateRunning()
    {
        var game = Ws.Game;
        if (game.Running != _mapSawRunning)
        {
            _mapSawRunning = game.Running;
            ShowMap();  // its text says whether the game is running
        }
        ShowPlayLabel(game.Running ? L.T("Stop") : ModeVerb());
        _play.Icon = Icon(game.Running ? SymbolRegular.Stop24 : SymbolRegular.Play24);
        _play.Appearance = game.Running ? ControlAppearance.Danger : ControlAppearance.Primary;

        if (game.Running)
        {
            var up = DateTime.Now - game.StartedAt;
            _playStatus.Text = L.F($"Running for {(int)up.TotalMinutes}:{up.Seconds:00}  ·  output on the Game output page");
            _clock.Start();
        }
        else
        {
            _clock.Stop();
            // The last check's answer (RefreshGame checks the folder again off the UI thread).
            _playStatus.Text = _status?.Health == Health.Bad
                ? L.T("Choose the game folder first")
                : Ws.Session is { Length.TotalSeconds: > 10 } last
                    ? L.T("Last session: ") + last.Summary
                    : L.T("Settings are saved as you change them");
        }
    }

    private void OpenDiscord()
    {
        try { System.Diagnostics.Process.Start(new System.Diagnostics.ProcessStartInfo(LauncherSettings.Discord) { UseShellExecute = true }); }
        catch (Exception e) { Ws.Log(L.T("Could not open the Discord link: ") + e.Message, LogLevel.Warn); }
    }

    private void ChooseGame()
    {
        var path = PickFolder(L.T("Game folder (the one with eboot.bin)"), GameEnvironment.GameDir(S));
        if (path == null) return;
        S.Set("game_dir", path);
        if (!Paths.IsPortDir(Paths.PortDir))
            Ws.ResolvePort(); // the port may sit beside the new game folder
        Ws.SaveSoon();
        Ws.Log(L.T("Game folder: ") + path, LogLevel.Step);
        RefreshGame();
    }

    private void AddToSteam()
    {
        var exe = Path.Combine(Paths.PortDir, "Bloodborne.exe");
        if (!File.Exists(exe))
        {
            Prompt.Tell(L.T("Add to Steam"), L.T("Bloodborne.exe is missing from the Nightwatch Co-op folder: reinstall the package."));
            return;
        }
        if (SteamShortcut.SteamDir() is null)
        {
            Prompt.Tell(L.T("Add to Steam"), L.T("Steam is not installed for this Windows user."));
            return;
        }
        while (SteamShortcut.SteamRunning())
        {
            if (Prompt.Choose(L.T("Close Steam first"),
                    L.T("Steam rewrites its list of non-Steam games when it closes, so it has to be closed while Nightwatch Co-op is added. ") +
                    L.T("Exit Steam (Steam › Exit, or right-click its tray icon › Exit), then press Try again."),
                    L.T("Cancel"), L.T("Try again")) <= 0)
                return;
        }
        try
        {
            SteamShortcut.Add(exe);
            Ws.Log(L.T("Added Nightwatch Co-op to Steam as a non-Steam game"), LogLevel.Good);
            Prompt.Tell(L.T("Added to Steam"),
                L.T("Nightwatch Co-op is in your Steam library after Steam starts again. It starts the game with this launcher's settings; ") +
                L.T("Steam shows it as running until the game ends."));
        }
        catch (Exception e)
        {
            Prompt.Tell(L.T("Add to Steam"), e.Message);
        }
    }

    // ---------------------------------------------------------------- save backups

    /// <summary>The backups line. Listing them adds up every backup's size, so it is done on a
    /// worker thread (it ran at each game start and stop, right when the launcher is busiest).</summary>
    private async void RefreshBackups()
    {
        var read = ++_backupReads;
        var folder = SaveBackups.Folder(S);
        List<SaveBackups.Backup> list;
        try { list = await Task.Run(() => SaveBackups.ListIn(folder)); }
        catch { list = new(); }
        if (read != _backupReads) return;
        _restoreButton.IsEnabled = list.Count > 0;
        SetHint(_backupHint, !S.Bool("save_backups") ? L.T("Off: no backups are made")
            : list.Count == 0 ? L.T("None yet: the first is made when you next press Play")
            : L.F($"{list.Count} backups  ·  newest {list[0].When:d MMM, HH:mm}"));
    }

    private void ShowBackupMenu()
    {
        var menu = new ContextMenu { PlacementTarget = _restoreButton, Placement = PlacementMode.Bottom };
        foreach (var backup in SaveBackups.List(S))
        {
            var item = new System.Windows.Controls.MenuItem
            {
                Header = L.F($"{backup.When:d MMM yyyy, HH:mm}  ·  {backup.Bytes / 1048576.0:0.0} MB") +
                         (backup.MadeBeforeRestore ? L.T("  ·  before a restore") : backup.MadeDuringPlay ? L.T("  ·  while playing") : ""),
            };
            var chosen = backup;
            item.Click += (_, _) => RestoreBackup(chosen);
            menu.Items.Add(item);
        }
        menu.IsOpen = true;
    }

    private void RestoreBackup(SaveBackups.Backup backup)
    {
        if (Ws.Game.Running)
        {
            Prompt.Tell(L.T("Restore saves"), L.T("Close the game first: it has the saves open."));
            return;
        }
        if (!Prompt.Confirm(L.T("Restore saves"),
                L.F($"Your saves go back to {backup.When:d MMM yyyy, HH:mm}. ") +
                L.T("What is there now is backed up first, so you can undo this from the same list."), L.T("Restore")))
            return;
        try
        {
            SaveBackups.Restore(S, backup);
            Ws.Log(L.F($"Saves restored from {backup.When:d MMM yyyy, HH:mm}."), LogLevel.Good);
        }
        catch (Exception e)
        {
            Ws.Log(L.T("Could not restore the saves: ") + e.Message, LogLevel.Bad);
            Prompt.Tell(L.T("Restore saves"), L.T("Could not restore: ") + e.Message);
        }
        RefreshGame();
    }

    /// <summary>Play from `path`: the game keeps its saves there from now on.</summary>
    private void UseSavesFolder(string path)
    {
        S.Set("user_dir", path);
        Ws.SaveSoon();
        RefreshGame();
    }
}
