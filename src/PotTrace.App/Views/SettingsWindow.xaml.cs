using System.Windows;
using PotTrace.Core;
namespace PotTrace.App.Views;
public partial class SettingsWindow:Window
{
    private readonly App host;
    public SettingsWindow(App host)
    {
        this.host=host;
        InitializeComponent();
        WindowSizing.Fit(this);
        CaptureEnabled.IsChecked=host.Settings.Enabled;
        Mode.SelectedIndex=(int)host.Settings.Mode;
        Exclusions.Text=string.Join(Environment.NewLine,host.Settings.ExcludedDirectories??[]);
    }

    private async void SaveClick(object sender,RoutedEventArgs e)
    {
        try
        {
            await host.SaveSettingsAsync(host.Settings with {
                Enabled=CaptureEnabled.IsChecked==true,
                RecordingPaused=host.Settings.Enabled && host.Settings.RecordingPaused,
                Mode=(CaptureMode)Mode.SelectedIndex,
                ExcludedDirectories=Exclusions.Text.Split(['\r','\n'],StringSplitOptions.RemoveEmptyEntries|StringSplitOptions.TrimEntries)
            });
            DialogResult=true;
        }
        catch(Exception ex){System.Windows.MessageBox.Show(this,ex.Message,L.T("设置未保存"));}
    }
}
