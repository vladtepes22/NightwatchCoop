using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using Wpf.Ui.Controls;
using Button = System.Windows.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;
using TextBox = Wpf.Ui.Controls.TextBox;

namespace BloodborneLauncher.Views
{
    /// <summary>A round initial with the status dot on its corner (the chip and the card), and a request dot on the other
    /// corner while the chip is drawn as the avatar alone.</summary>
    public sealed class ProfileAvatar : Grid
    {
        private readonly TextBlock _initial;
        private readonly Ellipse _dot, _badge;

        public ProfileAvatar(double size, string ring)
        {
            Width = size;
            Height = size;
            VerticalAlignment = VerticalAlignment.Center;
            var face = new Ellipse();
            face.SetResourceReference(Shape.FillProperty, "SegmentSelectedBrush");
            Children.Add(face);
            _initial = new TextBlock { FontSize = size * 0.48, FontWeight = FontWeights.SemiBold, HorizontalAlignment = HorizontalAlignment.Center,
                                       VerticalAlignment = VerticalAlignment.Center, FlowDirection = FlowDirection.LeftToRight };
            _initial.SetResourceReference(TextBlock.ForegroundProperty, "SegmentSelectedTextBrush");
            Children.Add(_initial);
            var dotSize = Math.Max(8, size * 0.34);
            _dot = new Ellipse { Width = dotSize, Height = dotSize, StrokeThickness = Math.Max(1.5, size * 0.07), HorizontalAlignment = HorizontalAlignment.Right,
                                 VerticalAlignment = VerticalAlignment.Bottom, Margin = new Thickness(0, 0, -1, -1) };
            _dot.SetResourceReference(Shape.StrokeProperty, ring);
            Children.Add(_dot);
            _badge = new Ellipse { Width = 7, Height = 7, HorizontalAlignment = HorizontalAlignment.Right, VerticalAlignment = VerticalAlignment.Top,
                                   Margin = new Thickness(0, -1, -2, 0), Visibility = Visibility.Collapsed };
            _badge.SetResourceReference(Shape.FillProperty, "AccentTextFillColorPrimaryBrush");
            Children.Add(_badge);
        }

        /// <summary>dot: a brush key (<see cref="DotBrush"/>), or null for none (online features off).</summary>
        public void Show(string name, string? dot, bool badge = false)
        {
            _initial.Text = ProfileName.Initial(name);
            _dot.Visibility = dot == null ? Visibility.Collapsed : Visibility.Visible;
            if (dot != null) _dot.SetResourceReference(Shape.FillProperty, dot);
            _badge.Visibility = badge ? Visibility.Visible : Visibility.Collapsed;
        }

        /// <summary>The own status dot: connecting (warning), Appear offline (grey), Online (green); none without friends.</summary>
        public static string? DotBrush(FriendsService? service) =>
            service == null ? null : !service.Connected ? "WarningTextBrush" : service.Hidden ? "TextFillColorTertiaryBrush" : "PresenceOnlineBrush";
    }

    /// <summary>
    /// The player's own card (user, 10 Dec 2026: option B with C's card; work/renders/profile/README.md). At the top of the
    /// friends column, or alone under the chip while the online features are off. The avatar; the name with a pencil (a click
    /// edits it in place: Enter or a click away saves, Esc puts it back; the rules of <see cref="ProfileName"/>); the
    /// <c>#tag</c> friends see; one line on where the name shows. With friends: Online / Appear offline and Copy my friend code.
    /// The name is the <c>party_name</c> setting, read where it always was (the game, the lobby, friends, moves, log copies).
    /// </summary>
    public sealed class ProfileCard : UserControl
    {
        /// <summary>The name was saved (the chip and the column follow).</summary>
        public static event Action? NameChanged;

        private static LauncherSettings S => Workspace.Current.Settings;

