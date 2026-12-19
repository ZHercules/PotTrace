namespace PotTrace.App.Views;

using PotTrace.App.Controls;
using PotTrace.App.Services;
using PotTrace.Contracts;
using PotTrace.Core;
using PotTrace.Storage;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Threading;

public sealed partial class PrivacyWindow
{
    private TemporaryPlayback? temporary;
    private DispatcherTimer? timingPoll;

    private void EndTemporaryTiming()
    {
        timingPoll?.Stop();
        timingPoll = null;
        temporary?.Dispose();
        temporary = null;
    }

    private void Playback()
    {
        if (access is not { } current) return;
        var player = Options("选择窗口", -1);
        var body = new ContentControl();
        var numbers = new Dictionary<Guid, int>();
        Guid? chosen = null;
        bool loading = false, changing = false, showHeat = false;
        long request = 0;
        PrivacyNow? active = null;
        IReadOnlyList<PrivacyNow> windows = [];
        Guid[] ids = [];

        void Change()
        {
            if (active == null) return;
            var target = active;
            void Set(bool stop)
            {
                Dismiss();
                _ = OwnerAction(a =>
                {
                    if (stop) a.StopRecording(target.Instance, target.Session.SessionId);
                    else a.KeepPrivate(target.Instance, target.Session.SessionId);
                }, () =>
                {
                    // Invalidate any earlier query still returning this session.
                    request++;
                    loading = false;
                    if (stop)
                    {
                        windows = windows.Where(x => x.Session.SessionId != target.Session.SessionId).ToArray();
                        Draw();
                    }
                    Refresh();
                    Notify(stop ? "本次已停记，重新打开影片后沿用当前规则。" : "本次仅本人记录");
                });
            }
            Dialog(Stack(Heading("本次记录方式"),
                Note("只影响这个窗口。停记保留已保存的部分，换片或重新打开影片后沿用当前规则。"),
                Command("本次不记录", () => Set(true)), Command("本次仅本人记录", () => Set(false)),
                Command("取消", () => Dismiss())), 460);
        }

        var change = Command("本次记录方式", () => { });
        var explanation = Note("位置和倍速来自播放器，统计值以已确认记录为准。");
        explanation.Visibility = Visibility.Collapsed;
        change.Visibility = Visibility.Collapsed;
        ShowPage(Layout(Card(Scroll(body), 24),
            SectionBar("本次播放", OwnerHome, player, Command("统计预览", () => Preview(Playback))),
            Gap(Bar(explanation, change), 10)), OwnerHome);
        long id = generation;
        change.Click += (_, _) => Change();
        player.SelectionChanged += (_, _) =>
        {
            if (changing || player.SelectedIndex < 0 || player.SelectedIndex >= ids.Length) return;
            EndTemporaryTiming();
            chosen = ids[player.SelectedIndex];
            showHeat = false;
            Draw();
        };

        bool Eligible(Guid instance) => id == generation && access == current && !current.Revoked &&
            chosen == instance && active == null && IsVisible && WindowState != WindowState.Minimized &&
            app.IsMpv && app.Settings.Enabled && !service.Paused && !service.AnyTimingBlock(instance) &&
            app.ConnectedPlayers.Contains(instance);

        void Start(Guid instance, long token)
        {
            if (temporary != null || !Eligible(instance)) return;
            var timer = TemporaryPlayback.Start(instance, token);
            if (timer == null) { Draw(); return; }
            temporary = timer;
            timingPoll = new DispatcherTimer(TimeSpan.FromMilliseconds(40), DispatcherPriority.Normal, (_, _) =>
            {
                if (temporary != timer) return;
                if (Eligible(instance) && timer.Poll()) return;
                EndTemporaryTiming();
                Draw();
            }, Dispatcher);
            Draw();
        }

        void Draw()
        {
            if (id != generation || access != current || current.Revoked) return;
            var next = windows.FirstOrDefault(x => x.Instance == chosen);
            if (active?.Session.SessionId != next?.Session.SessionId) showHeat = false;
            active = next;
            explanation.Visibility = active == null ? Visibility.Collapsed : Visibility.Visible;
            change.Visibility = active == null || active.Waiting ? Visibility.Collapsed : Visibility.Visible;
            FrameworkElement Metric(string title, string value)
            {
                var label = Stack(Note(title), Text(value, 26, strong: true));
                label.Margin = new Thickness(0, 8, 18, 17);
                return label;
            }
            if (temporary != null && (chosen == null || !Eligible(chosen.Value) || !temporary.Poll()))
                EndTemporaryTiming();
            if (temporary is { } timer)
            {
                var values = new UniformGrid { Rows = 1 };
                values.Children.Add(Metric("从开启计时起", TimeText(timer.ElapsedMs)));
                values.Children.Add(Metric("播放状态时长", TimeText(timer.PlayingMs)));
                values.Children.Add(Metric("暂停状态时长", TimeText(timer.PausedMs)));
                body.Content = Stack(Heading("本次未记录 · 临时计时中"), Gap(values, 17),
                    Note("仅累计已确认的状态，缓冲和等待不计入播放或暂停。"),
                    Row(Command("停止并清空", () => { if (temporary == timer) { EndTemporaryTiming(); Draw(); } })));
                return;
            }
            if (active == null)
            {
                var instance = chosen.GetValueOrDefault();
                var token = Eligible(instance) ? TemporaryPlayback.Offer(instance) : 0;
                body.Content = Stack(Heading("本次播放"), Note(ids.Length == 0 ?
                    (app.IsMpv ? "等待 mpv 连接" : "等待 PotPlayer 连接") : chosen == null ? "请选择窗口" :
                    chosen != null && !ids.Contains(instance) ? "当前窗口已结束或不再记录。" : "本次未记录"),
                    token == 0 ? null : Row(Command("开始临时计时", () => Start(instance, token)), Note("从现在开始，离开即清空")));
                return;
            }
            var session = active.Session;
            var sample = active.Latest;
            bool detailed = session.Mode == CaptureMode.Detailed;
            var qualified = detailed && session.IsValid ? active.Segments.Where(x => x.PlayedMs > 5000).ToArray() : [];
            var state = active.Waiting ? "等待重连" : sample.Quality == ObservationQuality.Gap ? "状态待确认" : sample.State switch
            {
                PlaybackState.Playing => "播放中", PlaybackState.Paused => "已暂停",
                PlaybackState.Buffering => "缓冲中", _ => "状态待确认"
            };
            var info = session.IsValid ? L.T("本次已计入") : L.F($"已停留 {session.StayMs / 1000d:F1} 秒，超过 10 秒后计入");
            var stats = new UniformGrid { Rows = 1 };
            stats.Children.Add(Metric("已确认停留", TimeText(session.StayMs)));
            stats.Children.Add(Metric("实际播放", TimeText(session.PlayedMs)));
            if (detailed) stats.Children.Add(Metric("合格片段", qualified.Length.ToString()));
            stats.Children.Add(Metric("当前速率", sample.Rate is double rate ? (sample.RateIsEstimated ? "≈ " : "") + $"{rate:0.0#}×" : "—"));
            var progress = new ProgressBar
            {
                Maximum = Math.Max(1, sample.DurationMs ?? 0), Value = Math.Max(0, sample.PositionMs ?? 0),
                Height = 10, Margin = new Thickness(3, 10, 3, 24), IsHitTestVisible = false
            };
            progress.SetResourceReference(ForegroundProperty, "AccentBrush");
            progress.SetResourceReference(BackgroundProperty, "WindowBrush");
            var segments = Table("本次片段");
            Column(segments, "影片区间", "Range");
            Column(segments, "实际播放", "Played");
            Column(segments, "状态", "Status");
            segments.Height = 180;
            segments.ItemsSource = qualified.Select(x => new
            {
                Range = $"{TimeText(x.StartMs)}  –  {TimeText(x.EndMs)}",
                Played = TimeText(x.PlayedMs), Status = x.EndReason == "Playing" ? L.T("播放中") : x.EndReason
            }).ToArray();
            var chart = new HeatLineChart { Height = 160 };
            if (detailed && showHeat) chart.SetHeat(HeatmapBuilder.Build(qualified));
            body.Content = Stack(
                Bar(Heading("本次播放"), Accent(state)),
                Row(Note(detailed ? "详细采集" : "精简采集"), Text(info, 13),
                    Note(active.MayPublish ? "结束后按规则判断" : "仅本人可见")),
                Gap(stats, 17),
                Bar(Heading("影片位置"), Note($"{TimeText(sample.PositionMs)}   /   {TimeText(sample.DurationMs)}")),
                sample.DurationMs > 0 && sample.PositionMs != null ? progress : null,
                detailed ? Stack(Bar(Heading("本次片段"),
                    Link(showHeat ? "收起热度" : "查看本次热度", () => { showHeat = !showHeat; Draw(); })),
                    showHeat ? chart : null, segments) : null, Hint(L.T("访客看不到进行中的记录。")));
        }

        async void Refresh()
        {
            if (id != generation || loading || modal != null) return;
            loading = true;
            var sequence = ++request;
            try
            {
                var snapshot = await Task.Run(current.Current);
                if (id != generation || access != current || sequence != request || current.Revoked) return;
                var players = snapshot.Select(x => x.Instance).Union(app.ConnectedPlayers).ToArray();
                foreach (var instance in players) numbers.TryAdd(instance, numbers.Count + 1);
                var sorted = players.OrderBy(x => numbers[x]).ToArray();
                if (chosen == null && sorted.Length == 1 && numbers.Count == 1) chosen = sorted[0];
                if (!ids.SequenceEqual(sorted))
                {
                    changing = true;
                    ids = sorted;
                    player.ItemsSource = ids.Select(x => L.F($"窗口 {numbers[x]}")).ToArray();
                    player.SelectedIndex = Array.FindIndex(ids, x => x == chosen);
                    changing = false;
                }
                player.Visibility = numbers.Count > 1 ? Visibility.Visible : Visibility.Collapsed;
                windows = snapshot;
                Draw();
            }
            catch
            {
                if (id == generation && sequence == request)
                {
                    EndTemporaryTiming();
                    windows = [];
                    active = null;
                    explanation.Visibility = Visibility.Collapsed;
                    change.Visibility = Visibility.Collapsed;
                    body.Content = Note("状态待确认");
                }
            }
            finally { if (sequence == request) loading = false; }
        }
        refreshNow = Refresh;
        Refresh();
    }
}
