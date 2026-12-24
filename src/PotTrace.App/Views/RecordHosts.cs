namespace PotTrace.App.Views;

using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Threading;
using static PrivacyWindow;
using PotTrace.Storage;

// The movie view and the session view each retain their own short-lived undo.
internal sealed class FavoriteNotice : ContentControl
{
    private readonly DispatcherTimer timer=new(){Interval=TimeSpan.FromSeconds(15)};
    internal FavoriteNotice()
    {
        timer.Tick+=(_,_)=>Clear();
        Unloaded+=(_,_)=>Clear();
    }

    internal void Clear()
    {
        timer.Stop();
        Content=null;
    }

    internal void Offer(RecordChange change,Action<RecordEdit> apply)
    {
        Clear();
        if(change.Undo is not {} undo)return;
        Content=Row(Note("已更新影片收藏"),
            Link("撤销",()=>{Clear();apply(undo);}));
        timer.Start();
    }

    internal static DataGridColumn Star<T>(Action<T> toggle) where T:class
    {
        return new RecordBrowser.ActionColumn(()=>
        {
            var star=Link("",()=>{});
            star.MinHeight=24;
            star.Padding=new Thickness(1);
            star.FontSize=18;
            star.SetBinding(ContentProperty,new Binding("Star"){Mode=BindingMode.OneTime});
            star.SetBinding(System.Windows.Automation.AutomationProperties.NameProperty,new Binding("StarName"){Mode=BindingMode.OneTime});
            star.Click+=(_,_)=>{if(star.DataContext is T movie)toggle(movie);};
            return star;
        }) {Width=40,CanUserSort=false};
    }
}

public sealed partial class PrivacyWindow
{
    private RecordWorkspace? records;
    private FavoriteNotice? favoriteNotice;
    private HashSet<string> stars=[];

    private void ToggleFavorite(string key)
    {
        var action=stars.Contains(key)?RecordAction.Unfavorite:RecordAction.Favorite;
        RecordChange? result=null;
        _=OwnerAction(current=>result=current.Edit(new(action,MovieKey:key)),()=>ReloadOwner(()=>
        {
            OwnerHome();
            favoriteNotice?.Offer(result!,undo=>_=OwnerAction(a=>a.Edit(undo),()=>ReloadOwner()));
        }));
    }

    // Most visibility changes need only a page and the selected IDs. The
    // whole-list editor remains available for global settings and drafts.
    private void BrowseVisibility()
    {
        if(access is not { Revoked:false } current)return;
        void Exit()
        {
            edits=null;
            ReloadOwner(()=>SettingsPage(0));
        }
        void Full()=>LoadForEditing(()=>SettingsPage(1));
        var view=new RecordWorkspace(current,new(),Exit,Pick,settings:settings,concealed:service.Concealed);
        ShowPage(Layout(view,SectionBar("可见历史",Exit,Command("完整清单与全部隐藏…",Full)),
            Note("勾选已结束的观看后，选择「调整可见范围」。保存前可核对访客看到的变化。")),view.Back);
        records=view;
    }

    private void BrowseRecords(string? movieKey=null,Guid? review=null,bool collection=false)
    {
        if(access is not { Revoked:false } current)return;
        var scope=OwnerFilter();
        var initial=new RecordFilter(MovieKey:movieKey,Search:movieKey==null?scope.Search:null,
            From:scope.OpenedFrom,To:scope.OpenedTo);
        var view=new RecordWorkspace(current,initial,()=>ReloadOwner(),Pick,settings:settings,concealed:service.Concealed);
        ShowPage(Layout(view,Gap(Bar(Row(Badge(),Text(L.T("本人视图"),18,strong:true)),LockButton()),bottom:8)),view.Back);
        records=view;
        if(collection)view.PrepareCollection();
        else if(review.HasValue)view.Review([review.Value]);
    }
}

public partial class MainWindow
{
    private RecordWorkspace? plainRecords;
    private readonly FavoriteNotice favoriteNotice=new();

    private void RecordsClick(object sender,RoutedEventArgs e)=>OpenRecords(filter);
    private void MovieRecordsClick(object sender,RoutedEventArgs e)
    {
        if(SelectedScope() is {} scope)OpenRecords(scope);
    }
    private void AddMovieToList(object sender,RoutedEventArgs e)
    {
        if(SelectedScope() is {} scope)OpenRecords(scope,collection:true);
    }
    private void DeleteClick(object sender,RoutedEventArgs e)
    {
        if(SelectedScope() is {} scope)OpenRecords(scope,true);
    }

    private void FavoriteClick(object sender,RoutedEventArgs e)
    {
        if(Movies.SelectedItems.Count==1 && Movies.SelectedItem is MovieRow row)ToggleMovie(row);
    }

    private void ToggleMovie(MovieRow row)=>EditFavorite(
        new(row.Favorite?RecordAction.Unfavorite:RecordAction.Favorite,MovieKey:row.MovieKey));

    private void EditFavorite(RecordEdit edit)
    {
        if(host.Privacy!=null || plainRecords!=null)return;
        favoriteNotice.Clear();
        _=Run(async ()=>
        {
            var result=await Task.Run(()=>new RecordLibrary(host.Database).Edit(edit));
            await RefreshAsync();
            if(IsVisible && host.Privacy==null && plainRecords==null)favoriteNotice.Offer(result,EditFavorite);
        });
    }

    private void OpenRecords(HistoryFilter scope,bool review=false,bool collection=false)
    {
        if(host.Privacy!=null || plainRecords!=null || listPanel!=null || libraryDialogOpen)return;
        var initial=new RecordFilter(MovieKey:scope.MovieKey,SourceId:scope.SourceId,
            Search:scope.MovieKey==null?scope.Search:null,From:scope.OpenedFrom,To:scope.OpenedTo);
        var view=new RecordWorkspace(new RecordLibrary(host.Database),initial,CloseRecords,
            dialog=>dialog.ShowDialog(this)==true,new HistoryMaintenance(host.Database,host.Writer),repository)
            { Margin=new Thickness(16,10,16,12) };
        favoriteNotice.Clear();
        plainRecords=view;
        // Collapsing already removes the page from hit testing and keyboard
        // navigation. Toggling IsEnabled as well invalidates every movie cell.
        HistoryPage.Visibility=Visibility.Collapsed;
        backFromPanel=view.Back;
        Shell.Children.Add(view);
        if(collection)view.PrepareCollection();
        else if(review)view.ReviewMovie();
    }

    private void CloseRecords()
    {
        if(plainRecords is not {} view)return;
        plainRecords=null;
        backFromPanel=null;
        Shell.Children.Remove(view);
        view.Dispose();
        HistoryPage.Visibility=Visibility.Visible;
        Movies.Focus();
        _=Run(RefreshAsync);
    }
}
