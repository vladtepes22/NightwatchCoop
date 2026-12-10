using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Path = System.IO.Path;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;
using TextBlock = System.Windows.Controls.TextBlock;

/// <summary>The profile chip as built (user, 10 Dec 2026: "B, but with C's card, and instead of friends button you display the
/// full friends menu like b does automatically"; work/renders/profile/). Off-screen renders of the REAL controls (ProfileChip,
/// the FriendsColumn with its ProfileCard on top, ProfileHang for the card without online features, the real
/// Play page) in a copy of the main window's frame (MainWindow.xaml's title bar, tab row and status bar, same styles).
/// Classic and Eldritch. Also checks the card's editor (Esc puts the name back, a commit saves it) and that the settings
/// search finds the name. No pictures, no explaining lines (user, 10 Dec).</summary>
internal static class ProfileShots
{
    private const BindingFlags Private = BindingFlags.Instance | BindingFlags.NonPublic;
    private const int W = 1040, H = 780, Narrow = 940;
    private const string Name = "Hunter-3fa2";  // the shape of SeamlessSettings.DefaultName(): "Hunter-" + 4 hex digits

    private sealed class RenderHost : IFriendsColumnHost
    {
        public string OwnName => Name;
        public string OwnBuildPrefix => PartyDiscovery.BuildPrefix(Updater.ReleaseVersion());
        public bool SelfHosting => false;
        public string? ModsDoubt(FriendStatus status) => null;
        public void Join(Friend friend, JoinVerdict verdict) { }
        public void Invite(Friend friend) { }
        public bool Copy(string text) => true;
        public void Close() { }
    }

    private enum Shot { Closed, Column, Editing, Offline, Narrow }

    internal static void Run(string output)
    {
        Directory.CreateDirectory(output);
        var config = Path.Combine(Path.GetTempPath(), "nw-profile-shots-" + Guid.NewGuid().ToString("N"));
        Environment.SetEnvironmentVariable("BB_LAUNCHER_CONFIG_DIR", config);
        Environment.SetEnvironmentVariable(DemoFriendsTransport.Variable, "1");
        var settings = Workspace.Current.Settings;
        settings.Set("party_stun", "off");
        settings.Set("party_name", Name);
        settings.Set("party_mode", "host");
        settings.Set("party_host_public", "0");
        EditorChecks(settings);
        var shots = 0;
        foreach (var (theme, look) in new[] { ("default", "classic"), ("eldritch", "eldritch") })
        {
            settings.Set("ui_theme", theme);
            settings.Set("ui_theme_colour", "");
            LauncherTheme.Apply(settings, true);
            var shade = LauncherTheme.ShadeColour(settings);
            var eldritch = theme == "eldritch";

            foreach (var mode in new[] { "host", "join" })
            {
                settings.Set("party_mode", mode);
                PartySection(output, $"party-section-{mode}-{look}.png", shade); shots++;
            }
            settings.Set("party_mode", "host");

            Save(Window(Shot.Closed, eldritch).Root, W, H, 1, null, Path.Combine(output, $"chip-closed-{look}.png")); shots++;
            var (column, columnCrop) = Window(Shot.Column, eldritch);
            Save(column, W, H, 1, null, Path.Combine(output, $"column-open-{look}.png")); shots++;
            Save(column, W, H, 2, columnCrop, Path.Combine(output, $"column-card-closeup-{look}.png")); shots++;
            settings.Set("party_name", "Maximilian the Unbroken VI");  // 24 elements: the name beside an 8-symbol tag
            var (longName, longCrop) = Window(Shot.Column, eldritch);
            Save(longName, W, H, 2, longCrop, Path.Combine(output, $"column-card-long-name-{look}.png")); shots++;
            settings.Set("party_name", Name);
            var (editing, editCrop) = Window(Shot.Editing, eldritch);
            Save(editing, W, H, 2, editCrop, Path.Combine(output, $"column-card-editing-{look}.png")); shots++;
            var (offline, offlineCrop) = Window(Shot.Offline, eldritch);
            Save(offline, W, H, 1, null, Path.Combine(output, $"online-off-card-{look}.png")); shots++;
            Save(offline, W, H, 2, offlineCrop, Path.Combine(output, $"online-off-card-closeup-{look}.png")); shots++;
            Save(Window(Shot.Narrow, eldritch).Root, Narrow, H, 1, null, Path.Combine(output, $"narrow-{Narrow}-{look}.png")); shots++;
        }
        if (Directory.Exists(config)) Directory.Delete(config, true);
        Console.WriteLine("profile renders: " + shots);
    }

