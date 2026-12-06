using Microsoft.UI.Xaml;
using System;
using System.Runtime.InteropServices;

namespace Orion
{
    /// <summary>
    /// Keeps a maximized window's client area flush with the top of its
    /// monitor. With ExtendsContentIntoTitleBar, the Windows App SDK computes
    /// the client area itself (WM_NCCALCSIZE), and on a monitor whose DPI
    /// differs from the one the window came from it can leave the top edge
    /// short, so the light window frame shows as a line above the toolbar
    /// (seen on a 100% Full HD monitor next to a scaled laptop panel; Firefox
    /// hit the same with the SDK, Mozilla bug 1993474). After the SDK has
    /// computed the client area of a maximized window, its top is moved up to
    /// the monitor's work area.
    /// </summary>
    internal static class MaximizedClientAreaFix
    {
        private const uint WM_NCCALCSIZE = 0x0083;
        private const uint WM_NCDESTROY = 0x0082;
        private const uint SubclassId = 2;
        private const uint MONITOR_DEFAULTTONEAREST = 2;

        // Rooted for the process lifetime; shared by all subclassed windows.
        private static readonly Win32.SUBCLASSPROC _proc = SubclassProc;

        /// <summary>Subclasses a top-level window that extends into its title bar.</summary>
        public static void Attach(Window window)
        {
            IntPtr hwnd = WinRT.Interop.WindowNative.GetWindowHandle(window);
            if (!Win32.SetWindowSubclass(hwnd, _proc, SubclassId, 0))
                OrionBackend.LogError("MaximizedClientAreaFix: SetWindowSubclass failed");
        }

        private static int SubclassProc(IntPtr hwnd, uint msg, IntPtr wParam, IntPtr lParam,
            IntPtr uIdSubclass, uint dwRefData)
        {
            if (msg == WM_NCDESTROY)
            {
                _ = Win32.RemoveWindowSubclass(hwnd, _proc, SubclassId);
                return Win32.DefSubclassProc(hwnd, msg, wParam, lParam);
            }
            if (msg != WM_NCCALCSIZE || wParam == IntPtr.Zero || !IsZoomed(hwnd))
                return Win32.DefSubclassProc(hwnd, msg, wParam, lParam);

            // NCCALCSIZE_PARAMS.rgrc[0]: the proposed window rectangle on the
            // way in, the client rectangle once the SDK has handled it.
            RECT window = Marshal.PtrToStructure<RECT>(lParam);
            int result = Win32.DefSubclassProc(hwnd, msg, wParam, lParam);
            RECT client = Marshal.PtrToStructure<RECT>(lParam);

            IntPtr monitor = MonitorFromRect(ref window, MONITOR_DEFAULTTONEAREST);
            var info = new MONITORINFO { cbSize = (uint)Marshal.SizeOf<MONITORINFO>() };
            if (monitor == IntPtr.Zero || !GetMonitorInfoW(monitor, ref info))
                return result;

            if (client.Top > info.rcWork.Top)
            {
                OrionBackend.LogInfo($"MaximizedClientAreaFix: client top {client.Top} below work area top {info.rcWork.Top} (window top {window.Top}); moved up");
                client.Top = info.rcWork.Top;
                Marshal.StructureToPtr(client, lParam, false);
            }
            return result;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct RECT
        {
            public int Left;
            public int Top;
            public int Right;
            public int Bottom;
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct MONITORINFO
        {
            public uint cbSize;
            public RECT rcMonitor;
            public RECT rcWork;
            public uint dwFlags;
        }

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool IsZoomed(IntPtr hWnd);

        [DllImport("user32.dll")]
        private static extern IntPtr MonitorFromRect(ref RECT lprc, uint dwFlags);

        [DllImport("user32.dll")]
        [return: MarshalAs(UnmanagedType.Bool)]
        private static extern bool GetMonitorInfoW(IntPtr hMonitor, ref MONITORINFO lpmi);
    }
}