        private readonly FriendsService? _service;
        private readonly ProfileAvatar _avatar = new(40, "DialogBackgroundBrush");
        private readonly TextBlock _name = Text(15, "TextFillColorPrimaryBrush", FontWeights.SemiBold);
        private readonly Button _nameButton;
        private readonly TextBox _box = new() { MaxLength = 16, FontSize = 14, ClearButtonEnabled = false, Padding = new Thickness(8, 4, 8, 4) };
        private readonly TextBlock _rules = Text(10.5, "TextFillColorTertiaryBrush");
        private readonly StackPanel _tagLine = new() { Orientation = Orientation.Horizontal, Margin = new Thickness(4, 2, 0, 0) };
        private readonly TextBlock _tag = Text(11.5, "TextFillColorSecondaryBrush");
        private readonly SymbolIcon _onlineCheck = Check(), _hiddenCheck = Check();
        private readonly TextBlock _codeTail = Text(11, "TextFillColorTertiaryBrush");
        private readonly Button? _copyItem;

        public bool Editing { get; private set; }

        /// <param name="service">The friends service, or null while the online features are off (the name alone).</param>
        /// <param name="copy">Copies a text (the friend code) and says so.</param>
        /// <param name="close">A close button at the top right (the column's), or null.</param>
        public ProfileCard(FriendsService? service, Action<string>? copy, Action? close)
        {
            _service = service;
            Focusable = false;
            var stack = new StackPanel();

            var head = new Grid { Margin = new Thickness(14, 12, close == null ? 14 : 8, 0) };
            head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            head.ColumnDefinitions.Add(new ColumnDefinition());
            head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            _avatar.VerticalAlignment = VerticalAlignment.Top;
            head.Children.Add(_avatar);
            var who = new StackPanel { Margin = new Thickness(10, 0, close == null ? 0 : 6, 0), VerticalAlignment = VerticalAlignment.Center, MinHeight = 40 };
            var line = new StackPanel { Orientation = Orientation.Horizontal };
            _name.MaxWidth = close == null ? 170 : 150;
            line.Children.Add(_name);
            var pencil = new SymbolIcon { Symbol = SymbolRegular.Edit16, FontSize = 13, Margin = new Thickness(7, 1, 0, 0), VerticalAlignment = VerticalAlignment.Center };
            pencil.SetResourceReference(Control.ForegroundProperty, "TextFillColorTertiaryBrush");
            line.Children.Add(pencil);
            _nameButton = new Button { Content = line, Template = Flat(stretch: false), Padding = new Thickness(4, 2, 6, 2), Cursor = Cursors.IBeam,
                                       HorizontalAlignment = HorizontalAlignment.Left, ToolTip = L.T("Click to change your name") };
            _nameButton.Click += (_, _) => BeginEdit();
            who.Children.Add(_nameButton);
            _box.Visibility = Visibility.Collapsed;
            _box.SetResourceReference(Control.BorderBrushProperty, "AccentTextFillColorPrimaryBrush");
            _box.TextChanged += (_, _) =>
            {
                var clean = SeamlessSettings.SanitizeName(_box.Text);
                if (clean == _box.Text) return;
                var caret = _box.CaretIndex;
                _box.Text = clean;
                _box.CaretIndex = Math.Min(caret, clean.Length);
            };
            _box.PreviewKeyDown += (_, e) =>
            {
                if (e.Key == Key.Enter) { Commit(); e.Handled = true; }
                else if (e.Key == Key.Escape) { Cancel(); e.Handled = true; }
            };
            _box.LostKeyboardFocus += (_, _) => { if (Editing) Commit(); };
            who.Children.Add(_box);
            _rules.Text = L.T("1–16 letters, numbers, _ or -") + "\n" + L.T("Enter saves, Esc cancels");
            _rules.TextWrapping = TextWrapping.Wrap;
            _rules.TextTrimming = TextTrimming.None;
            _rules.Margin = new Thickness(2, 4, 0, 0);
            _rules.Visibility = Visibility.Collapsed;
            who.Children.Add(_rules);
            if (service != null)
            {
                _tag.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
                _tagLine.Children.Add(_tag);
                var how = Text(11, "TextFillColorTertiaryBrush", text: "  " + L.T("how friends see you"));
                how.VerticalAlignment = VerticalAlignment.Center;
                _tagLine.Children.Add(how);
                who.Children.Add(_tagLine);
            }
            Grid.SetColumn(who, 1);
            head.Children.Add(who);
            if (close != null)
            {
                var x = new Wpf.Ui.Controls.Button { Icon = new SymbolIcon { Symbol = SymbolRegular.Dismiss24 }, Appearance = ControlAppearance.Transparent,
                                                     Padding = new Thickness(6), VerticalAlignment = VerticalAlignment.Top, ToolTip = L.T("Close (Esc)") };
                x.Click += (_, _) => close();
                Grid.SetColumn(x, 2);
                head.Children.Add(x);
            }
            stack.Children.Add(head);

            var where = Text(11, "TextFillColorTertiaryBrush", text: L.T("Friends, the lobby and the name plate above you in game show this name."));
            where.TextWrapping = TextWrapping.Wrap;
            where.TextTrimming = TextTrimming.None;
            where.Margin = new Thickness(14, 8, 14, service == null ? 4 : 8);
            stack.Children.Add(where);

            if (service == null)
            {
                var off = Text(11, "TextFillColorSecondaryBrush",
                               text: L.T("Friends need Online features: turn them on under Advanced networking and troubleshooting on the Play page."));
                off.TextWrapping = TextWrapping.Wrap;
                off.TextTrimming = TextTrimming.None;
                off.Margin = new Thickness(14, 4, 14, 12);
                stack.Children.Add(off);
            }
            else
            {
                stack.Children.Add(Rule());
                stack.Children.Add(Item(Dot("PresenceOnlineBrush"), L.T("Online"), _onlineCheck, async () => await service.SetHiddenAsync(false), null));
                stack.Children.Add(Item(Dot("TextFillColorTertiaryBrush"), L.T("Appear offline"), _hiddenCheck, async () => await service.SetHiddenAsync(true),
                                        L.T("Appear offline: friends see you offline and can't invite you.")));
                stack.Children.Add(Rule());
                _codeTail.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
                _copyItem = Item(Icon(SymbolRegular.Copy16), L.T("Copy my friend code"), _codeTail, () => { copy?.Invoke(service.OwnCode); return Task.CompletedTask; }, null);
                stack.Children.Add(_copyItem);
                stack.Children.Add(Rule());
            }
            Content = stack;
            PreviewKeyDown += (_, e) =>
            {
                // The name field's own keys first (Esc cancels the edit, not the column or the card).
                if (Editing && e.Key == Key.Escape) { Cancel(); e.Handled = true; }
            };
            Refresh();
        }