    /// <summary>The card's editor on the real control: Esc (Cancel) puts the name back, Enter (Commit) saves the cleaned name,
    /// an empty field keeps the name. The name is restored afterwards.</summary>
    private static void EditorChecks(LauncherSettings settings)
    {
        var card = new ProfileCard(null, null, null);
        var changed = 0;
        void Count() => changed++;
        ProfileCard.NameChanged += Count;
        card.ShowEditing("Other name");
        Require(card.Editing, "the name did not turn into a field");
        card.Cancel();
        Require(!card.Editing && settings.Str("party_name") == Name && changed == 0, "Esc did not put the name back");
        card.ShowEditing("");
        card.Commit();
        Require(settings.Str("party_name") == Name && changed == 0, "an empty field changed the name");
        card.ShowEditing("Other name!");
        card.Commit();
        Require(!card.Editing && settings.Str("party_name") == "Other_name_" && changed == 1, "a commit did not save the cleaned name: " + settings.Str("party_name"));
        ProfileCard.NameChanged -= Count;
        settings.Set("party_name", Name);

        // The settings search finds the name (on no page) as MainWindow.NamePlace lists it.
        var place = new SettingSearch.Place("Profile", null, () => { }, new[] { ProfileCard.SearchRow() });
        foreach (var query in new[] { "name", "Your name", "display name", "Display" })
            Require(SettingSearch.Find(new[] { place }, query) is [{ Row.Title: "Your name" }], "the settings search does not find the name for: " + query);
    }

    // ---------------------------------------------------------------- the window

    /// <summary>The main window's frame with the real chip in the tab row and the real Play page; per shot the friends column
    /// (card on top), or the card alone (online features off). Returns the root and a close-up crop.</summary>
    private static (Grid Root, Rect Crop) Window(Shot shot, bool eldritch)
    {
        var width = shot == Shot.Narrow ? Narrow : W;
        var root = (Grid)XamlReader.Parse(ChromeXaml);
        T Part<T>(string name) => (T)root.FindName(name);
        var back = Part<Grid>("Back");
        if (eldritch) { var art = new EldritchArt(); art.Show(true); back.Children.Add(art); }
        Part<TextBlock>("Version").Text = "v" + Updater.ReleaseVersion();
        Part<Border>("PageHost").Child = PlayContent();
        var layer = Part<Grid>("ProfileLayer");
        var columnHost = Part<Border>("ColumnHost");
        var strip = Part<Border>("TabStrip");
        var chip = new ProfileChip();
        Part<ContentControl>("TabRight").Content = chip;

        var friends = shot != Shot.Offline;
        var service = friends ? Service() : null;
        chip.Show(Name, ProfileChip.DotBrush(service), friends, service?.Friends.Count(f => f.Online) ?? 0, service?.Incoming.Count > 0);
        Layout(root, width, H);
        // MainWindow.FitProfile: the whole chip where it fits right of the centred tab strip, else without the name.
        chip.Compact = !ProfileName.FitsFull(Part<Border>("PageHost").ActualWidth, strip.ActualWidth, chip.FullWidth());
        Require(chip.Compact == (shot == Shot.Narrow), $"{shot}: the chip {(chip.Compact ? "drops" : "keeps")} its name at {width} px");
        Layout(root, width, H);
        var at = Bounds(chip, root);
        Require(at.Right <= width - 2 && at.Left >= 0, $"{shot}: the chip is outside the window");
        Require(!at.IntersectsWith(Bounds(strip, root)), $"{shot}: the chip runs into the tab strip");

        var crop = Rect.Empty;
        FrameworkElement? hung = null;
        switch (shot)
        {
            case Shot.Offline:
                hung = ProfileHang.Alone(out _);
                break;
            case Shot.Column:
            case Shot.Editing:
                var column = new FriendsColumn(service!, new RenderHost()) { Height = double.NaN };
                column.Refresh();
                if (shot == Shot.Editing) column.Card.ShowEditing("Gehrman_");
                columnHost.Child = column;
                Layout(root, width, H);
                var top = Bounds(column, root);
                var search = (FrameworkElement)typeof(FriendsColumn).GetField("_search", Private)!.GetValue(column)!;
                crop = new Rect(top.Left, top.Top, top.Width, Bounds(search, root).Bottom + 8 - top.Top);
                break;
        }
        if (hung is ProfileHang hang)
        {
            layer.Children.Add(hang);
            Layout(root, width, H);
            hang.Place(chip, layer);
            Layout(root, width, H);
            var b = Bounds(hang.Card, root);
            Require(b.Left >= 0 && b.Right <= width + 0.5 && b.Bottom <= H, $"{shot}: the card is outside the window");
            Require(hang.Card.Child is not FrameworkElement inner || inner.ActualHeight <= hang.Card.ActualHeight, $"{shot}: the card is cut");
            crop = Union(at, b);
            crop = new Rect(Math.Max(0, crop.Left - 24), Math.Max(0, crop.Top - 8), 0, 0) with
            {
                Width = Math.Min(width, crop.Right + 24) - Math.Max(0, crop.Left - 24),
                Height = Math.Min(H, crop.Bottom + 24) - Math.Max(0, crop.Top - 8),
            };
        }
        return (root, crop);
    }

