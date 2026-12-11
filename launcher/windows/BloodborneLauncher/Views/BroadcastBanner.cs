using System.Windows;
using System.Windows.Automation;
using System.Windows.Controls;
using System.Windows.Media;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;
using Wpf.Ui.Controls;
using TextBlock = System.Windows.Controls.TextBlock;

namespace BloodborneLauncher.Views
{
    /// <summary>
    /// The owner's broadcast (PROTOCOL.md 12) as one quiet strip above the page, under the tab strip: an icon, the message as
    /// plain text (never interpreted: a link in it is text to read) and a small close button. "warning" draws the icon and the
    /// edge in the theme's warning colour. Collapsed (taking no room) while nothing is on show; <see cref="BroadcastBoard"/>
    /// decides what is.
    /// </summary>
    public sealed class BroadcastBanner : Border
    {
        private readonly SymbolIcon _icon = new() { FontSize = 16, Margin = new Thickness(0, 1, 10, 0), VerticalAlignment = VerticalAlignment.Top };
        private readonly TextBlock _text = new()
        {
            FontSize = 12.5, TextWrapping = TextWrapping.Wrap, TextTrimming = TextTrimming.None, VerticalAlignment = VerticalAlignment.Center,
            FlowDirection = FlowDirection.LeftToRight,
        };

        /// <summary>The close button was pressed.</summary>
        public event Action? DismissClicked;

        public BroadcastBanner()
        {
            MaxWidth = 760;
            Margin = new Thickness(16, 2, 16, 6);
            Padding = new Thickness(12, 7, 6, 7);
            CornerRadius = new CornerRadius(10);
            BorderThickness = new Thickness(1);
            HorizontalAlignment = HorizontalAlignment.Stretch;
            Visibility = Visibility.Collapsed;
            SetResourceReference(BackgroundProperty, "PillTrackBrush");
            _text.SetResourceReference(TextBlock.ForegroundProperty, "TextFillColorPrimaryBrush");

            var close = new Wpf.Ui.Controls.Button
            {
                Appearance = ControlAppearance.Transparent, Icon = new SymbolIcon { Symbol = SymbolRegular.Dismiss24, FontSize = 12 },
                Padding = new Thickness(6), Margin = new Thickness(8, 0, 0, 0), VerticalAlignment = VerticalAlignment.Top,
                MinWidth = 0, MinHeight = 0, ToolTip = L.T("Close"), Focusable = true,
            };
            AutomationProperties.SetName(close, L.T("Close"));
            close.Click += (_, _) => DismissClicked?.Invoke();

            var row = new Grid();
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.ColumnDefinitions.Add(new ColumnDefinition());
            row.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
            row.Children.Add(_icon);
            Grid.SetColumn(_text, 1);
            row.Children.Add(_text);
            Grid.SetColumn(close, 2);
            row.Children.Add(close);
            Child = row;
            Show(null);
        }

        /// <summary>Shows a broadcast, or collapses with null.</summary>
        public void Show(Broadcast? broadcast)
        {
            if (broadcast == null)
            {
                _text.Text = "";
                Visibility = Visibility.Collapsed;
                return;
            }
            var warning = broadcast.Level == BroadcastLevel.Warning;
            _text.Text = broadcast.Text;
            _icon.Symbol = warning ? SymbolRegular.Warning24 : SymbolRegular.Info24;
            _icon.SetResourceReference(Control.ForegroundProperty, warning ? "WarningTextBrush" : "AccentTextFillColorPrimaryBrush");
            SetResourceReference(BorderBrushProperty, warning ? "WarningTextBrush" : "GlassPaneStrokeBrush");
            Visibility = Visibility.Visible;
        }
    }
}
