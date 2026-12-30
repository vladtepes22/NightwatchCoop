using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using BloodborneLauncher.Core;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views;

/// <summary>The Saves tab's Player profile row: one button with the current profile's name. It opens a small list of the
/// profiles: a click picks one, each has a rename and a delete icon (not Main), and + adds a row whose name is typed in
/// place, as a new folder in Explorer. Enter or a click elsewhere keeps the name, Escape drops it.</summary>
public sealed partial class PlayPage
{
    private Button _profileButton = null!;
    private TextBlock _profileHint = null!;
    private int _profileReads;

    private Popup? _profiles;
    private StackPanel _profileRows = null!;
    private TextBlock _profileError = null!;
    /// <summary>The profile being renamed, or "" while a new one is named; null when no name is being typed.</summary>
    private string? _editing;
    private bool _committing;

    private void BuildProfile()
    {
        _profileButton = SmallButton(PlayerProfiles.Current(S), SymbolRegular.Person24, (_, _) => ShowProfiles());
        Add(Card(SymbolRegular.People24, L.T("Player profile"),
            L.T("Each profile has its own save files and trophies, so several people can play their own runs on this PC"),
            _profileButton, out _profileHint));
        Ws.TrophiesChanged += RefreshProfile;
        OnRetire(() => Ws.TrophiesChanged -= RefreshProfile);
    }

    /// <summary>The button and the profile line; whether saves exist is looked up on a worker thread.</summary>
    private async void RefreshProfile()
    {
        var read = ++_profileReads;
        var profile = PlayerProfiles.Current(S);
        _profileButton.Content = profile;
        var dir = GameEnvironment.UserDir(S);
        var saves = Path.Combine(dir, "savedata");
        var played = SessionStats.Playtime(S, profile);
        bool found;
        try { found = await Task.Run(() => Directory.Exists(saves) && Directory.EnumerateFileSystemEntries(saves).Any()); }
        catch { found = false; }
        if (read != _profileReads) return;
        SetHint(_profileHint, dir + (found ? L.T("  ·  saves found") : L.T("  ·  no saves yet; the game creates them here")) +
                              L.F($"  ·  {Ws.Trophies.Count} / {TrophyTracker.All.Length} trophies") +
                              (played.TotalMinutes >= 1 ? L.F($"  ·  {SessionStats.Duration(played)} played") : ""));
    }

    private void ShowProfiles()
    {
        _editing = null;
        _profileRows = new StackPanel();
        _profileError = Text("", "Muted");
        _profileError.TextWrapping = TextWrapping.Wrap;
        _profileError.Margin = new Thickness(8, 6, 8, 2);
        _profileError.Visibility = Visibility.Collapsed;
        _profileError.SetResourceReference(TextBlock.ForegroundProperty, "DangerTextBrush");
        var add = IconButton(SymbolRegular.Add24, L.T("New profile"), (_, _) => StartEdit(""));
        add.HorizontalAlignment = HorizontalAlignment.Left;
        add.Margin = new Thickness(2, 4, 0, 0);

        var stack = new StackPanel();
        stack.Children.Add(_profileRows);
        stack.Children.Add(_profileError);
        stack.Children.Add(add);
        var pane = new Border
        {
            MinWidth = 280,
            MaxWidth = 380,
            Padding = new Thickness(4),
            CornerRadius = new CornerRadius(8),
            BorderThickness = new Thickness(1),
            Child = stack,
        };
        pane.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
        pane.SetResourceReference(Border.BorderBrushProperty, "DialogStrokeBrush");
        // A popup is not in the window's tree: the text colour, font and launcher size are set here.
        pane.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        TextElement.SetFontFamily(pane, _profileButton.FontFamily);
        TextElement.SetFontSize(pane, _profileButton.FontSize);
        var scale = UiScale.Factor(S);
        if (scale != 1) pane.LayoutTransform = new ScaleTransform(scale, scale);
        pane.PreviewKeyDown += (_, e) =>
        {
            if (e.Key != Key.Escape) return;
            e.Handled = true;
            if (_editing != null) { _editing = null; FillProfiles(); }
            else _profiles!.IsOpen = false;
        };

        _profiles = new Popup
        {
            PlacementTarget = _profileButton,
            Placement = PlacementMode.Bottom,
            VerticalOffset = 4,
            StaysOpen = false,
            AllowsTransparency = true,
            PopupAnimation = PopupAnimation.Fade,
            Child = pane,
        };
        FillProfiles();
        _profiles.IsOpen = true;
    }

    private void FillProfiles()
    {
        _profileRows.Children.Clear();
        var current = PlayerProfiles.Current(S);
        foreach (var profile in PlayerProfiles.All(S))
            _profileRows.Children.Add(profile.Equals(_editing, StringComparison.OrdinalIgnoreCase)
                ? NameRow(profile)
                : ProfileRow(profile, profile.Equals(current, StringComparison.OrdinalIgnoreCase)));
        if (_editing == "") _profileRows.Children.Add(NameRow(""));
    }