        // ---------------------------------------------------------------- state

        /// <summary>Redraws the name, the tag, the status and the dot (not the field while it is edited).</summary>
        public void Refresh()
        {
            var name = SeamlessSettings.Name(S);
            _name.Text = name;
            _avatar.Show(name, ProfileAvatar.DotBrush(_service));
            if (_service == null) return;
            var code = _service.OwnCode;
            _tag.Text = "#" + FriendRows.Tail(code);
            _tagLine.Visibility = Editing || code.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            _onlineCheck.Visibility = _service.Hidden ? Visibility.Hidden : Visibility.Visible;
            _hiddenCheck.Visibility = _service.Hidden ? Visibility.Visible : Visibility.Hidden;
            var symbols = new string(code.Where(char.IsLetterOrDigit).ToArray());
            _codeTail.Text = symbols.Length >= 8 ? symbols[^8..^4] + "-" + symbols[^4..] : "";
            if (_copyItem != null)
                _copyItem.ToolTip = code.Length == 0 ? L.T("Copy your friend code: a friend pastes it in Add friend.")
                                                     : code + "\n" + L.T("Copy your friend code: a friend pastes it in Add friend.");
        }

        /// <summary>Turns the name into a field (a click on the name or its pencil).</summary>
        public void BeginEdit()
        {
            if (Editing) return;
            Editing = true;
            _box.Text = SeamlessSettings.Name(S);
            _nameButton.Visibility = Visibility.Collapsed;
            _tagLine.Visibility = Visibility.Collapsed;
            _box.Visibility = Visibility.Visible;
            _rules.Visibility = Visibility.Visible;
            Dispatcher.BeginInvoke(() => { _box.Focus(); _box.SelectAll(); }, System.Windows.Threading.DispatcherPriority.Input);
        }

        /// <summary>Saves the field (Enter, or a click away).</summary>
        public void Commit()
        {
            if (!Editing) return;
            Editing = false;
            var saved = ProfileName.Save(S, _box.Text);
            if (saved.Outcome != ProfileName.Outcome.Kept) Workspace.Current.SaveSoon();
            EndEdit();
            if (saved.Outcome != ProfileName.Outcome.Kept) NameChanged?.Invoke();
            if (saved.Outcome == ProfileName.Outcome.Replaced)
                Prompt.Tell(L.T("Your name"), L.F($"A name needs at least one letter (A–Z) or digit. It is now {saved.Name}; change it here whenever you like."));
        }

