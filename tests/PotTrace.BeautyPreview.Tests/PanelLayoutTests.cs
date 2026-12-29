using System.Runtime.ExceptionServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using PotTrace.BeautyPreview;

public class PanelLayoutTests
{
    [Fact]
    public void SignedTracksFillFromCenterAndShortViewsCanScroll()
    {
        Exception? failure = null;
        var thread = new Thread(() =>
        {
            try
            {
                var styles = (ResourceDictionary)Application.LoadComponent(
                    new Uri("/PotTrace.BeautyPreview;component/PanelStyles.xaml", UriKind.Relative));
                var slider = new Slider { Style = (Style)styles["Effect"] };
                var view = new ScrollViewer
                {
                    VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
                    Content = new StackPanel { Children = { slider, new Border { Height = 300 } } }
                };
                view.Resources[typeof(ScrollBar)] = styles["ToolScrollBar"];
                var size = new Size(320, 140);
                foreach (var value in new[] { 100, -75, 0, -100, 50 })
                {
                    slider.Value = value;
                    PreviewWindow.FillTrack(slider);
                    view.Measure(size);
                    view.Arrange(new Rect(size));
                    view.UpdateLayout();
                    Assert.True(view.ScrollableHeight > 0);
                    var fill = Assert.IsType<Border>(slider.Template.FindName("PART_SelectionRange", slider));
                    var track = Assert.IsType<Track>(slider.Template.FindName("PART_Track", slider));
                    double center = track.ActualWidth / 2;
                    double thumb = center + value * (center - track.Thumb.ActualWidth / 2) / 100;
                    Assert.InRange(Math.Abs(Canvas.GetLeft(fill) - Math.Min(center, thumb)), 0, 1);
                    Assert.InRange(Math.Abs(fill.ActualWidth - Math.Abs(thumb - center)), 0, 1);
                }
            }
            catch (Exception error) { failure = error; }
        });
        thread.SetApartmentState(ApartmentState.STA);
        thread.Start();
        Assert.True(thread.Join(TimeSpan.FromSeconds(15)));
        if (failure != null) ExceptionDispatchInfo.Capture(failure).Throw();
    }
}
