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
    /// <summary>
    /// The player's own card (user, 10 Dec 2026: option B with C's card, then "no profile pictures", no explaining lines;
    /// work/renders/profile/README.md). At the top of the friends column, or alone under the chip while the online features
    /// are off. One line: the name, the small <c>#tag</c> friends tell same-named players apart by, and a pencil button (a
    /// click on any of them edits the name in place: Enter or a click away saves, Esc puts it back; the rules of
    /// <see cref="ProfileName"/>). With friends: Online / Appear offline and Copy my friend code, which reads "Copied" for a
    /// moment; without: one line that friends need Online features.
    /// The name is the <c>party_name</c> setting, read where it always was (the game, the lobby, friends, moves, log copies).
    /// </summary>
    public sealed class ProfileCard : UserControl
    {
        /// <summary>The name was saved (the chip and the column follow).</summary>
        public static event Action? NameChanged;

        private static LauncherSettings S => Workspace.Current.Settings;

        private readonly FriendsService? _service;
        private readonly TextBlock _name = Text(15, "TextFillColorPrimaryBrush", FontWeights.SemiBold);
        private readonly Button _nameButton;
        private readonly TextBox _box = new() { MaxLength = 16, FontSize = 14, ClearButtonEnabled = false, Padding = new Thickness(8, 4, 8, 4) };
        private readonly TextBlock _rules = Text(10.5, "TextFillColorTertiaryBrush");
        private readonly TextBlock _tag = Text(11.5, "TextFillColorTertiaryBrush");
        private readonly SymbolIcon _onlineCheck = Check(), _hiddenCheck = Check();
        private readonly TextBlock _codeTail = Text(11, "TextFillColorTertiaryBrush");
        private readonly Button? _copyItem;
        private readonly SymbolIcon _pencil = new() { Symbol = SymbolRegular.Edit16, FontSize = 13, HorizontalAlignment = HorizontalAlignment.Center, VerticalAlignment = VerticalAlignment.Center };
        private readonly Border _pencilBox;
        private readonly SymbolIcon _copyIcon = Icon(SymbolRegular.Copy16);
        private readonly TextBlock _copyLabel = Text(12.5, "TextFillColorPrimaryBrush", text: L.T("Copy my friend code"));
        private System.Windows.Threading.DispatcherTimer? _copiedBack;

        public bool Editing { get; private set; }

        /// <param name="service">The friends service, or null while the online features are off (the name alone).</param>
        /// <param name="copy">Copies a text (the friend code); true when it is on the clipboard.</param>
        /// <param name="close">A close button at the top right (the column's), or null.</param>
        public ProfileCard(FriendsService? service, Func<string, bool>? copy, Action? close)
        {
            _service = service;
            Focusable = false;
            var stack = new StackPanel();

            var head = new Grid { Margin = new Thickness(10, 10, close == null ? 10 : 8, 4) };
            head.ColumnDefinitions.Add(new ColumnDefinition());
            head.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            var who = new StackPanel { Margin = new Thickness(0, 0, close == null ? 0 : 6, 0), VerticalAlignment = VerticalAlignment.Center };
            // The pencil and the tag keep their room at the right; a long name is cut with an ellipsis (the tag may be 8 symbols).
            var line = new DockPanel { LastChildFill = true };
            _pencilBox = new Border { Width = 24, Height = 24, CornerRadius = new CornerRadius(5), Margin = new Thickness(5, 0, 0, 0), Background = Brushes.Transparent,
                                      Child = _pencil, VerticalAlignment = VerticalAlignment.Center };
            DockPanel.SetDock(_pencilBox, Dock.Right);
            line.Children.Add(_pencilBox);
            if (service != null)
            {
                // The friend-code tail after the name, as friend rows show theirs (#WRFE): part of the name line, no label.
                _tag.SetResourceReference(TextBlock.FontFamilyProperty, "MonoFont");
                _tag.Margin = new Thickness(6, 2, 0, 0);
                DockPanel.SetDock(_tag, Dock.Right);
                line.Children.Add(_tag);
            }
            FriendsColumn.CutTip(_name, L.T("Click to change your name"));
            line.Children.Add(_name);
            // One button for the name, the tag and the pencil: a hand cursor, and the pencil lights up as an icon button does
            // while the pointer is over it or the keyboard focus is on it.
            _nameButton = new Button { Content = line, Template = Flat(stretch: false, tint: false), Padding = new Thickness(4, 1, 0, 1), Cursor = Cursors.Hand,
                                       HorizontalAlignment = HorizontalAlignment.Left, ToolTip = L.T("Click to change your name") };
            _nameButton.Click += (_, _) => BeginEdit();
            TrackKeyboardFocus(_nameButton);
            _nameButton.MouseEnter += (_, _) => PencilLit();
            _nameButton.MouseLeave += (_, _) => PencilLit();
            _nameButton.GotKeyboardFocus += (_, _) => PencilLit();
            _nameButton.LostKeyboardFocus += (_, _) => PencilLit();
            PencilLit();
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
            _rules.Margin = new Thickness(4, 4, 0, 0);
            _rules.Visibility = Visibility.Collapsed;
            who.Children.Add(_rules);
            head.Children.Add(who);
            if (close != null)
            {
                var x = new Wpf.Ui.Controls.Button { Icon = new SymbolIcon { Symbol = SymbolRegular.Dismiss24 }, Appearance = ControlAppearance.Transparent,
                                                     Padding = new Thickness(6), VerticalAlignment = VerticalAlignment.Top, ToolTip = L.T("Close (Esc)") };
                x.Click += (_, _) => close();
                Grid.SetColumn(x, 1);
                head.Children.Add(x);
            }
            stack.Children.Add(head);

            if (service == null)
            {
                var off = Text(11, "TextFillColorSecondaryBrush",
                               text: L.T("Friends need Online features: turn them on in the Host tab's options on the Play page (or under Advanced networking and troubleshooting when you join)."));
                off.TextWrapping = TextWrapping.Wrap;
                off.TextTrimming = TextTrimming.None;
                off.Margin = new Thickness(14, 2, 14, 12);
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
                _copyItem = Item(_copyIcon, _copyLabel, _codeTail, () =>
                {
                    if (copy?.Invoke(service.OwnCode) == true) ShowCopied();
                    return Task.CompletedTask;
                }, null);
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

        /// <summary>The name's line in the settings search (it is on no page): "Your name", also found as "display name".</summary>
        public static SettingRow SearchRow() => new(SymbolRegular.Person24, L.T("Your name"), L.T("Display name"), null, false);

        // ---------------------------------------------------------------- state

        /// <summary>Redraws the name, the tag, the status and the dot (not the field while it is edited).</summary>
        public void Refresh()
        {
            var name = SeamlessSettings.Name(S);
            _name.Text = name;
            FriendsColumn.SetCutTip(_name, L.T("Click to change your name"));  // a new name in the same room
            if (_service == null) return;
            var code = _service.OwnCode;
            _tag.Text = "#" + FriendRows.Tail(code);
            _tag.Visibility = code.Length == 0 ? Visibility.Collapsed : Visibility.Visible;
            _onlineCheck.Visibility = _service.Hidden ? Visibility.Hidden : Visibility.Visible;
            _hiddenCheck.Visibility = _service.Hidden ? Visibility.Visible : Visibility.Hidden;
            var symbols = new string(code.Where(char.IsLetterOrDigit).ToArray());
            _codeTail.Text = symbols.Length >= FriendRows.TagSymbols ? FriendRows.Tail(code) : "";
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

        /// <summary>The pencil's hover look: a filled box and a bright pencil while the pointer is over the name line or the
        /// keyboard moved the focus to it (<paramref name="force"/>: the renders).</summary>
        internal void PencilLit(bool force = false)
        {
            var lit = force || _nameButton.IsMouseOver || KeyboardFocus(_nameButton);
            if (lit) _pencilBox.SetResourceReference(Border.BackgroundProperty, "ControlFillColorSecondaryBrush");
            else _pencilBox.Background = Brushes.Transparent;
            _pencil.SetResourceReference(Control.ForegroundProperty, lit ? "TextFillColorPrimaryBrush" : "TextFillColorTertiaryBrush");
        }

        /// <summary>How long "Copied" stays.</summary>
        internal static readonly TimeSpan CopiedFor = TimeSpan.FromSeconds(1.5);

        /// <summary>Copy my friend code reads "Copied" with a check mark for a moment, then its own text again.</summary>
        internal void ShowCopied()
        {
            _copyIcon.Symbol = SymbolRegular.Checkmark16;
            _copyIcon.SetResourceReference(Control.ForegroundProperty, "AccentTextFillColorPrimaryBrush");
            _copyLabel.Text = L.T("Copied");
            _copiedBack?.Stop();
            _copiedBack = new System.Windows.Threading.DispatcherTimer { Interval = CopiedFor };
            _copiedBack.Tick += (_, _) => CopiedOver();
            _copiedBack.Start();
        }

        internal void CopiedOver()
        {
            _copiedBack?.Stop();
            _copiedBack = null;
            _copyIcon.Symbol = SymbolRegular.Copy16;
            _copyIcon.SetResourceReference(Control.ForegroundProperty, "TextFillColorSecondaryBrush");
            _copyLabel.Text = L.T("Copy my friend code");
        }

        /// <summary>Is "Copied" showing (tests)?</summary>
        internal bool CopiedShown => _copiedBack != null;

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
        private static Button Item(FrameworkElement lead, string label, FrameworkElement? right, Func<Task> click, string? tip) =>
            Item(lead, Text(12.5, "TextFillColorPrimaryBrush", text: label), right, click, tip);

        private static Button Item(FrameworkElement lead, TextBlock text, FrameworkElement? right, Func<Task> click, string? tip)
        {
            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(22) });
            grid.ColumnDefinitions.Add(new ColumnDefinition());
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            lead.HorizontalAlignment = HorizontalAlignment.Left;
            grid.Children.Add(lead);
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
                                      HorizontalAlignment = HorizontalAlignment.Stretch, HorizontalContentAlignment = HorizontalAlignment.Stretch, ToolTip = tip,
                                      Cursor = Cursors.Hand };
            button.Click += async (_, _) => await click();
            TrackKeyboardFocus(button);
            return button;
        }

        /// <summary>True while the button has the keyboard focus and got it from the keyboard (Tab, arrows), not from a click:
        /// only then a flat button shows the focus tint, so a clicked line does not stay grey.</summary>
        internal static readonly DependencyProperty KeyboardFocusProperty =
            DependencyProperty.RegisterAttached("KeyboardFocus", typeof(bool), typeof(ProfileCard), new PropertyMetadata(false));

        internal static bool KeyboardFocus(DependencyObject element) => (bool)element.GetValue(KeyboardFocusProperty);

        internal static void TrackKeyboardFocus(Button button)
        {
            button.GotKeyboardFocus += (_, _) => button.SetValue(KeyboardFocusProperty, InputManager.Current.MostRecentInputDevice is KeyboardDevice);
            button.LostKeyboardFocus += (_, _) => button.SetValue(KeyboardFocusProperty, false);
        }

        /// <summary>A button with no chrome but a tint while the pointer is over it or the keyboard moved the focus to it
        /// (<see cref="TrackKeyboardFocus"/>); <paramref name="tint"/> false: no tint at all (the name line lights its pencil).</summary>
        internal static ControlTemplate Flat(bool stretch, bool tint = true)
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
            foreach (var property in tint ? new[] { UIElement.IsMouseOverProperty, KeyboardFocusProperty } : Array.Empty<DependencyProperty>())
            {
                var trigger = new Trigger { Property = property, Value = true };
                trigger.Setters.Add(new Setter(Border.BackgroundProperty, new DynamicResourceExtension("SidebarItemHoverBrush"), "Bg"));
                template.Triggers.Add(trigger);
            }
            return template;
        }
    }
}