        /// <summary>Puts the name back (Esc).</summary>
        public void Cancel()
        {
            if (!Editing) return;
            Editing = false;
            EndEdit();
            _nameButton.Focus();
        }

        private void EndEdit()
        {
            _box.Visibility = Visibility.Collapsed;
            _rules.Visibility = Visibility.Collapsed;
            _nameButton.Visibility = Visibility.Visible;
            Refresh();
        }

        /// <summary>The field as it is edited (the renders).</summary>
        public void ShowEditing(string text)
        {
            BeginEdit();
            _box.Text = text;
        }

        // ---------------------------------------------------------------- building blocks

        private static TextBlock Text(double size, string brush, FontWeight? weight = null, string text = "")
        {
            var block = new TextBlock { FontSize = size, Text = text, FlowDirection = FlowDirection.LeftToRight, TextTrimming = TextTrimming.CharacterEllipsis,
                                        VerticalAlignment = VerticalAlignment.Center };
            if (weight is { } w) block.FontWeight = w;
            block.SetResourceReference(TextBlock.ForegroundProperty, brush);
            return block;
        }

        private static SymbolIcon Check()
        {
            var icon = new SymbolIcon { Symbol = SymbolRegular.Checkmark16, FontSize = 13, VerticalAlignment = VerticalAlignment.Center };
            icon.SetResourceReference(Control.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            return icon;
        }

        private static SymbolIcon Icon(SymbolRegular symbol)
        {
            var icon = new SymbolIcon { Symbol = symbol, FontSize = 14, VerticalAlignment = VerticalAlignment.Center };
            icon.SetResourceReference(Control.ForegroundProperty, "TextFillColorSecondaryBrush");
            return icon;
        }

        private static Ellipse Dot(string brush)
        {
            var dot = new Ellipse { Width = 9, Height = 9, VerticalAlignment = VerticalAlignment.Center };
            dot.SetResourceReference(Shape.FillProperty, brush);
            return dot;
        }

        private static Rectangle Rule()
        {
            var line = new Rectangle { Height = 1, Margin = new Thickness(0, 4, 0, 4) };
            line.SetResourceReference(Shape.FillProperty, "DialogStrokeBrush");
            return line;
        }

        /// <summary>A menu line: lead (dot or icon), label, and a check or a short text at the right end.</summary>
        private static Button Item(FrameworkElement lead, string label, FrameworkElement? right, Func<Task> click, string? tip)
        {
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(22) });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            lead.HorizontalAlignment = HorizontalAlignment.Left;
            grid.Children.Add(lead);
            var text = Text(12.5, "TextFillColorPrimaryBrush", text: label);
            text.Margin = new Thickness(6, 0, 0, 0);
            Grid.SetColumn(text, 1);
            grid.Children.Add(text);
            if (right != null)
            {
                right.VerticalAlignment = VerticalAlignment.Center;
                Grid.SetColumn(right, 2);
                grid.Children.Add(right);
            }
            var button = new Button { Content = grid, Template = Flat(stretch: true), Padding = new Thickness(10, 7, 10, 7), Margin = new Thickness(4, 0, 4, 0),
                                      HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch, ToolTip = tip };
            button.Click += async (_, _) => await click();
            return button;
        }

        /// <summary>A button with no chrome but a hover / focus tint.</summary>
        internal static ControlTemplate Flat(bool stretch)
        {
            var template = new ControlTemplate(typeof(Button));
            var border = new FrameworkElementFactory(typeof(Border), "Bg");
            border.SetValue(Border.CornerRadiusProperty, new CornerRadius(5));
            border.SetValue(Border.BackgroundProperty, Brushes.Transparent);
            border.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Control.PaddingProperty));
            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(ContentPresenter.HorizontalAlignmentProperty, stretch ? HorizontalAlignment.Stretch : HorizontalAlignment.Left);
            presenter.SetValue(ContentPresenter.VerticalAlignmentProperty, VerticalAlignment.Center);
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
    }
}
