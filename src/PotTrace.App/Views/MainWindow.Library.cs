using System.IO;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using PotTrace.Storage;
using MenuItem = System.Windows.Controls.MenuItem;

namespace PotTrace.App.Views;

public partial class MainWindow
{
    private void MovieMenuOpened(object sender, RoutedEventArgs e)
    {
        int count = Movies.SelectedItems.Count;
        FavoriteItem.Header=L.T(Movies.SelectedItem is MovieRow { Favorite:true }?"取消收藏影片":"收藏影片");
        foreach (var item in Movies.ContextMenu.Items.OfType<MenuItem>())
            item.IsEnabled = Equals(item.Tag, "multiple") ? count > 0 : count == 1;
    }

    private void MoviesRightButtonDown(object sender, MouseButtonEventArgs e)
    {
        if (e.OriginalSource is not DependencyObject element ||
            ItemsControl.ContainerFromElement(Movies, element) is not DataGridRow row) return;
        if (!row.IsSelected)
        {
            Movies.SelectedItems.Clear();
            row.IsSelected = true;
        }
        // Let the menu act on the existing selection without DataGrid reducing it to one row.
        e.Handled = true;
        Movies.ContextMenu.PlacementTarget = row;
        Movies.ContextMenu.Placement = System.Windows.Controls.Primitives.PlacementMode.MousePoint;
        Movies.ContextMenu.IsOpen = true;
    }

    private async void MoviesKeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key != Key.F2 || Movies.SelectedItems.Count != 1) return;
        e.Handled = true;
        await Run(() => EditLibraryAsync(RenameMovieAsync));
    }

    private async void RenameClick(object sender, RoutedEventArgs e) =>
        await Run(() => EditLibraryAsync(RenameMovieAsync));

    private async Task RenameMovieAsync()
    {
        if (Movies.SelectedItems.Count != 1 || Movies.SelectedItem is not MovieRow row) return;
        var sources = await library.GetSourcesAsync(new HistoryFilter(MovieKey: row.MovieKey), default);
        var primary = sources.FirstOrDefault(s => s.IsPrimary) ?? sources.FirstOrDefault();
        if (primary is null) return;
        string original = Path.GetFileName(primary.Path);
        if (sources.Count > 1) original += L.F($"（另有 {sources.Count - 1} 个来源）");
        var dialog = new RenameMovieWindow(row.FileName, original) { Owner = this };
        if (dialog.ShowDialog() != true) return;
        await library.RenameAsync(row.MovieKey, dialog.DisplayName, default);
        requestedMovie = row.MovieKey;
    }

    private async void ResetNameClick(object sender, RoutedEventArgs e)
    {
        if (Movies.SelectedItems.Count != 1 || Movies.SelectedItem is not MovieRow row) return;
        await Run(() => EditLibraryAsync(async () =>
        {
            await library.RenameAsync(row.MovieKey, null, default);
            requestedMovie = row.MovieKey;
        }));
    }

    private async void ManageClick(object sender, RoutedEventArgs e)
    {
        var keys = Movies.SelectedItems.Cast<MovieRow>().Select(x => x.MovieKey).ToHashSet();
        if (keys.Count == 0) return;
        await Run(() => EditLibraryAsync(async () =>
        {
            var sources = await Task.Run(() => library.GetSourcesAsync(new HistoryFilter(), default));
            var selection = sources.Where(x => keys.Contains(x.MovieKey)).Select(x => x.SourceId).ToArray();
            var dialog = new MovieManagerWindow(library, sources, selection) { Owner = this };
            if (dialog.ShowDialog() == true) requestedMovie = dialog.ResultMovieKey;
        }));
    }

    private async Task EditLibraryAsync(Func<Task> edit)
    {
        if (libraryDialogOpen) return;
        libraryDialogOpen = true;
        try { await edit(); }
        finally { libraryDialogOpen = false; }
        if (requestedMovie is not null) await RefreshAsync();
    }
}
