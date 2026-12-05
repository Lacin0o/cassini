using Microsoft.UI.Content;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Controls;

namespace Orion
{
    /// <summary>
    /// The WinUI TitleBar with its content stretched across the free space,
    /// and with the toolbar buttons of the right header next to the caption
    /// buttons:
    ///
    /// - The template keeps a 48 px drag region (TitleBarMinDragRegionWidth)
    ///   between the right header and the caption buttons; it is narrowed to
    ///   <see cref="RightDragRegionWidth"/>. The gap between the left header
    ///   and the content stays a drag region too.
    /// - TitleBar sizes the padding column under the caption buttons with
    ///   AppWindowTitleBar.RightInset, which is in physical pixels, as if it
    ///   were in effective pixels; at 125% scaling that leaves a quarter of
    ///   the caption buttons' width empty. The padding is set back to the
    ///   buttons' width whenever TitleBar updates it.
    /// </summary>
    public class StretchTitleBar : TitleBar
    {
        /// <summary>Width of the drag region left of the caption buttons.</summary>
        public double RightDragRegionWidth { get; set; } = 12;

        private ColumnDefinition? _rightPaddingColumn;
        private long _rightPaddingToken;
        private bool _correctingPadding;

        protected override void OnApplyTemplate()
        {
            base.OnApplyTemplate();
            if (GetTemplateChild("PART_ContentPresenter") is ContentPresenter cp)
                cp.HorizontalAlignment = HorizontalAlignment.Stretch;

            _rightPaddingColumn?.UnregisterPropertyChangedCallback(ColumnDefinition.WidthProperty, _rightPaddingToken);
            _rightPaddingColumn = null;

            if (GetTemplateChild("PART_LayoutRoot") is not Grid layoutRoot
                || GetTemplateChild("RightPaddingColumn") is not ColumnDefinition rightPadding)
            {
                return;
            }

            // The drag region column sits right before the padding column.
            int paddingIndex = layoutRoot.ColumnDefinitions.IndexOf(rightPadding);
            if (paddingIndex > 0)
            {
                ColumnDefinition dragColumn = layoutRoot.ColumnDefinitions[paddingIndex - 1];
                if (dragColumn.Width.IsAbsolute)
                    dragColumn.Width = new GridLength(RightDragRegionWidth);
            }

            _rightPaddingColumn = rightPadding;
            _rightPaddingToken = rightPadding.RegisterPropertyChangedCallback(
                ColumnDefinition.WidthProperty, (_, _) => CorrectRightPadding());
            CorrectRightPadding();
        }

        private void CorrectRightPadding()
        {
            if (_correctingPadding || _rightPaddingColumn is null || XamlRoot is null)
                return;
            if (FlowDirection != FlowDirection.LeftToRight)
                return;

            ContentIslandEnvironment? environment = XamlRoot.ContentIslandEnvironment;
            if (environment is null)
                return;
            var appWindow = AppWindow.GetFromWindowId(environment.AppWindowId);
            if (appWindow is null)
                return;

            double scale = XamlRoot.RasterizationScale;
            if (scale <= 0)
                return;
            double width = appWindow.TitleBar.RightInset / scale;
            if (System.Math.Abs(_rightPaddingColumn.Width.Value - width) < 0.5)
                return;

            _correctingPadding = true;
            try
            {
                _rightPaddingColumn.Width = new GridLength(width);
            }
            finally
            {
                _correctingPadding = false;
            }
        }
    }
}
