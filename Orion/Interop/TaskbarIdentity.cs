using Microsoft.UI.Xaml;
using System;
using System.Linq;
using System.Runtime.InteropServices;

namespace Orion
{
    /// <summary>
    /// Gives a window its own taskbar identity through the shell's
    /// System.AppUserModel window properties. Every window of the exe would
    /// otherwise share one taskbar button showing the violet app icon (or the
    /// pinned shortcut's), whatever icon the window itself has:
    /// <list type="bullet">
    /// <item>WebKit profiles run as their own process of the same exe; a
    /// per-profile AppUserModelID gives their windows their own button, and
    /// the relaunch properties make a pinned button reopen that profile with
    /// the turquoise icon.</item>
    /// <item>Private windows get a button of their own with the night icon.
    /// It cannot be pinned: a pinned private button would have nothing to
    /// reopen.</item>
    /// </list>
    /// </summary>
    internal static class TaskbarIdentity
    {
        private static readonly Guid AppUserModelProperties = new("9F4C2855-9F79-4B39-A8D0-E1D42DE1D5F3");
        private const uint RelaunchCommandId = 2;
        private const uint RelaunchIconResourceId = 3;
        private const uint RelaunchDisplayNameResourceId = 4;
        private const uint AppUserModelIdId = 5;
        private const uint PreventPinningId = 9;

        private const ushort VT_EMPTY = 0;
        private const ushort VT_BOOL = 11;
        private const ushort VT_LPWSTR = 31;

        /// <summary>
        /// Puts the window into this WebKit profile's own taskbar group.
        /// Safe to call more than once; failures are ignored.
        /// </summary>
        public static void ApplyWebKitProfile(Window window, string iconPath)
        {
            try
            {
                string? exe = Environment.ProcessPath;
                if (exe is null)
                    return;

                long profileId = OrionBackend.GetCurrentProfileId();
                string profileName = OrionBackend.GetProfiles()
                    .FirstOrDefault(p => p.Id == profileId)?.Name ?? string.Empty;
                string displayName = string.IsNullOrWhiteSpace(profileName)
                    ? "Cassini (WebKit)"
                    : $"Cassini – {profileName}";

                // Relaunch details first, the ID last, so the shell picks
                // them up together when it regroups the window.
                Apply(window,
                    (RelaunchCommandId, $"\"{exe}\" --profile={profileId}"),
                    (RelaunchIconResourceId, $"{iconPath},0"),
                    (RelaunchDisplayNameResourceId, displayName),
                    (AppUserModelIdId, $"Kagi.Cassini.WebKit.Profile{profileId}"));
            }
            catch (Exception ex)
            {
                OrionBackend.LogWarning($"Taskbar identity not set: {ex.Message}");
            }
        }

        /// <summary>
        /// Puts a private window into this profile's private taskbar group,
        /// which cannot be pinned. Safe to call more than once; failures are
        /// ignored.
        /// </summary>
        public static void ApplyPrivate(Window window, string iconPath)
        {
            try
            {
                long profileId = OrionBackend.GetCurrentProfileId();
                Apply(window,
                    (PreventPinningId, true),
                    (RelaunchIconResourceId, $"{iconPath},0"),
                    (AppUserModelIdId, $"Kagi.Cassini.Private.Profile{profileId}"));
            }
            catch (Exception ex)
            {
                OrionBackend.LogWarning($"Taskbar identity not set: {ex.Message}");
            }
        }

        private static void Apply(Window window, params (uint Id, object? Value)[] properties)
        {
            IntPtr hwnd = WinRT.Interop.WindowNative.GetWindowHandle(window);
            SetProperties(hwnd, properties);
            window.Closed -= OnWindowClosed;
            window.Closed += OnWindowClosed;
        }

        // The shell asks windows to clear these before they are destroyed.
        private static void OnWindowClosed(object sender, WindowEventArgs args)
        {
            try
            {
                if (sender is not Window window)
                    return;
                IntPtr hwnd = WinRT.Interop.WindowNative.GetWindowHandle(window);
                SetProperties(hwnd,
                    (AppUserModelIdId, null),
                    (RelaunchCommandId, null),
                    (RelaunchIconResourceId, null),
                    (RelaunchDisplayNameResourceId, null),
                    (PreventPinningId, null));
            }
            catch
            {
                // The window is going away anyway.
            }
        }

        /// <summary>Values: string (VT_LPWSTR), bool (VT_BOOL) or null (clears).</summary>
        private static void SetProperties(IntPtr hwnd, params (uint Id, object? Value)[] properties)
        {
            Guid iid = typeof(IPropertyStore).GUID;
            Marshal.ThrowExceptionForHR(SHGetPropertyStoreForWindow(hwnd, ref iid, out IPropertyStore store));
            try
            {
                foreach ((uint id, object? value) in properties)
                {
                    var key = new PropertyKey { FormatId = AppUserModelProperties, PropertyId = id };
                    PropVariant variant = value switch
                    {
                        string text => new PropVariant { VarType = VT_LPWSTR, Pointer = Marshal.StringToCoTaskMemUni(text) },
                        // VARIANT_BOOL lives in the union's first two bytes: -1 is true.
                        bool flag => new PropVariant { VarType = VT_BOOL, Pointer = flag ? 0xFFFF : 0 },
                        _ => new PropVariant { VarType = VT_EMPTY },
                    };
                    try
                    {
                        Marshal.ThrowExceptionForHR(store.SetValue(ref key, ref variant));
                    }
                    finally
                    {
                        if (variant.VarType == VT_LPWSTR && variant.Pointer != IntPtr.Zero)
                            Marshal.FreeCoTaskMem(variant.Pointer);
                    }
                }
                Marshal.ThrowExceptionForHR(store.Commit());
            }
            finally
            {
                _ = Marshal.ReleaseComObject(store);
            }
        }

        [StructLayout(LayoutKind.Sequential)]
        private struct PropertyKey
        {
            public Guid FormatId;
            public uint PropertyId;
        }

        // PROPVARIANT: a 16-bit type tag, three reserved words, then a union
        // two pointers wide (24 bytes on x64).
#pragma warning disable CS0169, IDE0051 // reserved and union-tail fields exist only for the layout
        [StructLayout(LayoutKind.Sequential)]
        private struct PropVariant
        {
            public ushort VarType;
            private readonly ushort _reserved1;
            private readonly ushort _reserved2;
            private readonly ushort _reserved3;
            public IntPtr Pointer;
            private readonly IntPtr _unionTail;
        }
#pragma warning restore CS0169, IDE0051

        [ComImport]
        [Guid("886D8EEB-8CF2-4446-8D02-CDBA1DBDCF99")]
        [InterfaceType(ComInterfaceType.InterfaceIsIUnknown)]
        private interface IPropertyStore
        {
            [PreserveSig] int GetCount(out uint count);
            [PreserveSig] int GetAt(uint index, out PropertyKey key);
            [PreserveSig] int GetValue(ref PropertyKey key, out PropVariant value);
            [PreserveSig] int SetValue(ref PropertyKey key, ref PropVariant value);
            [PreserveSig] int Commit();
        }

        [DllImport("shell32.dll")]
        private static extern int SHGetPropertyStoreForWindow(IntPtr hwnd, ref Guid riid, out IPropertyStore propertyStore);
    }
}
