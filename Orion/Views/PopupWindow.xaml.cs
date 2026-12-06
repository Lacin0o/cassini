using Microsoft.UI.Xaml;
using System;
using System.Collections.Generic;

namespace Orion
{
    /// <summary>
    /// Thin popup-window shell.  Created when a page calls window.open(...)
    /// with explicit window features (width/height).  The actual UI lives in
    /// PopupWindowContent (UserControl) so x:Bind works.
    ///
    /// Popups intentionally bypass the tab system: their navigation history
    /// is NOT persisted to the db (no AddHistoryEntry calls), and they are
    /// NOT stored in the tab-groups table (no CreateTab call).  That matches
    /// Chrome/Firefox popup semantics — popups close with their opener and
    /// have no trace after the session.
    /// </summary>
    public sealed partial class PopupWindow : Window
    {
        private static readonly List<PopupWindow> _allPopups = [];

        internal PopupWindowContent Content_ => PopupContent;

        /// <param name="isPrivate">Opened from a private window: the popup
        /// already shares that window's in-memory session (the engine gives
        /// popups their opener's); this only marks it with the private icon.</param>
        public PopupWindow(int width, int height, bool showLocationBar, bool isPrivate = false)
        {
            InitializeComponent();
            PopupContent.ShowLocationBar = showLocationBar;
            PopupContent.ParentWindow = this;

            ExtendsContentIntoTitleBar = true;
            SetTitleBar(PopupContent.TitleBarElementRef);
            Utils.SetOrionWindowIcon(this, isPrivate);
            AltMenuBeepSuppressor.Attach(this);
            MaximizedClientAreaFix.Attach(this);

            if (width > 0 && height > 0)
            {
                IntPtr hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
                AppWindow.Resize(PopupContent.ComputeOuterSize(width, height, hwnd));
            }

            _allPopups.Add(this);
            Closed += (_, _) => _allPopups.Remove(this);
        }

        /// <summary>Closes every live popup window (used on global exit).</summary>
        internal static void CloseAll()
        {
            foreach (PopupWindow w in _allPopups.ToArray())
                w.Close();
        }
    }
}
