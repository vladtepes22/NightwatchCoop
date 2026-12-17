using System.Windows;
using System.Windows.Controls;
using System.IO;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using BloodborneLauncher.Core;

namespace BloodborneLauncher.Views
{
    /// <summary>How the Discord status will look on a profile ("Playing" card), drawn from the same
    /// <see cref="DiscordPresence.Look"/> the launcher sends. The picture is the app's icon (the launcher's).</summary>
    public sealed class DiscordPreview : Border
    {
        private static readonly Brush Card = Frozen(Color.FromRgb(0x23, 0x24, 0x28));
        private static readonly Brush Muted = Frozen(Color.FromRgb(0xB5, 0xBA, 0xC1));
        private static readonly Brush Bright = Frozen(Color.FromRgb(0xF2, 0xF3, 0xF5));
        private static readonly Brush Green = Frozen(Color.FromRgb(0x3B, 0xA5, 0x5C));

        private readonly Image _picture = new() { Width = 72, Height = 72, Stretch = Stretch.UniformToFill };
        private readonly TextBlock _details = Line(Bright, 13), _state = Line(Bright, 13), _timer = Line(Green, 12);

        public DiscordPreview()
        {
            Background = Card;
            CornerRadius = new CornerRadius(8);
            Padding = new Thickness(14);
            Margin = new Thickness(0, 6, 0, 10);
            MaxWidth = 420;
            HorizontalAlignment = HorizontalAlignment.Left;
            var picture = new Border
            {
                Width = 72, Height = 72, CornerRadius = new CornerRadius(8), ClipToBounds = true, VerticalAlignment = VerticalAlignment.Top,
                Child = _picture,
            };
            var text = new StackPanel { Margin = new Thickness(14, 0, 0, 0), VerticalAlignment = VerticalAlignment.Center };
            text.Children.Add(new TextBlock { Text = DiscordPresence.AppName, Foreground = Bright, FontWeight = FontWeights.Bold, FontSize = 15 });
            text.Children.Add(_details);
            text.Children.Add(_state);
            text.Children.Add(_timer);
            var row = new DockPanel();
            DockPanel.SetDock(picture, Dock.Left);
            row.Children.Add(picture);
            row.Children.Add(text);
            var body = new StackPanel();
            body.Children.Add(new TextBlock { Text = L.T("Playing"), Foreground = Muted, FontSize = 12, FontWeight = FontWeights.SemiBold, Margin = new Thickness(0, 0, 0, 8) });
            body.Children.Add(row);
            Child = body;
        }

        public void Show(DiscordPresence.Look? look)
        {
            Visibility = look == null ? Visibility.Collapsed : Visibility.Visible;
            if (look == null) return;
            _picture.Source ??= Icon();
            Set(_details, look.Details);
            // Discord adds the party's size after the second line.
            Set(_state, look.PartyMax >= 2 ? $"{look.State} ({look.PartySize} of {look.PartyMax})".TrimStart() : look.State);
            _timer.Text = "\u25b6 1:16:04";
        }

        /// <summary>The launcher's icon at its largest (what the Nightwatcher app shows), from the icon file it carries.</summary>
        private static ImageSource? Icon()
        {
            if (AppIcon.Bytes("auto") is not { } bytes) return null;
            try
            {
                var decoder = BitmapDecoder.Create(new MemoryStream(bytes), BitmapCreateOptions.None, BitmapCacheOption.OnLoad);
                return decoder.Frames.OrderByDescending(f => f.PixelWidth).First();
            }
            catch (Exception) { return null; }
        }

        private static void Set(TextBlock block, string text)
        {
            block.Text = text;
            block.Visibility = text.Length >= 2 ? Visibility.Visible : Visibility.Collapsed;
        }

        private static TextBlock Line(Brush brush, double size) =>
            new() { Foreground = brush, FontSize = size, TextTrimming = TextTrimming.CharacterEllipsis, Margin = new Thickness(0, 2, 0, 0) };

        private static Brush Frozen(Color color)
        {
            var brush = new SolidColorBrush(color);
            brush.Freeze();
            return brush;
        }
    }
}
