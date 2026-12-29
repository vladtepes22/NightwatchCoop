using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using BloodborneLauncher.Core;

namespace BloodborneLauncher.Views
{
    /// <summary>What the player is doing on a page right now, for <see cref="PageRebuildRule"/>.</summary>
    public static class PageRebuild
    {
        public static bool MayRebuild(Window window, LauncherPage? page)
        {
            // Logical focus too: the keyboard focus is gone while another window (the game) is in front.
            var focus = Keyboard.FocusedElement as DependencyObject ?? FocusManager.GetFocusedElement(window) as DependencyObject;
            var typing = focus is TextBoxBase { IsReadOnly: false } or PasswordBox &&
                         page != null && focus is UIElement field && page.IsAncestorOf(field);
            var holding = Mouse.Captured != null ||
                          page != null && LauncherPage.Under(page).OfType<ComboBox>().Any(c => c.IsDropDownOpen);
            return PageRebuildRule.MayRebuild(typing, page?.Capturing == true, holding, ComponentDispatcher.IsThreadModal);
        }
    }
}
