using System.Windows;

namespace PotTrace.App.Views;

public partial class RenameMovieWindow : Window
{
    public string DisplayName => NameField.Text.Trim();

    public RenameMovieWindow(string currentName, string originalName)
    {
        InitializeComponent();
        Original.Text = originalName;
        NameField.Text = currentName;
        NameField.TextChanged += (_, _) => Save.IsEnabled = !string.IsNullOrWhiteSpace(NameField.Text);
        Loaded += (_, _) => { NameField.Focus(); NameField.SelectAll(); };
    }

    private void SaveClick(object sender, RoutedEventArgs args)
    {
        if (DisplayName.Length > 0) DialogResult = true;
    }
}
