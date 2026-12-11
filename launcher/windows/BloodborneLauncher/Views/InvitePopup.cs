using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views
{
    /// <summary>
    /// The launcher's invite pop-up (friends.md D, "Invite notifications"): a card in the window's lower right corner,
    /// "&lt;name&gt; sent you an invite" with the party's line and markers, a bar of the time left, and Join / Ignore. Join
    /// reads as the Join gate says (Join, Join anyway with the difference, Connect and play for the VPN route; a certain
    /// failure disables it with the reason). It disappears when the invite expires or goes. Keyboard and pad: Join has the
    /// focus, Esc ignores.
    /// </summary>
    public sealed class InvitePopup : Border
    {
        private readonly TextBlock _title = Text(14, "TextFillColorPrimaryBrush", FontWeights.SemiBold);
        private readonly TextBlock _line = Text(12, "AccentTextFillColorPrimaryBrush");
        private readonly TextBlock _why = Text(11.5, "WarningTextBrush");
        private readonly StackPanel _markers = new() { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 4, 0, 0) };
        private readonly ProgressBar _left = new() { Height = 3, Minimum = 0, Maximum = 1, Value = 1, Margin = new Thickness(0, 10, 0, 0) };
        private readonly Wpf.Ui.Controls.Button _join, _ignore;

        public PendingInvite? Invite { get; private set; }
        public JoinVerdict? Verdict { get; private set; }

        public event Action<PendingInvite, JoinVerdict>? JoinClicked;
        public event Action<PendingInvite>? IgnoreClicked;

        public InvitePopup()
        {
            Width = 320;
            Padding = new Thickness(14, 12, 14, 12);
            CornerRadius = new CornerRadius(10);
            BorderThickness = new Thickness(1);
            HorizontalAlignment = HorizontalAlignment.Right;
            VerticalAlignment = VerticalAlignment.Bottom;
            Margin = new Thickness(0, 0, 16, 16);
            Visibility = Visibility.Collapsed;
            SetResourceReference(BackgroundProperty, "DialogBackgroundBrush");
            SetResourceReference(BorderBrushProperty, "DialogStrokeBrush");
            Effect = null;  // no drop shadow: an effect renders the text as a soft bitmap (as the search results)

            var stack = new StackPanel();
            var head = new Grid();
            head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            head.ColumnDefinitions.Add(new ColumnDefinition());
            var icon = new SymbolIcon { Symbol = SymbolRegular.PeopleTeam24, FontSize = 18, Margin = new Thickness(0, 0, 8, 0), VerticalAlignment = VerticalAlignment.Top };
            icon.SetResourceReference(Control.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            head.Children.Add(icon);
            _title.TextWrapping = TextWrapping.Wrap;
            _title.TextTrimming = TextTrimming.None;
            Grid.SetColumn(_title, 1);
            head.Children.Add(_title);
            stack.Children.Add(head);
            _line.Margin = new Thickness(26, 4, 0, 0);
            stack.Children.Add(_line);
            _markers.Margin = new Thickness(26, 4, 0, 0);
            stack.Children.Add(_markers);
            _why.Margin = new Thickness(26, 6, 0, 0);
            _why.TextWrapping = TextWrapping.Wrap;
            _why.TextTrimming = TextTrimming.None;
            stack.Children.Add(_why);
            var buttons = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Margin = new Thickness(0, 12, 0, 0) };
            _ignore = LauncherPage.SmallButton(L.T("Ignore"), SymbolRegular.Dismiss24, (_, _) => { if (Invite is { } i) IgnoreClicked?.Invoke(i); });
            _ignore.ToolTip = L.T("No invites from this player for a minute.");
            _join = LauncherPage.SmallButton(L.T("Join"), SymbolRegular.Play24, (_, _) => { if (Invite is { } i && Verdict is { CanJoin: true } v) JoinClicked?.Invoke(i, v); },
                ControlAppearance.Primary);
            buttons.Children.Add(_ignore);
            buttons.Children.Add(_join);
            stack.Children.Add(buttons);
            _left.SetResourceReference(Control.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            stack.Children.Add(_left);
            Child = stack;
            PreviewKeyDown += (_, e) =>
            {
                if (e.Key == Key.Escape && Invite is { } i) { IgnoreClicked?.Invoke(i); e.Handled = true; }
            };
        }

        private static TextBlock Text(double size, string brush, FontWeight? weight = null)
        {
            var block = new TextBlock { FontSize = size, FlowDirection = FlowDirection.LeftToRight, TextTrimming = TextTrimming.CharacterEllipsis };
            if (weight is { } w) block.FontWeight = w;
            block.SetResourceReference(TextBlock.ForegroundProperty, brush);
            return block;
        }

        /// <summary>Shows an invite (a newer one replaces what is shown).</summary>
        public void Show(PendingInvite invite, JoinVerdict verdict, bool focus = true)
        {
            Invite = invite;
            Verdict = verdict;
            _title.Text = string.Format(L.T("{0} sent you an invite"), invite.FromName);
            _line.Text = FriendRows.Line(invite.Invite.Party);
            _markers.Children.Clear();
            foreach (var m in FriendRows.Markers(invite.Invite.Party))
            {
                var label = new TextBlock { Text = m, FontSize = 10, FontWeight = FontWeights.SemiBold };
                label.SetResourceReference(TextBlock.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
                var badge = new Border { CornerRadius = new CornerRadius(4), Padding = new Thickness(5, 1, 5, 1), Margin = new Thickness(0, 0, 4, 0),
                                         BorderThickness = new Thickness(1), Child = label };
                badge.SetResourceReference(BorderBrushProperty, "CardStrokeColorDefaultBrush");
                _markers.Children.Add(badge);
            }
            _markers.Visibility = _markers.Children.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
            _why.Text = verdict.Why ?? "";
            _why.Visibility = verdict.Kind is FriendJoin.JoinAnyway or FriendJoin.Blocked && verdict.Why != null ? Visibility.Visible : Visibility.Collapsed;
            _join.Content = verdict.Kind is FriendJoin.Join or FriendJoin.JoinAnyway or FriendJoin.Blocked ? verdict.Label : L.T("Join");
            _join.Icon = new SymbolIcon { Symbol = verdict.Vpn ? SymbolRegular.Globe24 : SymbolRegular.Play24 };
            _join.IsEnabled = verdict.CanJoin;
            Visibility = Visibility.Visible;
            if (focus) Dispatcher.BeginInvoke(() => (verdict.CanJoin ? _join : _ignore).Focus(), System.Windows.Threading.DispatcherPriority.Input);
        }

        /// <summary>The time left, 1 (just arrived) to 0 (expires).</summary>
        public void TimeLeft(DateTimeOffset now)
        {
            if (Invite is not { } i) return;
            var total = InviteBook.Lifetime.TotalSeconds;
            _left.Value = Math.Clamp((i.Expires - now).TotalSeconds / total, 0, 1);
        }

        /// <summary>Hides the pop-up if it shows this invite (or any, with null).</summary>
        public void Hide(PendingInvite? invite = null)
        {
            if (invite != null && Invite != invite) return;
            Invite = null;
            Verdict = null;
            Visibility = Visibility.Collapsed;
        }
    }

    /// <summary>
    /// The notice of an invite while a game runs that can't ask in game (a solo game), or while the launcher is hidden
    /// (--play): a small window in the lower right corner of the work area, above the game, that never takes the focus, plus
    /// a flash of the taskbar button. A click opens the launcher with the pop-up; it closes by itself when the invite goes
    /// or the launcher is opened another way. Built without any package (no toast API): our own card in the theme's colours.
    /// </summary>
    public sealed class InviteNotice : Window
    {
        private static InviteNotice? _open;
        public PendingInvite Invite { get; }

        public static event Action<PendingInvite>? Opened;

        private InviteNotice(PendingInvite invite)
        {
            Invite = invite;
            TextOptions.SetTextFormattingMode(this, TextFormattingMode.Display);
            UseLayoutRounding = true;
            WindowStyle = WindowStyle.None;
            AllowsTransparency = true;
            Background = Brushes.Transparent;
            Topmost = true;
            ShowActivated = false;
            ShowInTaskbar = false;
            ResizeMode = ResizeMode.NoResize;
            SizeToContent = SizeToContent.WidthAndHeight;
            Title = L.T("Invite");

            var card = new Border { Width = 300, Padding = new Thickness(14, 12, 14, 12), CornerRadius = new CornerRadius(10), BorderThickness = new Thickness(1),
                                    Cursor = Cursors.Hand };
            card.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
            card.SetResourceReference(Border.BorderBrushProperty, "DialogStrokeBrush");
            var stack = new StackPanel();
            var head = new TextBlock { Text = "Nightwatch Co-op", FontSize = 11, FlowDirection = FlowDirection.LeftToRight };
            head.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorTertiaryBrush");
            stack.Children.Add(head);
            var title = new TextBlock { Text = string.Format(L.T("{0} sent you an invite"), invite.FromName), FontSize = 14, FontWeight = FontWeights.SemiBold,
                                        TextWrapping = TextWrapping.Wrap, Margin = new Thickness(0, 4, 0, 0), FlowDirection = FlowDirection.LeftToRight };
            title.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");
            stack.Children.Add(title);
            var line = new TextBlock { Text = FriendRows.Line(invite.Invite.Party), FontSize = 12, Margin = new Thickness(0, 2, 0, 0), FlowDirection = FlowDirection.LeftToRight };
            line.SetResourceReference(TextBlock.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            stack.Children.Add(line);
            var hint = new TextBlock { Text = L.T("Click to open the launcher and answer."), FontSize = 11.5, Margin = new Thickness(0, 6, 0, 0) };
            hint.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorSecondaryBrush");
            stack.Children.Add(hint);
            card.Child = stack;
            card.MouseLeftButtonUp += (_, _) => { Close(); Opened?.Invoke(Invite); };
            Content = card;
            Loaded += (_, _) =>
            {
                var area = SystemParameters.WorkArea;
                Left = area.Right - ActualWidth - 16;
                Top = area.Bottom - ActualHeight - 16;
            };
        }

        /// <summary>Shows the notice for an invite (one at a time: a newer replaces it) and flashes the launcher's taskbar button.</summary>
        public static void Announce(PendingInvite invite, Window? owner)
        {
            _open?.Close();
            _open = new InviteNotice(invite);
            _open.Closed += (s, _) => { if (_open == s) _open = null; };
            _open.Show();
            if (owner != null) Flash(owner);
        }

        /// <summary>The invite went: its notice closes.</summary>
        public static void Withdraw(PendingInvite invite)
        {
            if (_open?.Invite == invite) _open.Close();
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct FlashInfo
        {
            public uint Size;
            public IntPtr Window;
            public uint Flags;
            public uint Count;
            public uint Timeout;
        }

        [DllImport("user32.dll")]
        private static extern bool FlashWindowEx(ref FlashInfo info);

        private static void Flash(Window window)
        {
            var handle = new WindowInteropHelper(window).Handle;
            if (handle == IntPtr.Zero) return;
            // FLASHW_TRAY | FLASHW_TIMERNOFG: flash the taskbar button until the window comes to the front.
            var info = new FlashInfo { Size = (uint)Marshal.SizeOf<FlashInfo>(), Window = handle, Flags = 0x2 | 0xC, Count = 0, Timeout = 0 };
            FlashWindowEx(ref info);
        }
    }
}
