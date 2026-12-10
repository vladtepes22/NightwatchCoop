using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using BloodborneLauncher.Core;
using BloodborneLauncher.Views;

namespace BloodborneLauncher
{
    /// <summary>The profile chip (user, 10 Dec 2026: option B with C's card; work/renders/profile/). A click or Ctrl+Shift+F
    /// opens the friends column, whose top is the player's card; with the online features off it opens the card alone under
    /// the chip (a click away or Esc closes it). Below the width where the chip meets the tab strip its name goes. The
    /// settings search finds the name ("name", "display name") and opens its editor (<see cref="EditName"/>).</summary>
    public partial class MainWindow
    {
        private ProfileHang? _profileCard;

        private void InitProfile()
        {
            ProfileCard.NameChanged += SyncProfile;
            Closed += (_, _) => ProfileCard.NameChanged -= SyncProfile;
            TabStrip.SizeChanged += (_, _) => FitProfile();
            PageFrame.SizeChanged += (_, _) => FitProfile();
            Profile.SizeChanged += (_, _) => PlaceProfileParts();
            ProfileLayer.SizeChanged += (_, _) => PlaceProfileParts();
            PreviewMouseDown += (_, e) =>
            {
                if (e.OriginalSource is not DependencyObject source) return;
                // A click away saves a name being edited (also where the click takes no keyboard focus) ...
                if (_friends?.Column.Card is { Editing: true } edited && !Within(edited, source)) edited.Commit();
                // ... and closes the card (the chip's own click toggles it).
                if (_profileCard == null || Within(_profileCard, source) || Within(Profile, source)) return;
                if (_profileCard.Card.Child is ProfileCard { Editing: true } card) card.Commit();
                CloseProfileCard();
            };
            SyncProfile();
        }

        /// <summary>The chip's name, status dot, friends online and request dot.</summary>
        internal void SyncProfile()
        {
            var name = SeamlessSettings.Name(Workspace.Current.Settings);
            var service = _friends?.Service;
            Profile.Show(name, ProfileChip.DotBrush(service), service != null,
                         service?.Friends.Count(f => f.Online) ?? 0, service?.Incoming.Count > 0);
            if (service != null) CloseProfileCard();  // the online features came on: the chip opens the column now
            else if (_profileCard?.Card.Child is ProfileCard card && !card.Editing) card.Refresh();
            FitProfile();
        }

        private void Profile_Click(object sender, RoutedEventArgs e) => ToggleProfile();

        /// <summary>The chip's click and Ctrl+Shift+F: the friends column, or the card alone without the online features.</summary>
        private void ToggleProfile()
        {
            if (_friends != null) { ShowFriends(FriendsHost.Visibility != Visibility.Visible); return; }
            if (_profileCard != null) { CloseProfileCard(); return; }
            _profileCard = ProfileHang.Alone(out var card);
            card.PreviewKeyDown += (_, e) =>
            {
                if (e.Key == Key.Escape && !card.Editing) { CloseProfileCard(); Profile.Focus(); e.Handled = true; }
            };
            ProfileLayer.Children.Add(_profileCard);
            PlaceProfileParts();
        }

        /// <summary>The settings search's "Your name": the column (or the card alone) open with the name as a field.</summary>
        internal void EditName()
        {
            if (_friends != null)
            {
                if (FriendsHost.Visibility != Visibility.Visible) ShowFriends(true);
                _friends.Column.Card.BeginEdit();
                return;
            }
            if (_profileCard == null) ToggleProfile();
            (_profileCard?.Card.Child as ProfileCard)?.BeginEdit();
        }

        /// <summary>The settings search's entry for the name (it is on no page): "Your name", also found as "display name".</summary>
        private SettingSearch.Place NamePlace()
        {
            _nameRow ??= ProfileCard.SearchRow();
            return new SettingSearch.Place(L.T("Profile"), null, EditName, new[] { _nameRow });
        }

        private SettingRow? _nameRow;

        private void CloseProfileCard()
        {
            if (_profileCard == null) return;
            ProfileLayer.Children.Remove(_profileCard);
            _profileCard = null;
        }

        private void PlaceProfileParts()
        {
            _profileCard?.Place(Profile, ProfileLayer);
        }

        private static bool Within(DependencyObject outer, DependencyObject source)
        {
            for (var at = source; at != null;
                 at = at is System.Windows.Media.Visual ? System.Windows.Media.VisualTreeHelper.GetParent(at) ?? LogicalTreeHelper.GetParent(at) : LogicalTreeHelper.GetParent(at))
                if (at == outer) return true;
            return false;
        }

        /// <summary>The whole chip where it fits right of the centred tab strip, else without the name (the status dot and
        /// the friends part).</summary>
        private void FitProfile()
        {
            if (PageFrame.ActualWidth <= 0 || TabStrip.ActualWidth <= 0) return;
            Profile.Compact = !ProfileName.FitsFull(PageFrame.ActualWidth, TabStrip.ActualWidth, Profile.FullWidth(), Profile.Margin.Right);
        }
    }
}