    /// <summary>A profile: its name (a click picks it, a check marks the current one), then rename and remove.</summary>
    private Grid ProfileRow(string profile, bool current)
    {
        var row = new Grid { Margin = new Thickness(0, 1, 0, 1) };
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var check = Icon(SymbolRegular.Checkmark24);
        check.Visibility = current ? Visibility.Visible : Visibility.Hidden;
        check.Margin = new Thickness(0, 0, 10, 0);
        var label = new StackPanel { Orientation = Orientation.Horizontal };
        label.Children.Add(check);
        label.Children.Add(new TextBlock { Text = profile, VerticalAlignment = VerticalAlignment.Center, TextTrimming = TextTrimming.CharacterEllipsis });
        var pick = new Button
        {
            Content = label,
            Appearance = ControlAppearance.Transparent,
            HorizontalAlignment = HorizontalAlignment.Stretch,
            HorizontalContentAlignment = HorizontalAlignment.Left,
            Padding = new Thickness(10, 7, 10, 7),
        };
        pick.Click += (_, _) => PickProfile(profile);
        row.Children.Add(pick);

        if (!PlayerProfiles.IsMain(profile)) // Main is the saves folder itself: it keeps its name and its place
        {
            var rename = IconButton(SymbolRegular.Edit24, L.T("Rename"), (_, _) => StartEdit(profile));
            var remove = IconButton(SymbolRegular.Delete24, L.T("Delete"), (_, _) => DeleteProfile(profile));
            Grid.SetColumn(rename, 1);
            Grid.SetColumn(remove, 2);
            row.Children.Add(rename);
            row.Children.Add(remove);
        }
        return row;
    }

    /// <summary>The name being typed: a new profile's ("") or a rename of <paramref name="profile"/>.</summary>
    private TextBox NameRow(string profile)
    {
        var box = new TextBox
        {
            Text = profile,
            PlaceholderText = L.T("Name"),
            PlaceholderEnabled = true,
            MaxLength = 32,
            Margin = new Thickness(4, 2, 4, 2),
        };
        box.KeyDown += (_, e) =>
        {
            if (e.Key != Key.Enter) return;
            e.Handled = true;
            CommitEdit(profile, box.Text, keepOnError: true);
        };
        box.LostKeyboardFocus += (_, _) => CommitEdit(profile, box.Text, keepOnError: false);
        box.Loaded += (_, _) =>
        {
            box.Focus();
            Keyboard.Focus(box);
            box.SelectAll();
        };
        return box;
    }

    private void StartEdit(string profile)
    {
        if (GameHoldsProfiles()) return;
        _editing = profile;
        ShowProfileError("");
        FillProfiles();
    }

    /// <summary>Keeps the typed name. Enter with a name that can't be used says why and keeps the box; leaving the box
    /// with one drops it.</summary>
    private void CommitEdit(string editing, string text, bool keepOnError)
    {
        if (_committing || _editing != editing) return; // a box already kept or dropped
        _committing = true;
        try
        {
            var renaming = editing.Length > 0 ? editing : null;
            if (text.Trim().Length == 0 || text.Trim().Equals(renaming, StringComparison.Ordinal))
            {
                if (keepOnError && renaming == null) { ShowProfileError(L.T("Enter a name.")); return; }
                Drop();
                return;
            }
            var name = PlayerProfiles.Validate(S, text, out var error, renaming);
            if (name == null)
            {
                if (keepOnError) { ShowProfileError(error); return; }
                Drop();
                return;
            }
            if (renaming == null)
                PlayerProfiles.Add(S, name);
            else
            {
                try
                {
                    PlayerProfiles.Rename(S, renaming, name);
                }
                catch (Exception e)
                {
                    _editing = null;
                    ShowProfileError(L.T("Could not rename its folder: ") + e.Message);
                    FillProfiles();
                    return;
                }
                Ws.Trophies.SetUserDir(GameEnvironment.UserDir(S));
            }
            Ws.SaveSoon();
            Drop();
            RefreshProfile();
        }
        finally
        {
            _committing = false;
        }

        void Drop()
        {
            _editing = null;
            ShowProfileError("");
            if (_profiles?.IsOpen == true) FillProfiles();
        }
    }

    private void PickProfile(string name)
    {
        if (!name.Equals(PlayerProfiles.Current(S), StringComparison.OrdinalIgnoreCase))
        {
            if (GameHoldsProfiles()) return;
            S.Set("player_profile", PlayerProfiles.IsMain(name) ? "" : name);
            Directory.CreateDirectory(GameEnvironment.UserDir(S));
            Ws.Trophies.SetUserDir(GameEnvironment.UserDir(S));
            Ws.SaveSoon();
            Ws.Log(L.F($"Player profile: {name}."), LogLevel.Step);
            RefreshGame();
        }
        _profiles!.IsOpen = false;
    }

    private void DeleteProfile(string name)
    {
        if (GameHoldsProfiles()) return;
        _profiles!.IsOpen = false;
        if (!Prompt.Confirm(L.T("Delete profile"),
                L.T("Are you sure you want to delete this profile? All of its settings and saves will be permanently lost."),
                L.T("Delete")))
        {
            ShowProfiles();
            return;
        }
        string? failed = null;
        try
        {
            PlayerProfiles.Delete(S, name);
            Ws.Log(L.F($"Player profile deleted: {name}."), LogLevel.Step);
        }
        catch (Exception e)
        {
            failed = L.T("Could not delete the profile: ") + e.Message;
            Ws.Log(failed, LogLevel.Bad);
        }
        Ws.Trophies.SetUserDir(GameEnvironment.UserDir(S));
        Ws.SaveSoon();
        RefreshGame();
        ShowProfiles();
        if (failed != null) ShowProfileError(failed);
    }

    /// <summary>The game plays from the current profile's folder: no profile changes until it is closed.</summary>
    private bool GameHoldsProfiles()
    {
        if (!Ws.Game.Running) return false;
        ShowProfileError(L.T("Close the game before changing profiles: it is using this profile's saves."));
        return true;
    }

    private void ShowProfileError(string text)
    {
        _profileError.Text = text;
        _profileError.Visibility = text.Length > 0 ? Visibility.Visible : Visibility.Collapsed;
    }
}
