namespace BloodborneLauncher.Core
{
    /// <summary>When pages that show bbport.ini may be built again after the game changed it: never under the player's
    /// hands. A rebuild that has to wait is tried again until it may run.</summary>
    public static class PageRebuildRule
    {
        /// <param name="typing">A text field of the page has the focus (it would lose the caret and what is half typed).</param>
        /// <param name="capturing">A key or pad binding is being listened for.</param>
        /// <param name="holding">A drop-down or menu is open, or something is being dragged.</param>
        /// <param name="dialog">A dialog is open over the launcher; its answer goes to the page that asked.</param>
        public static bool MayRebuild(bool typing, bool capturing, bool holding, bool dialog) =>
            !(typing || capturing || holding || dialog);
    }
}