    /// <summary>The real Play page, sectionized without Loaded (no timers or network). It has no "Your name" row any more.</summary>
    private static UIElement PlayContent()
    {
        var page = new PlayPage(false);
        typeof(LauncherPage).GetMethod("Sectionize", Private)!.Invoke(page, null);
        var content = (UIElement)page.Content; page.Content = null;
        Require(!Logical(content).OfType<SettingRow>().Any(r => r.Title == "Your name"), "the Play page still has the Your name row");
        return content;
    }

    private static FriendsService Service()
    {
        var demo = new DemoFriendsTransport(PartyDiscovery.BuildPrefix(Updater.ReleaseVersion()));
        var service = new FriendsService(demo);
        demo.Replay();
        return service;
    }

    /// <summary>The Play page's Party section (Host or Join) without the "Your name" row.</summary>
    private static void PartySection(string output, string name, Color shade)
    {
        var content = PlayContent();
        var root = new Border { Child = content, Width = 820, Background = new SolidColorBrush(shade) };
        root.SetResourceReference(TextElement.ForegroundProperty, "TextFillColorPrimaryBrush");
        root.SetResourceReference(TextElement.FontFamilyProperty, "UiFont");
        root.Measure(new Size(820, double.PositiveInfinity));
        var height = (int)Math.Ceiling(Math.Min(root.DesiredSize.Height, 4000));
        Layout(root, 820, height);
        var group = Logical(content).OfType<TextBlock>().FirstOrDefault(t => t.Text == "Party" && t.ActualHeight > 0)
                    ?? throw new InvalidOperationException("Play page: no Party group");
        var top = Bounds(group, root).Top - 12;
        var crop = new Rect(0, Math.Max(0, top), 820, Math.Min(330, height - top));
        Save(root, 820, height, 1, crop, Path.Combine(output, name));
    }

    // ---------------------------------------------------------------- small parts

    private static Rect Bounds(FrameworkElement e, Visual root) => e.TransformToAncestor(root).TransformBounds(new Rect(e.RenderSize));

    private static Rect Union(params Rect[] rects) { var r = rects[0]; foreach (var x in rects.Skip(1)) r.Union(x); return r; }

    private static void Require(bool ok, string what) { if (!ok) throw new InvalidOperationException("Profile render: " + what); }

    private static void Layout(FrameworkElement root, int width, int height)
    {
        root.Width = width; root.Height = height;
        root.Measure(new Size(width, height)); root.Arrange(new Rect(0, 0, width, height)); root.UpdateLayout();
    }

    private static void Save(FrameworkElement root, int width, int height, double scale, Rect? crop, string file)
    {
        Layout(root, width, height);
        var bitmap = new RenderTargetBitmap((int)(width * scale), (int)(height * scale), 96 * scale, 96 * scale, PixelFormats.Pbgra32);
        bitmap.Render(root);
        BitmapSource picture = bitmap;
        if (crop is { IsEmpty: false } c)
            picture = new CroppedBitmap(bitmap, new Int32Rect((int)(c.X * scale), (int)(c.Y * scale),
                                                              (int)Math.Min(c.Width * scale, bitmap.PixelWidth - c.X * scale),
                                                              (int)Math.Min(c.Height * scale, bitmap.PixelHeight - c.Y * scale)));
        var png = new PngBitmapEncoder();
        png.Frames.Add(BitmapFrame.Create(picture));
        using var stream = File.Create(file);
        png.Save(stream);
    }

    private static IEnumerable<DependencyObject> Logical(DependencyObject root)
    {
        foreach (var child in LogicalTreeHelper.GetChildren(root).OfType<DependencyObject>())
        {
            yield return child;
            foreach (var deeper in Logical(child)) yield return deeper;
        }
    }

