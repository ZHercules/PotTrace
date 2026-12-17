using System.ComponentModel;
using System.IO;
using PotTrace.App.Services;
using PotTrace.Storage;

namespace PotTrace.App.Views;

public partial class MovieManagerWindow
{
    private sealed class SourceRow(LibrarySource source, bool included) : INotifyPropertyChanged
    {
        private bool isIncluded = included;
        private string? fingerprint = source.Fingerprint;
        private SourceFileVersion? version;
        public LibrarySource Source { get; } = source;
        public event PropertyChangedEventHandler? PropertyChanged;
        public Guid Id => Source.SourceId;
        public bool Inspected { get; private set; }
        public bool Staged { get; private set; }
        public bool InspectionQueued { get; set; }
        public string? Fingerprint => version?.MatchesHistory == true ? fingerprint : null;
        public long? Length => version is { MatchesHistory: true } ? version.Length : null;
        public string FileName => Path.GetFileName(Source.Path);
        public string Label => $"{Source.Path}  [{Id.ToString()[..8]}]";
        public string Played => MainWindow.Duration(Source.PlayedMs);
        public string PrimaryMark => Source.IsPrimary ? L.T("是") : "";
        public string VersionText => version is { MatchesHistory: true }
            ? L.F($"{version.Length:N0} 字节 · {version.LastWriteUtc:yyyy-MM-dd HH:mm:ss.fffffff} UTC · {Id}")
            : Id.ToString();
        public string Availability => !Inspected ? L.T("待检查") : version switch
        {
            null => L.T("离线或不可读"),
            { MatchesHistory: false } => L.T("历史版本无法确认"),
            _ => L.T("可用")
        };
        public string VerificationText => Fingerprint is { } digest ? $"SHA-256 · {digest}"
            : Staged && version?.MatchesHistory == true ? L.T("校验未完成 · 未经验证") : L.T("未经验证");
        public bool Included
        {
            get => isIncluded;
            set
            {
                if (isIncluded == value) return;
                isIncluded = value;
                PropertyChanged?.Invoke(this, new(nameof(Included)));
            }
        }

        public void ApplyInspection(SourceFileVersion? observed)
        {
            version = observed;
            Inspected = true;
            if (observed?.MatchesHistory != true) fingerprint = null;
            PropertyChanged?.Invoke(this, new(string.Empty));
        }

        public void Stage(SourceFileVersion? observed, string? digest)
        {
            Staged = true;
            fingerprint = digest;
            ApplyInspection(observed);
        }
    }
}
