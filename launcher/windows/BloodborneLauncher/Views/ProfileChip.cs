using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Shapes;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online.Friends;
using Wpf.Ui.Controls;
using Button = System.Windows.Controls.Button;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views
{
    /// <summary>
    /// The profile chip at the right end of the tab row, where the people button was (user, 10 Dec 2026: option B; then "no
    /// profile pictures"; the mockups in work/renders/profile/). One button: the status dot and the name, then the people icon
    /// with the friends online and a dot while a request waits. A click (or Ctrl+Shift+F) opens the friends column with the
    /// card at its top; with the online features off, the chip is the name alone and opens the card by itself. Where the
    /// whole chip does not fit beside the tab strip (<see cref="ProfileName.FitsFull"/>), the name goes: the status dot and
    /// the friends part stay (without the online features: the name, cut shorter).
    /// </summary>
    public sealed class ProfileChip : Button
    {
        private const double NameWidth = 100, ShortNameWidth = 64;
        private readonly Ellipse _dot = new() { Width = 8, Height = 8, Margin = new Thickness(0, 1, 7, 0), VerticalAlignment = VerticalAlignment.Center };
        private readonly TextBlock _name = new() { FontSize = 12.5, VerticalAlignment = VerticalAlignment.Center,
                                                   MaxWidth = NameWidth, TextTrimming = TextTrimming.CharacterEllipsis, FlowDirection = FlowDirection.LeftToRight };
        private readonly Rectangle _divider = new() { Width = 1, Height = 16, Margin = new Thickness(10, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        private readonly StackPanel _people = new() { Orientation = Orientation.Horizontal, Margin = new Thickness(10, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        private readonly TextBlock _count = new() { FontSize = 12, Margin = new Thickness(5, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        private readonly Ellipse _requestDot = new() { Width = 6, Height = 6, Margin = new Thickness(5, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
        private readonly StackPanel _row = new() { Orientation = Orientation.Horizontal };
        private bool _friends, _compact;

        public ProfileChip()
        {
            Height = 32;
            Focusable = true;
            Template = ChipTemplate();
            SetResourceReference(BackgroundProperty, "TitleButtonBrush");
            SetResourceReference(BorderBrushProperty, "GlassPaneStrokeBrush");
            BorderThickness = new Thickness(1);
            _name.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");
            _divider.SetResourceReference(Shape.FillProperty, "GlassPaneStrokeBrush");
            var people = new SymbolIcon { Symbol = SymbolRegular.People24, FontSize = 15, VerticalAlignment = VerticalAlignment.Center };
            people.SetResourceReference(Control.ForegroundProperty, "TextFillColorSecondaryBrush");
            _count.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");
            _requestDot.SetResourceReference(Shape.FillProperty, "AccentTextFillColorPrimaryBrush");
            _people.Children.Add(people);
            _people.Children.Add(_count);
            _people.Children.Add(_requestDot);
            _row.Children.Add(_dot);
            _row.Children.Add(_name);
            _row.Children.Add(_divider);
            _row.Children.Add(_people);
            Content = _row;
            Parts();  // MainWindow.SyncProfile fills it once the settings are read
        }

        /// <summary>The own status dot: connecting (warning), Appear offline (grey), Online (green); none without friends.</summary>
        public static string? DotBrush(FriendsService? service) =>
            service == null ? null : !service.Connected ? "WarningTextBrush" : service.Hidden ? "TextFillColorTertiaryBrush" : "PresenceOnlineBrush";

        /// <summary>friends: the friends column exists (online features on); dot: the own status brush (<see cref="DotBrush"/>).</summary>
        public void Show(string name, string? dot, bool friends, int online, bool requests)
        {
            _friends = friends;
            _name.Text = name;
            if (dot != null) _dot.SetResourceReference(Shape.FillProperty, dot);
            _dot.Tag = dot;
            _count.Text = online.ToString();
            _count.Visibility = online > 0 ? Visibility.Visible : Visibility.Collapsed;
            _requestDot.Visibility = requests ? Visibility.Visible : Visibility.Collapsed;
            ToolTip = friends ? name + "\n" + L.T("Your name, status and friends (Ctrl+Shift+F)") : name + "\n" + L.T("Your name: click to change it");
            Parts();
        }

        /// <summary>The name goes (a narrow window): the status dot and the friends part stay.</summary>
        public bool Compact
        {
            get => _compact;
            set
            {
                if (_compact == value) return;
                _compact = value;
                Parts();
            }
        }

        private void Parts()
        {
            _dot.Visibility = _dot.Tag is string ? Visibility.Visible : Visibility.Collapsed;
            var nameShown = !_compact || !_friends;  // without friends the name is all the chip has: it is cut shorter instead
            _name.Visibility = nameShown ? Visibility.Visible : Visibility.Collapsed;
            _name.MaxWidth = _compact ? ShortNameWidth : NameWidth;
            _dot.Margin = new Thickness(0, 1, nameShown ? 7 : 0, 0);
            var people = _friends ? Visibility.Visible : Visibility.Collapsed;
            _divider.Visibility = _friends && nameShown ? Visibility.Visible : Visibility.Collapsed;
            _people.Visibility = people;
            _people.Margin = new Thickness(nameShown ? 10 : 7, 0, 0, 0);
            Padding = new Thickness(_dot.Tag is string ? 11 : 12, 0, 12, 0);
        }

        /// <summary>The width the whole chip wants (name and friends), whether or not it is compact now.</summary>
        public double FullWidth()
        {
            var was = _compact;
            _compact = false;
            Parts();
            Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            var width = DesiredSize.Width;
            _compact = was;
            Parts();
            Measure(new Size(double.PositiveInfinity, double.PositiveInfinity));
            return width;
        }

        /// <summary>A pill with the title buttons' fill, a hover / focus tint over it.</summary>
        private static ControlTemplate ChipTemplate()
        {
            var template = new ControlTemplate(typeof(Button));
            var border = new FrameworkElementFactory(typeof(Border), "Bg");
            border.SetValue(Border.CornerRadiusProperty, new CornerRadius(16));
            border.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(BackgroundProperty));
            border.SetValue(Border.BorderBrushProperty, new TemplateBindingExtension(BorderBrushProperty));
            border.SetValue(Border.BorderThicknessProperty, new TemplateBindingExtension(BorderThicknessProperty));
            var grid = new FrameworkElementFactory(typeof(Grid));
            var tint = new FrameworkElementFactory(typeof(Border), "Tint");
            tint.SetValue(Border.CornerRadiusProperty, new CornerRadius(15));
            tint.SetValue(Border.BackgroundProperty, new SolidColorBrush(Color.FromArgb(0x1A, 0xFF, 0xFF, 0xFF)));
            tint.SetValue(UIElement.OpacityProperty, 0.0);
            grid.AppendChild(tint);
            var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
            presenter.SetValue(FrameworkElement.MarginProperty, new TemplateBindingExtension(PaddingProperty));
            presenter.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
            grid.AppendChild(presenter);
            border.AppendChild(grid);
            template.VisualTree = border;
            foreach (var property in new[] { IsMouseOverProperty, IsKeyboardFocusedProperty })
            {
                var trigger = new Trigger { Property = property, Value = true };
                trigger.Setters.Add(new Setter(UIElement.OpacityProperty, 1.0, "Tint"));
                template.Triggers.Add(trigger);
            }
            return template;
        }
    }

    /// <summary>A card hung under the chip, right edges in line, with a small arrow under the chip's middle: the card while the
    /// online features are off. It lives in a layer over the page (MainWindow's ProfileLayer).</summary>
    public sealed class ProfileHang : StackPanel
    {
        private readonly Path _arrow;
        public Border Card { get; }

        public ProfileHang(UIElement content, double width, bool accent, Thickness? padding = null)
        {
            VerticalAlignment = VerticalAlignment.Top;
            HorizontalAlignment = HorizontalAlignment.Right;
            _arrow = new Path { Data = Geometry.Parse("M0,7 L7,0 L14,7"), Width = 14, Height = 7, HorizontalAlignment = HorizontalAlignment.Right };
            _arrow.SetResourceReference(Shape.FillProperty, "DialogBackgroundBrush");
            _arrow.SetResourceReference(Shape.StrokeProperty, accent ? "AccentTextFillColorPrimaryBrush" : "DialogStrokeBrush");
            Card = new Border
            {
                Width = width, CornerRadius = new CornerRadius(8), BorderThickness = new Thickness(1), Padding = padding ?? new Thickness(14), Child = content,
                Effect = new DropShadowEffect { BlurRadius = 18, ShadowDepth = 4, Opacity = 0.45, Color = Colors.Black },
            };
            Card.SetResourceReference(Border.BackgroundProperty, "DialogBackgroundBrush");
            Card.SetResourceReference(Border.BorderBrushProperty, accent ? "AccentTextFillColorPrimaryBrush" : "DialogStrokeBrush");
            Children.Add(_arrow);
            Children.Add(Card);
        }

        /// <summary>Puts the card under the anchor (both measured in the layer the card is in).</summary>
        public void Place(FrameworkElement anchor, FrameworkElement layer)
        {
            if (anchor.Visibility != Visibility.Visible || anchor.ActualWidth == 0) return;
            Rect at;
            try { at = anchor.TransformToVisual(layer).TransformBounds(new Rect(anchor.RenderSize)); }
            catch (InvalidOperationException) { return; }  // not in the same window (yet)
            Margin = new Thickness(0, at.Bottom + 4, Math.Max(0, layer.ActualWidth - at.Right), 0);
            _arrow.Margin = new Thickness(0, 0, Math.Max(10, at.Width / 2 - 7), -1);
        }

        /// <summary>The card alone under the chip (the online features off): the name editor and a line on friends.</summary>
        public static ProfileHang Alone(out ProfileCard card)
        {
            card = new ProfileCard(null, null, null);
            return new ProfileHang(card, 300, accent: false, new Thickness(0, 0, 0, 4));
        }
    }
}