    /// <summary>MainWindow.xaml's frame (title bar, tab row, status bar) with the same styles; handlers, the search results
    /// and the activity log left out. Slots: TabRight (the chip, MainWindow's Profile: same place and margin), PageHost,
    /// ColumnHost (MainWindow's FriendsHost) and ProfileLayer (MainWindow's, the hint and the card alone).</summary>
    private const string ChromeXaml = """
<Grid xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation"
      xmlns:x="http://schemas.microsoft.com/winfx/2006/xaml"
      xmlns:ui="http://schemas.lepo.co/wpfui/2022/xaml"
      UseLayoutRounding="True" SnapsToDevicePixels="True" TextElement.FontFamily="{DynamicResource UiFont}"
      TextOptions.TextFormattingMode="Display" TextElement.Foreground="{DynamicResource TextFillColorPrimaryBrush}">
    <Grid.Resources>
        <Style x:Key="CaptionButton" TargetType="Button">
            <Setter Property="Width" Value="46" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorPrimaryBrush}" />
            <Setter Property="Background" Value="Transparent" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="Button">
                        <Border Background="{TemplateBinding Background}">
                            <Path Data="{Binding Tag, RelativeSource={RelativeSource TemplatedParent}}"
                                  Stroke="{TemplateBinding Foreground}" StrokeThickness="1" Stretch="None"
                                  HorizontalAlignment="Center" VerticalAlignment="Center" SnapsToDevicePixels="True" />
                        </Border>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style x:Key="TitleIcon" TargetType="Button">
            <Setter Property="Height" Value="28" />
            <Setter Property="MinWidth" Value="32" />
            <Setter Property="Background" Value="{DynamicResource TitleButtonBrush}" />
            <Setter Property="BorderBrush" Value="Transparent" />
            <Setter Property="BorderThickness" Value="0" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorSecondaryBrush}" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="Button">
                        <Border Background="{TemplateBinding Background}" BorderBrush="{TemplateBinding BorderBrush}"
                                BorderThickness="{TemplateBinding BorderThickness}" CornerRadius="6">
                            <ContentPresenter Margin="10,0" HorizontalAlignment="Center" VerticalAlignment="Center" />
                        </Border>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
        <Style x:Key="TabItem" TargetType="RadioButton">
            <Setter Property="GroupName" Value="Pages" />
            <Setter Property="FontSize" Value="12.5" />
            <Setter Property="Foreground" Value="{DynamicResource TextFillColorSecondaryBrush}" />
            <Setter Property="Template">
                <Setter.Value>
                    <ControlTemplate TargetType="RadioButton">
                        <Border x:Name="Bg" Background="Transparent" CornerRadius="16" Padding="18,6" MinWidth="80">
                            <Grid>
                                <TextBlock Text="{Binding Content, RelativeSource={RelativeSource TemplatedParent}}"
                                           FontWeight="SemiBold" Visibility="Hidden" HorizontalAlignment="Center" />
                                <ContentPresenter HorizontalAlignment="Center" VerticalAlignment="Center" />
                            </Grid>
                        </Border>
                        <ControlTemplate.Triggers>
                            <Trigger Property="IsChecked" Value="True">
                                <Setter TargetName="Bg" Property="Background" Value="{DynamicResource SegmentSelectedBrush}" />
                                <Setter Property="Foreground" Value="{DynamicResource SegmentSelectedTextBrush}" />
                                <Setter Property="FontWeight" Value="SemiBold" />
                            </Trigger>
                        </ControlTemplate.Triggers>
                    </ControlTemplate>
                </Setter.Value>
            </Setter>
        </Style>
    </Grid.Resources>
    <Grid.RowDefinitions>
        <RowDefinition Height="40" />
        <RowDefinition Height="*" />
        <RowDefinition Height="Auto" />
    </Grid.RowDefinitions>

    <Grid x:Name="Back" Grid.RowSpan="3" Background="{DynamicResource WindowBaseBrush}" ClipToBounds="True" />

    <Border Grid.Row="0" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="0,0,0,1">
        <Grid>
            <StackPanel Orientation="Horizontal" HorizontalAlignment="Right" Margin="0,0,0,1">
                <Button Style="{StaticResource CaptionButton}" Tag="M 0,0.5 L 10,0.5" />
                <Button Style="{StaticResource CaptionButton}" Tag="M 0.5,0.5 L 9.5,0.5 L 9.5,9.5 L 0.5,9.5 Z" />
                <Button Style="{StaticResource CaptionButton}" Tag="M 0,0 L 10,10 M 10,0 L 0,10" />
            </StackPanel>
            <Border HorizontalAlignment="Left" VerticalAlignment="Center" Width="220" Height="28" Margin="12,0,0,0" CornerRadius="14"
                    Background="{DynamicResource PillTrackBrush}" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="1">
                <Grid Margin="10,0,9,0">
                    <Grid.ColumnDefinitions>
                        <ColumnDefinition Width="Auto" />
                        <ColumnDefinition Width="*" />
                        <ColumnDefinition Width="Auto" />
                    </Grid.ColumnDefinitions>
                    <ui:SymbolIcon Symbol="Search24" FontSize="13" Margin="0,0,6,0" VerticalAlignment="Center"
                                   Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                    <TextBlock Grid.Column="1" Text="Search settings" FontSize="13" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                    <TextBlock Grid.Column="2" Text="Ctrl+F" FontSize="11" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
                </Grid>
            </Border>
            <TextBlock x:Name="Title" HorizontalAlignment="Center" VerticalAlignment="Center" FontSize="14"
                       Text="Nightwatch Co-op" FontWeight="SemiBold" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
            <StackPanel x:Name="TitleTools" Orientation="Horizontal" HorizontalAlignment="Right" VerticalAlignment="Center" Margin="0,0,148,0">
                <Button Style="{StaticResource TitleIcon}" Margin="0,0,6,0">
                    <StackPanel Orientation="Horizontal">
                        <ui:SymbolIcon Symbol="DocumentCopy24" FontSize="15" Margin="0,0,5,0" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
                        <TextBlock Text="Logs" FontSize="12.5" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
                    </StackPanel>
                </Button>
                <Button Style="{StaticResource TitleIcon}" Margin="0,0,6,0" Background="{DynamicResource TitlePlayBrush}"
                        BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="1">
                    <StackPanel Orientation="Horizontal">
                        <ui:SymbolIcon Symbol="Play24" FontSize="15" Margin="0,0,5,0" Foreground="{DynamicResource AccentTextFillColorPrimaryBrush}" />
                        <TextBlock Text="Play" FontSize="12.5" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorPrimaryBrush}" />
                    </StackPanel>
                </Button>
                <Button Style="{StaticResource TitleIcon}">
                    <ui:SymbolIcon Symbol="Pulse24" FontSize="16" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
                </Button>
            </StackPanel>
        </Grid>
    </Border>

    <Grid Grid.Row="1" Background="{DynamicResource ContentAreaBrush}">
        <Grid.RowDefinitions>
            <RowDefinition Height="Auto" />
            <RowDefinition Height="*" />
        </Grid.RowDefinitions>
        <Border x:Name="TabStrip" HorizontalAlignment="Center" Margin="0,12,0,4" Padding="4" CornerRadius="20"
                Background="{DynamicResource PillTrackBrush}" BorderBrush="{DynamicResource GlassPaneStrokeBrush}" BorderThickness="1">
            <StackPanel Orientation="Horizontal">
                <RadioButton Style="{StaticResource TabItem}" Content="Play" IsChecked="True" />
                <RadioButton Style="{StaticResource TabItem}" Content="Display" />
                <RadioButton Style="{StaticResource TabItem}" Content="Graphics" />
                <RadioButton Style="{StaticResource TabItem}" Content="Controls" />
                <RadioButton Style="{StaticResource TabItem}" Content="Workshop" />
                <RadioButton Style="{StaticResource TabItem}" Content="Launcher" />
                <RadioButton Style="{StaticResource TabItem}" Content="More" />
            </StackPanel>
        </Border>
        <ContentControl x:Name="TabRight" HorizontalAlignment="Right" VerticalAlignment="Center" Margin="0,12,14,4" />
        <Border x:Name="PageHost" Grid.Row="1" ClipToBounds="True" />
    </Grid>

    <Border Grid.Row="2" Height="24" BorderBrush="{DynamicResource CardStrokeColorDefaultBrush}" BorderThickness="0,1,0,0">
        <Grid Margin="12,0">
            <StackPanel Orientation="Horizontal" VerticalAlignment="Center">
                <Ellipse Width="5" Height="5" Fill="{DynamicResource StatusDotIdleBrush}" VerticalAlignment="Center" />
                <TextBlock Text="Ready" FontSize="10.5" Margin="8,0,0,0" VerticalAlignment="Center" Foreground="{DynamicResource TextFillColorSecondaryBrush}" />
            </StackPanel>
            <TextBlock x:Name="Version" HorizontalAlignment="Right" FontSize="10.5" VerticalAlignment="Center" FontFamily="{DynamicResource MonoFont}"
                       Foreground="{DynamicResource TextFillColorTertiaryBrush}" />
        </Grid>
    </Border>

    <Border x:Name="ColumnHost" Grid.Row="1" HorizontalAlignment="Right" Panel.ZIndex="8" />
    <Grid x:Name="ProfileLayer" Grid.Row="1" Panel.ZIndex="9" />
</Grid>
""";
}
