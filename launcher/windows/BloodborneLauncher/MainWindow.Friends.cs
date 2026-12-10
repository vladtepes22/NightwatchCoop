using System.Windows;
using System.Windows.Media.Animation;
using BloodborneLauncher.Core.Online.Friends;
using BloodborneLauncher.Views;

namespace BloodborneLauncher
{
    /// <summary>The launcher window's friends parts (friends.md D): the profile chip at the right end of the tab row, the column that
    /// slides out from the right edge over any page (Ctrl+Shift+F, Esc closes), and the invite pop-up's layer.</summary>
    public partial class MainWindow
    {
        private FriendsController? _friends;
        private bool _friendsInit;

        private void InitFriends()
        {
            _friendsInit = true;
            InitProfile();
            SyncFriends();
            Closed += (_, _) => { _friends?.Shutdown(); _friends = null; };
            // Test aid for windowed looks: BB_FRIENDS_OPEN=1 opens the column once the window is up.
            if (Environment.GetEnvironmentVariable("BB_FRIENDS_OPEN") == "1")
                ContentRendered += (_, _) => ShowFriends(true);
        }

        /// <summary>The friends features follow the "Online features" switch at run time (SyncOnlineFeatures sets the transport
        /// factory): on, the toggle and the column are there; off, they go and the transport closes.</summary>
        internal void SyncFriends()
        {
            if (!_friendsInit) return;
            if (FriendsController.Available && _friends == null)
            {
                _friends = FriendsController.Create(this);
                if (_friends == null) return;
                FriendsHost.Child = _friends.Column;
                InviteLayer.Children.Add(_friends.Popup);
                FriendsChanged();
            }
            else if (!FriendsController.Available && _friends != null)
            {
                ShowFriends(false);
                var gone = _friends;
                _friends = null;
                gone.Shutdown();
                FriendsHost.Child = null;
                InviteLayer.Children.Remove(gone.Popup);
                SyncProfile();
            }
        }

        /// <summary>The friends column exists (the online features are on).</summary>
        internal bool FriendsAvailable => _friends != null;

        /// <summary>Opens or closes the friends column (a short slide from the right edge).</summary>
        public void ShowFriends(bool open)
        {
            if (_friends == null) return;
            if (open) { CloseProfileCard(); HideProfileHint(); }
            if (!open)
            {
                FriendsHost.Visibility = Visibility.Collapsed;
                InviteLayer.Margin = new Thickness(0);
                return;
            }
            _friends.Column.Refresh();
            FriendsHost.Visibility = Visibility.Visible;
            InviteLayer.Margin = new Thickness(0, 0, FriendsColumn.ColumnWidth, 0);  // the invite pop-up beside the column, not over it
            var slide = new DoubleAnimation(FriendsColumn.ColumnWidth, 0, TimeSpan.FromMilliseconds(160))
            {
                EasingFunction = new CubicEase { EasingMode = EasingMode.EaseOut },
            };
            FriendsSlide.BeginAnimation(System.Windows.Media.TranslateTransform.XProperty, slide);
            Dispatcher.BeginInvoke(() => _friends.Column.MoveFocus(new System.Windows.Input.TraversalRequest(System.Windows.Input.FocusNavigationDirection.First)),
                System.Windows.Threading.DispatcherPriority.Input);
        }

        /// <summary>The chip's count of friends online, its dot while a request waits, and the own status dot.</summary>
        internal void FriendsChanged() => SyncProfile();

        /// <summary>The launcher back in front (a click on an invite's Windows notification).</summary>
        internal void BringToFront()
        {
            if (!IsVisible) Show();
            if (WindowState == WindowState.Minimized) WindowState = WindowState.Normal;
            Activate();
        }

        /// <summary>The Play page for a friend's join, shown (made the first time).</summary>
        internal PlayPage FriendsPlayPage()
        {
            Show("seamless");
            return (PlayPage)PageOf(typeof(PlayPage));
        }

        /// <summary>The Play page when it was made already (its party codes are refreshed after "New party code").</summary>
        internal PlayPage? FriendsPlayPageIfMade() => _pages.TryGetValue(typeof(PlayPage), out var page) ? page as PlayPage : null;
    }
}
