using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using Wpf.Ui.Controls;
using Button = Wpf.Ui.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views
{
    /// <summary>What the friends column needs from the launcher (FriendsController).</summary>
    public interface IFriendsColumnHost
    {
        string OwnName { get; }
        string OwnBuildPrefix { get; }
        bool SelfHosting { get; }
        /// <summary>A short text when the host's mods may not match this PC (Join then reads "Join anyway"); null otherwise.</summary>
        string? ModsDoubt(FriendStatus status);
        void Join(Friend friend, JoinVerdict verdict);
        void Invite(Friend friend);
        /// <summary>Copies a text (a friend code); true when it is on the clipboard.</summary>
        bool Copy(string text);
        /// <summary>Closes the column (its X, Esc).</summary>
        void Close();
    }

    /// <summary>
    /// The friends column (friends.md D, "a narrow friends column"): it slides out from the launcher's right edge over any
    /// page. The top is the player's own card (<see cref="ProfileCard"/>: name with a pencil, the #tag friends see, Online /
    /// Appear offline, Copy my friend code; user, 10 Dec 2026, work/renders/profile/); then Add friend,
    /// Requests (accept and decline as icon buttons, block; my pending requests; the blocked list), a search box, collapsible groups with counts
    /// (Hosting, In a party, Online, Offline n/m), each row a name with its friend-code tail, one status line and the game
    /// mode / VPN markers; Join (or Invite while hosting) on hover, focus or click. Every
    /// name is a TextBlock's plain Text with an explicit left-to-right FlowDirection, never markup. Built in code in our
    /// theme brushes (Classic, Eldritch and the tints follow).
    /// </summary>
    public sealed class FriendsColumn : UserControl
    {
        public const double ColumnWidth = 300;

        private readonly FriendsService _service;
        private readonly IFriendsColumnHost _host;
        private readonly ProfileCard _card;
        private readonly TextBox _search = new() { PlaceholderText = L.T("Search friends"), Margin = new Thickness(12, 8, 12, 6), FontSize = 12.5 };
        private readonly StackPanel _list = new() { Margin = new Thickness(6, 0, 14, 8) };  // room for the overlay scroll bar
        private readonly ScrollViewer _scroll;
        private readonly Border _addPanel, _requestsPanel;
        private readonly TextBox _addBox = new() { PlaceholderText = "NWF-XXXX-XXXX-XXXX-XXXX", FontSize = 12.5, Margin = new Thickness(0, 6, 0, 0) };
        private readonly TextBlock _addResult = Plain(11.5, "TextFillColorSecondaryBrush");
        private readonly StackPanel _requestsList = new();
        private readonly Button _addButton, _requestsButton;
        private readonly TextBlock _requestsBadge = Plain(10.5, "SegmentSelectedTextBrush", FontWeights.SemiBold);
        private readonly Border _requestsBadgeBox;
        private readonly TextBlock _note = Plain(11, "TextFillColorTertiaryBrush");
        private readonly HashSet<string> _collapsed = new(StringComparer.Ordinal);
        private readonly Dictionary<string, Border> _rows = new(StringComparer.Ordinal);
        private ContextMenu? _menu;
        private string? _menuFor;

        /// <summary>The player's own card at the top (its name editor).</summary>
        public ProfileCard Card => _card;

        public FriendsColumn(FriendsService service, IFriendsColumnHost host)
        {
            _service = service;
            _host = host;
            Width = ColumnWidth;
            Focusable = false;

            var root = new DockPanel { LastChildFill = true };
            var frame = new Border { BorderThickness = new Thickness(1, 0, 0, 0), Child = root };
            frame.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
            frame.SetResourceReference(Border.BorderBrushProperty, "DialogStrokeBrush");
            Content = frame;

            // ---- the player's own card: name (edits in place), #tag, status, Copy my friend code, close
            _card = new ProfileCard(_service, _host.Copy, _host.Close);
            DockPanel.SetDock(_card, Dock.Top);
            root.Children.Add(_card);

            // ---- Add friend / Requests
            var tools = new Grid { Margin = new Thickness(12, 4, 12, 0) };
            tools.ColumnDefinitions.Add(new ColumnDefinition());
            tools.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(8) });
            tools.ColumnDefinitions.Add(new ColumnDefinition());
            _addButton = ToolButton(L.T("Add friend"), SymbolRegular.PersonAdd24);
            _addButton.Click += (_, _) => TogglePanel(_addPanel!);
            _requestsBadgeBox = new Border { CornerRadius = new CornerRadius(7), Padding = new Thickness(5, 0, 5, 0), Margin = new Thickness(6, 0, 0, 0),
                                             Child = _requestsBadge, Visibility = Visibility.Collapsed, VerticalAlignment = VerticalAlignment.Center };
            _requestsBadgeBox.SetResourceReference(Border.BackgroundProperty, "SegmentSelectedBrush");
            _requestsButton = ToolButton(L.T("Requests"), SymbolRegular.People24, _requestsBadgeBox);
            _requestsButton.Click += (_, _) => TogglePanel(_requestsPanel!);
            tools.Children.Add(_addButton);
            Grid.SetColumn(_requestsButton, 2);
            tools.Children.Add(_requestsButton);
            DockPanel.SetDock(tools, Dock.Top);
            root.Children.Add(tools);

            _addPanel = Panel(AddFriendBody());
            DockPanel.SetDock(_addPanel, Dock.Top);
            root.Children.Add(_addPanel);
            _requestsPanel = Panel(_requestsList);
            DockPanel.SetDock(_requestsPanel, Dock.Top);
            root.Children.Add(_requestsPanel);

            _search.Icon = new SymbolIcon { Symbol = SymbolRegular.Search24 };
            _search.TextChanged += (_, _) => Refresh();
            DockPanel.SetDock(_search, Dock.Top);
            root.Children.Add(_search);

            // ---- footer: connection note
            var footer = new StackPanel { Margin = new Thickness(12, 6, 12, 12) };
            _note.TextWrapping = TextWrapping.Wrap;
            _note.Margin = new Thickness(2, 0, 2, 6);
            footer.Children.Add(_note);
            DockPanel.SetDock(footer, Dock.Bottom);
            root.Children.Add(footer);

            _scroll = new ScrollViewer { VerticalScrollBarVisibility = ScrollBarVisibility.Auto, Content = _list, Focusable = false };
            root.Children.Add(_scroll);

            PreviewKeyDown += (_, e) =>
            {
                if (e.Key == Key.Escape && !_card.Editing) { _host.Close(); e.Handled = true; }
            };
            Refresh();
        }

        // ---------------------------------------------------------------- building blocks

        private static TextBlock Plain(double size, string brush, FontWeight? weight = null, string text = "")
        {
            var block = new TextBlock { FontSize = size, Text = text, FlowDirection = FlowDirection.LeftToRight, TextTrimming = TextTrimming.CharacterEllipsis };
            if (weight is { } w) block.FontWeight = w;
            block.SetResourceReference(TextBlock.ForegroundProperty, brush);
            return block;
        }

        private static Button ToolButton(string text, SymbolRegular icon, UIElement? extra = null)
        {
            var content = new StackPanel { Orientation = Orientation.Horizontal };
            content.Children.Add(new TextBlock { Text = text, VerticalAlignment = VerticalAlignment.Center });
            if (extra != null) content.Children.Add(extra);
            var button = new Button { Content = content, Icon = new SymbolIcon { Symbol = icon }, HorizontalAlignment = HorizontalAlignment.Stretch,
                                      Padding = new Thickness(8, 5, 8, 5), FontSize = 12.5 };
            button.SetResourceReference(Control.BackgroundProperty, "ActionButtonBrush");
            return button;
        }

        private static Border Panel(UIElement child)
        {
            var panel = new Border { Margin = new Thickness(12, 8, 12, 0), Padding = new Thickness(10, 8, 10, 10), CornerRadius = new CornerRadius(8),
                                     BorderThickness = new Thickness(1), Child = child, Visibility = Visibility.Collapsed };
            panel.SetResourceReference(Border.BackgroundProperty, "CardBackgroundFillColorDefaultBrush");
            panel.SetResourceReference(Border.BorderBrushProperty, "CardStrokeColorDefaultBrush");
            return panel;
        }

        private void TogglePanel(Border panel)
        {
            var open = panel.Visibility != Visibility.Visible;
            _addPanel.Visibility = Visibility.Collapsed;
            _requestsPanel.Visibility = Visibility.Collapsed;
            panel.Visibility = open ? Visibility.Visible : Visibility.Collapsed;
            if (open && panel == _addPanel) _addBox.Focus();
            if (open && panel == _requestsPanel) Refresh();
        }

        /// <summary>Opens Add friend or Requests (the renders, and a tray / notification that leads here).</summary>
        public void OpenPanel(bool requests)
        {
            var panel = requests ? _requestsPanel : _addPanel;
            if (panel.Visibility != Visibility.Visible) TogglePanel(panel);
        }

        private UIElement AddFriendBody()
        {
            var body = new StackPanel();
            var info = Plain(11.5, "TextFillColorSecondaryBrush", text: L.T("Paste a friend's code. They see your request and accept it."));
            info.TextWrapping = TextWrapping.Wrap;
            info.TextTrimming = TextTrimming.None;
            body.Children.Add(info);
            body.Children.Add(_addBox);
            var send = LauncherPage.SmallButton(L.T("Send request"), SymbolRegular.Send24, async (_, _) => await SendRequest(), ControlAppearance.Primary);
            send.Margin = new Thickness(0, 8, 0, 0);
            send.HorizontalAlignment = HorizontalAlignment.Left;
            body.Children.Add(send);
            _addBox.KeyDown += async (_, e) => { if (e.Key == Key.Enter) { e.Handled = true; await SendRequest(); } };
            _addResult.TextWrapping = TextWrapping.Wrap;
            _addResult.TextTrimming = TextTrimming.None;
            _addResult.Margin = new Thickness(0, 6, 0, 0);
            body.Children.Add(_addResult);
            return body;
        }

        private async Task SendRequest()
        {
            var text = _addBox.Text;
            _addResult.Text = L.T("Sending…");
            var (error, made) = await _service.AddAsync(text, _host.OwnName);
            if (error != null) { _addResult.Text = error; return; }
            var tail = FriendRows.Tail(Core.Online.OnlineCrypto.ParseFriendCode(text) ?? "");
            _addResult.Text = made ? string.Format(L.T("You are now friends with #{0}."), tail) : string.Format(L.T("Request sent to #{0}. It shows up when they accept."), tail);
            _addBox.Text = "";
        }

        /// <summary>Puts a code into Add friend (the renders).</summary>
        public void ShowAddResult(string code, string result)
        {
            _addBox.Text = code;
            _addResult.Text = result;
        }

        // ---------------------------------------------------------------- refresh

        /// <summary>Redraws from the service: header, requests, groups. Cheap enough to call on every change.</summary>
        public void Refresh()
        {
            if (!_card.Editing) _card.Refresh();
            var notes = new List<string>();
            if (!_service.Connected) notes.Add(L.T("Connecting to the friends server…"));
            if (_service.OtherWindows > 0) notes.Add(L.T("Also open in another launcher window."));
            _note.Text = string.Join("\n", notes);
            _note.Visibility = notes.Count > 0 ? Visibility.Visible : Visibility.Collapsed;
            var requests = _service.Incoming.Count;
            _requestsBadge.Text = requests.ToString();
            _requestsBadgeBox.Visibility = requests > 0 ? Visibility.Visible : Visibility.Collapsed;
            if (_requestsPanel.Visibility == Visibility.Visible) BuildRequests();
            BuildList();
        }

        private void BuildList()
        {
            var focusedKey = _rows.FirstOrDefault(p => p.Value.IsKeyboardFocusWithin).Key;
            _list.Children.Clear();
            _rows.Clear();
            var groups = _service.Groups(_host.OwnBuildPrefix, _host.SelfHosting, _search.Text, _host.ModsDoubt);
            if (groups.Count == 0)
            {
                var empty = Plain(12, "TextFillColorTertiaryBrush", text: _service.Friends.Count == 0
                    ? L.T("No friends yet. Add a friend with their friend code, or share yours below.")
                    : L.T("No friend matches."));
                empty.TextWrapping = TextWrapping.Wrap;
                empty.TextTrimming = TextTrimming.None;
                empty.Margin = new Thickness(10, 12, 10, 0);
                _list.Children.Add(empty);
                return;
            }
            foreach (var group in groups)
            {
                _list.Children.Add(GroupHeader(group));
                if (_collapsed.Contains(group.Key)) continue;
                foreach (var row in group.Rows)
                    if (_service.Find(row.KeyId) is { } friend) _list.Children.Add(_rows[row.KeyId] = Row(friend, row));
            }
            if (focusedKey != null && _rows.TryGetValue(focusedKey, out var again)) again.Focus();
            // An open Manage menu hangs on the column, not on a row, so this rebuild (its friend renamed, went online...) leaves
            // it where it is; its row stays marked. Only when that friend left the list the menu closes.
            if (_menu != null && _menuFor != null)
            {
                if (_service.Find(_menuFor) == null) _menu.IsOpen = false;
                else SetActions(_menuFor, true);
            }
        }

        private UIElement GroupHeader(FriendGroup group)
        {
            var collapsed = _collapsed.Contains(group.Key);
            var line = new StackPanel { Orientation = Orientation.Horizontal };
            var chevron = new SymbolIcon { Symbol = collapsed ? SymbolRegular.ChevronRight24 : SymbolRegular.ChevronDown24, FontSize = 12, Margin = new Thickness(0, 0, 6, 0) };
            chevron.SetResourceReference(Control.ForegroundProperty, "TextFillColorTertiaryBrush");
            line.Children.Add(chevron);
            var title = Plain(11.5, "TextFillColorSecondaryBrush", FontWeights.SemiBold, group.Title.ToUpper(System.Globalization.CultureInfo.CurrentCulture));
            line.Children.Add(title);
            var button = new System.Windows.Controls.Button
            {
                Content = line, Background = Brushes.Transparent, BorderThickness = new Thickness(0), Padding = new Thickness(6, 4, 6, 4),
                Margin = new Thickness(0, 8, 0, 2), HorizontalContentAlignment = HorizontalAlignment.Left, Cursor = Cursors.Hand,
                Template = FlatTemplate(), ToolTip = collapsed ? L.T("Show") : L.T("Hide"),
            };
            button.Click += (_, _) =>
            {
                if (!_collapsed.Remove(group.Key)) _collapsed.Add(group.Key);
                Refresh();
            };
            return button;
        }

        /// <summary>A button with no chrome but a focus / hover tint (group headers).</summary>
        private static ControlTemplate FlatTemplate()
        {
            var template = new ControlTemplate(typeof(System.Windows.Controls.Button));
            var border = new FrameworkElementFactory(typeof(Border), "Bg");
            border.SetValue(Border.CornerRadiusProperty, new CornerRadius(5));
            border.SetValue(Border.BackgroundProperty, Brushes.Transparent);
            border.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Control.PaddingProperty));
            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(ContentPresenter.HorizontalAlignmentProperty, HorizontalAlignment.Left);
            border.AppendChild(presenter);
            template.VisualTree = border;
            foreach (var property in new[] { UIElement.IsMouseOverProperty, UIElement.IsKeyboardFocusedProperty })
            {
                var trigger = new Trigger { Property = property, Value = true };
                trigger.Setters.Add(new Setter(Border.BackgroundProperty, new DynamicResourceExtension("SidebarItemHoverBrush"), "Bg"));
                template.Triggers.Add(trigger);
            }
            return template;
        }

        private Border Row(Friend friend, FriendRow row)
        {
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

            var dot = new System.Windows.Shapes.Ellipse { Width = 8, Height = 8, Margin = new Thickness(2, 6, 10, 0), VerticalAlignment = VerticalAlignment.Top };
            switch (row.State)
            {
                // One green for every online state (user, 10 Dec: Eldritch's red read as offline); Hosting is told apart by its line.
                case FriendState.Hosting: dot.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, "PresenceOnlineBrush"); break;
                case FriendState.InParty: dot.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, "PresenceOnlineBrush"); dot.Opacity = 0.6; break;
                case FriendState.Offline:
                    dot.SetResourceReference(System.Windows.Shapes.Shape.StrokeProperty, "TextFillColorTertiaryBrush");
                    dot.StrokeThickness = 1.2;
                    break;
                default: dot.SetResourceReference(System.Windows.Shapes.Shape.FillProperty, "PresenceOnlineBrush"); break;
            }
            grid.Children.Add(dot);

            var text = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            var nameLine = new DockPanel { LastChildFill = true };
            var tail = Plain(10.5, "TextFillColorTertiaryBrush", text: "#" + row.Tail);
            tail.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
            tail.Margin = new Thickness(6, 1, 0, 0);
            tail.VerticalAlignment = VerticalAlignment.Center;
            tail.ToolTip = L.T("The end of this friend's code: tells apart players with the same name.");
            DockPanel.SetDock(tail, Dock.Right);
            nameLine.Children.Add(tail);
            var name = Plain(13, "TextFillColorPrimaryBrush", FontWeights.Medium, row.Name);
            nameLine.Children.Add(name);
            text.Children.Add(nameLine);
            var status = Plain(11.5, row.State == FriendState.Hosting ? "AccentTextFillColorPrimaryBrush" : "TextFillColorSecondaryBrush", text: row.Line);
            text.Children.Add(status);
            Grid.SetColumn(text, 1);
            grid.Children.Add(text);

            // Right: the markers, and on hover / focus the actions in their place.
            var right = new Grid { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(6, 0, 0, 0) };
            var markers = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right };
            foreach (var m in row.Markers) markers.Children.Add(Marker(m));
            right.Children.Add(markers);
            var actions = new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Visibility = Visibility.Collapsed };
            if (row.Join.Kind is FriendJoin.Join or FriendJoin.JoinAnyway or FriendJoin.Blocked)
            {
                var join = LauncherPage.SmallButton(row.Join.Label, row.Join.Vpn ? SymbolRegular.Globe24 : SymbolRegular.Play24,
                    (_, _) => _host.Join(friend, row.Join), row.Join.Kind == FriendJoin.Join ? ControlAppearance.Primary : ControlAppearance.Secondary);
                join.Padding = new Thickness(8, 3, 8, 3);
                join.FontSize = 12;
                join.IsEnabled = row.Join.CanJoin;
                if (row.Join.Why != null) ToolTipService.SetShowOnDisabled(join, true);
                join.ToolTip = row.Join.Why;
                actions.Children.Add(join);
            }
            if (row.CanInvite)
            {
                var invite = LauncherPage.SmallButton(L.T("Invite"), SymbolRegular.PersonAdd24, (_, _) => _host.Invite(friend));
                invite.Padding = new Thickness(8, 3, 8, 3);
                invite.FontSize = 12;
                actions.Children.Add(invite);
            }
            var more = new Button { Icon = new SymbolIcon { Symbol = SymbolRegular.MoreHorizontal24 }, Appearance = ControlAppearance.Transparent,
                                    Padding = new Thickness(4, 3, 4, 3), Margin = new Thickness(4, 0, 0, 0), ToolTip = L.T("Manage") };
            more.Click += (_, _) => ManageMenu(friend, more);
            more.Cursor = Cursors.Hand;
            actions.Children.Add(more);
            right.Children.Add(actions);
            Grid.SetColumn(right, 2);
            grid.Children.Add(right);

            var border = new Border { Child = grid, Padding = new Thickness(8, 6, 6, 6), CornerRadius = new CornerRadius(6), Background = Brushes.Transparent,
                                      Focusable = true, FocusVisualStyle = null, Tag = (markers, actions, tail, row.Join.Label.Length + (row.CanInvite ? 7 : 0) > 8), Cursor = row.Join.CanJoin ? Cursors.Hand : Cursors.Arrow };
            if (row.State == FriendState.Offline) text.Opacity = 0.65;
            AutomationName(border, row.Name + ", " + row.Line);
            void Show(bool on)
            {
                if (!on && _menuFor == row.KeyId) return;  // its Manage menu is open: the row stays marked until the menu closes
                if (on) { foreach (var other in _rows.Keys.Where(k => k != row.KeyId && k != _menuFor).ToList()) SetActions(other, false); }
                SetActions(row.KeyId, on);
            }
            border.MouseEnter += (_, _) => Show(true);
            border.MouseLeave += (_, _) => { if (!border.IsKeyboardFocusWithin) Show(false); };
            border.GotKeyboardFocus += (_, _) => Show(true);
            border.LostKeyboardFocus += (_, _) => { if (!border.IsKeyboardFocusWithin && !border.IsMouseOver) Show(false); };
            border.MouseLeftButtonUp += (_, e) =>
            {
                if (e.OriginalSource is DependencyObject d && IsInside<System.Windows.Controls.Primitives.ButtonBase>(d, border)) return;
                if (row.Join.CanJoin) _host.Join(friend, row.Join);
            };
            border.KeyDown += (_, e) =>
            {
                if (e.Key is Key.Enter or Key.Space && e.OriginalSource == border && row.Join.CanJoin) { _host.Join(friend, row.Join); e.Handled = true; }
                if (e.Key == Key.Apps) { ManageMenu(friend, more); e.Handled = true; }
            };
            if (row.Join.Why != null) border.ToolTip = row.Join.Why;
            return border;
        }

        private static bool IsInside<T>(DependencyObject node, DependencyObject stop) where T : DependencyObject
        {
            for (var d = node; d != null && d != stop; d = VisualTreeHelper.GetParent(d) ?? LogicalTreeHelper.GetParent(d))
                if (d is T) return true;
            return false;
        }

        private static void AutomationName(DependencyObject element, string name) =>
            System.Windows.Automation.AutomationProperties.SetName(element, name);

        private void SetActions(string keyId, bool on)
        {
            if (!_rows.TryGetValue(keyId, out var border) || border.Tag is not (StackPanel markers, StackPanel actions, TextBlock tail, bool wide)) return;
            markers.Visibility = on ? Visibility.Collapsed : Visibility.Visible;
            // A long action ("Connect and play", "Join anyway", Join + Invite) takes the tail's room; the name stays whole, and
            // the tail shows again when the row is left (and always in Requests, where look-alikes matter most).
            tail.Visibility = on && wide ? Visibility.Collapsed : Visibility.Visible;
            actions.Visibility = on ? Visibility.Visible : Visibility.Collapsed;
            if (on) border.SetResourceReference(Border.BackgroundProperty, "SidebarItemHoverBrush");
            else border.Background = Brushes.Transparent;
        }

        /// <summary>Shows a row as hovered (the renders: Join on hover).</summary>
        public void ShowActions(string keyId) => SetActions(keyId, true);

        private static Border Marker(string text)
        {
            var label = new TextBlock { Text = text, FontSize = 10, FontWeight = FontWeights.SemiBold, FlowDirection = FlowDirection.LeftToRight };
            label.SetResourceReference(TextBlock.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            var badge = new Border { CornerRadius = new CornerRadius(4), Padding = new Thickness(5, 1, 5, 1), Margin = new Thickness(4, 0, 0, 0),
                                     BorderThickness = new Thickness(1), Child = label, VerticalAlignment = VerticalAlignment.Center };
            badge.SetResourceReference(Border.BorderBrushProperty, "CardStrokeColorDefaultBrush");
            return badge;
        }

        private void ManageMenu(Friend friend, FrameworkElement anchor)
        {
            var menu = BuildManageMenu(friend, anchor);
            _menu = menu;
            _menuFor = friend.KeyId;
            menu.Closed += (_, _) =>
            {
                if (_menu != menu) return;
                _menu = null;
                _menuFor = null;
                if (_rows.TryGetValue(friend.KeyId, out var row) && !row.IsMouseOver && !row.IsKeyboardFocusWithin) SetActions(friend.KeyId, false);
            };
            menu.IsOpen = true;
        }

        /// <summary>The Manage menu of a friend's row, under its three-dot button. It is placed against the column (which stays)
        /// at the button's spot, not against the button: a row is rebuilt whenever its friend's status changes (a rename), and a
        /// menu hung on a button that left the window jumps to a screen corner.</summary>
        internal ContextMenu BuildManageMenu(Friend friend, FrameworkElement anchor)
        {
            var at = anchor.IsDescendantOf(this) ? anchor.TranslatePoint(new Point(0, anchor.ActualHeight), this) : new Point(0, 0);
            var menu = new ContextMenu { PlacementTarget = this, Placement = System.Windows.Controls.Primitives.PlacementMode.Relative,
                                         HorizontalOffset = at.X, VerticalOffset = at.Y };
            System.Windows.Controls.MenuItem Item(string header, SymbolRegular icon, Action act)
            {
                var item = new System.Windows.Controls.MenuItem { Header = header, Icon = new SymbolIcon { Symbol = icon } };
                item.Click += (_, _) => act();
                return item;
            }
            menu.Items.Add(Item(L.T("Copy friend code"), SymbolRegular.Copy24, () => _host.Copy(friend.Code)));
            menu.Items.Add(new Separator());
            menu.Items.Add(Item(L.T("Remove friend"), SymbolRegular.PersonDelete24, async () =>
            {
                if (!Prompt.Confirm(L.T("Remove friend"), string.Format(L.T("Remove {0} (#{1}) from your friends? You both stop seeing each other; your party code is renewed."), friend.Name, friend.Tail), L.T("Remove")))
                    return;
                if (await _service.RemoveAsync(friend.KeyId) is { } error) Prompt.Tell(L.T("Friends"), error);
            }));
            menu.Items.Add(Item(L.T("Block"), SymbolRegular.Prohibited24, async () => await Block(friend.KeyId, friend.Name, friend.Tail)));
            return menu;
        }

        private async Task Block(string keyId, string name, string tail)
        {
            if (!Prompt.Confirm(L.T("Block"), string.Format(L.T("Block {0} (#{1})? They can't send you requests or invites, and see you offline. You can unblock them under Requests."), name, tail), L.T("Block")))
                return;
            if (await _service.BlockAsync(keyId) is { } error) Prompt.Tell(L.T("Friends"), error);
        }

        // ---------------------------------------------------------------- requests

        private void BuildRequests()
        {
            _requestsList.Children.Clear();
            void Section(string title)
            {
                var t = Plain(11, "TextFillColorSecondaryBrush", FontWeights.SemiBold, title.ToUpper(System.Globalization.CultureInfo.CurrentCulture));
                t.Margin = new Thickness(0, _requestsList.Children.Count == 0 ? 0 : 10, 0, 4);
                _requestsList.Children.Add(t);
            }
            Section(L.T("Requests to you") + " - " + _service.Incoming.Count);
            if (_service.Incoming.Count == 0) _requestsList.Children.Add(Plain(11.5, "TextFillColorTertiaryBrush", text: L.T("None right now.")));
            foreach (var request in _service.Incoming)
            {
                var r = request;
                var accept = RequestIcon(SymbolRegular.Checkmark24, L.T("Accept"), RequestAnswer.Accept, async (_, _) =>
                {
                    if (await _service.AcceptAsync(r, _host.OwnName) is { } error) Prompt.Tell(L.T("Friends"), error);
                });
                var decline = RequestIcon(SymbolRegular.Dismiss24, L.T("Decline"), RequestAnswer.Decline, async (_, _) => await _service.DeclineAsync(r.KeyId));
                var block = RequestIcon(SymbolRegular.Prohibited24, L.T("Block"), RequestAnswer.Block,
                    async (_, _) => await Block(r.KeyId, Core.Online.NameRules.Clean(r.Name), FriendRows.Tail(r.Code)));
                _requestsList.Children.Add(RequestRow(Core.Online.NameRules.Clean(r.Name), FriendRows.Tail(r.Code), null, accept, decline, block));
            }
            Section(L.T("Your requests") + " - " + _service.Outgoing.Count);
            if (_service.Outgoing.Count == 0) _requestsList.Children.Add(Plain(11.5, "TextFillColorTertiaryBrush", text: L.T("None waiting.")));
            foreach (var request in _service.Outgoing)
            {
                var r = request;
                var cancel = LauncherPage.SmallButton(L.T("Cancel"), SymbolRegular.Dismiss24, async (_, _) => await _service.RemoveAsync(r.KeyId));
                var shown = r.Name.Length > 0 ? Core.Online.NameRules.Clean(r.Name) : L.T("Waiting for an answer");
                _requestsList.Children.Add(RequestRow(shown, FriendRows.Tail(r.Code), null, cancel));
            }
            if (_service.Blocked.Count > 0)
            {
                Section(L.T("Blocked") + " - " + _service.Blocked.Count);
                foreach (var keyId in _service.Blocked)
                {
                    var k = keyId;
                    var unblock = LauncherPage.SmallButton(L.T("Unblock"), SymbolRegular.LockOpen24, async (_, _) => await _service.UnblockAsync(k));
                    _requestsList.Children.Add(RequestRow(L.T("Blocked player"), k[^4..].ToUpperInvariant(), L.T("key"), unblock));
                }
            }
        }

        /// <summary>How Accept and Decline of a friend request look. The three were shown as pictures
        /// (work/renders/package-2/friend-requests); to take another, change <see cref="RequestButtons"/>.</summary>
        internal enum RequestLook
        {
            /// <summary>A: the launcher's small buttons without their words: the check filled in the accent colour, the cross in
            /// the action grey, Block as an outlined icon.</summary>
            FilledSquares,
            /// <summary>B: three rings: a green check, a plain cross, a faint Block.</summary>
            Rings,
            /// <summary>C: three outlined icons of one kind, the check in the accent colour.</summary>
            Outlined,
        }

        internal static RequestLook RequestButtons = RequestLook.FilledSquares;

        internal enum RequestAnswer { Accept, Decline, Block }

        /// <summary>Accept, Decline or Block of a request as an icon button; its word is the hover text and the screen-reader name.</summary>
        internal static Button RequestIcon(SymbolRegular symbol, string word, RequestAnswer answer, RoutedEventHandler click)
        {
            var icon = new SymbolIcon { Symbol = symbol, FontSize = 15 };
            var main = answer == RequestAnswer.Accept;
            Button button;
            switch (answer == RequestAnswer.Block && RequestButtons == RequestLook.FilledSquares ? RequestLook.Outlined : RequestButtons)
            {
                case RequestLook.Rings:
                    button = new Button { Icon = icon, Appearance = ControlAppearance.Transparent, Width = 28, Height = 28, Padding = new Thickness(0),
                                          CornerRadius = new CornerRadius(14), BorderThickness = new Thickness(1.2) };
                    button.SetResourceReference(Control.BorderBrushProperty, main ? "PresenceOnlineBrush" : answer == RequestAnswer.Decline ? "TextFillColorTertiaryBrush" : "CardStrokeColorDefaultBrush");
                    icon.SetResourceReference(Control.ForegroundProperty, main ? "PresenceOnlineBrush" : answer == RequestAnswer.Decline ? "TextFillColorSecondaryBrush" : "TextFillColorTertiaryBrush");
                    break;
                case RequestLook.Outlined:
                    button = new Button { Icon = icon, Appearance = ControlAppearance.Transparent, Width = 28, Height = 26, Padding = new Thickness(0) };
                    if (main) icon.SetResourceReference(Control.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
                    break;
                default:
                    button = new Button { Icon = icon, Appearance = main ? ControlAppearance.Primary : ControlAppearance.Secondary, Width = 32, Height = 26,
                                          Padding = new Thickness(0) };
                    if (!main)
                    {
                        button.SetResourceReference(Control.BackgroundProperty, "ActionButtonBrush");
                        button.SetResourceReference(Button.MouseOverBackgroundProperty, "ActionButtonHoverBrush");
                        button.SetResourceReference(Button.PressedBackgroundProperty, "ActionButtonPressedBrush");
                    }
                    break;
            }
            button.Margin = new Thickness(answer == RequestAnswer.Block ? 10 : 6, 0, 0, 0);  // Block stands a little apart: no slip of the pointer
            button.VerticalAlignment = VerticalAlignment.Center;
            button.Cursor = Cursors.Hand;
            button.ToolTip = word;
            AutomationName(button, word);
            button.Click += click;
            return button;
        }

        internal static UIElement RequestRow(string name, string tail, string? tailLabel, params UIElement[] buttons)
        {
            var row = new Grid { Margin = new Thickness(0, 3, 0, 3) };
            row.ColumnDefinitions.Add(new ColumnDefinition());
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            var who = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
            who.Children.Add(Plain(12.5, "TextFillColorPrimaryBrush", FontWeights.Medium, name));
            var t = Plain(10.5, "TextFillColorTertiaryBrush", text: (tailLabel != null ? tailLabel + " " : "#") + tail);
            t.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
            who.Children.Add(t);
            row.Children.Add(who);
            var actions = new WrapPanel { HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Center };
            foreach (var b in buttons)
            {
                if (b is Button { Content: string } button) { button.Padding = new Thickness(7, 3, 7, 3); button.FontSize = 11.5; }
                actions.Children.Add(b);
            }
            Grid.SetColumn(actions, 1);
            row.Children.Add(actions);
            return row;
        }
    }
}
