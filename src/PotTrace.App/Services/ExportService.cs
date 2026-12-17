using System.IO;
using System.Text;
using System.Text.Json;
using PotTrace.Storage;
namespace PotTrace.App.Services;
public static class ExportService
{
    public static string Cell(string value)
    {if(value.Length>0 && "=+-@\t\r".Contains(value[0]))value="'"+value;return "\""+value.Replace("\"","\"\"")+"\"";}
    public static async Task ExportAsync(HistoryRepository repository,HistoryFilter filter,string path,bool json,CancellationToken ct)
    {
        var snapshot=await repository.GetSnapshotAsync(filter,ct);
        var sessions=snapshot.Sessions;
        if(json)
        {
            await File.WriteAllTextAsync(path,JsonSerializer.Serialize(new {RuleVersion=1,snapshot.Sources,snapshot.Sessions,snapshot.Segments,snapshot.Timeline},new JsonSerializerOptions{WriteIndented=true}),new UTF8Encoding(false),ct);
        }
        else
        {
            var names=snapshot.Sources.ToDictionary(source=>source.SourceId,source=>source.DisplayName);
            var csv=new StringBuilder(L.T("文件名,来源,打开时间,结束时间,实际播放毫秒,短片段毫秒,采集模式,影片显示名称\r\n"));
            foreach(var s in sessions)csv.AppendLine(string.Join(',',Cell(Path.GetFileName(s.SourcePath)),Cell(s.SourcePath),Cell(s.StartedUtc.ToString("O")),Cell(s.EndedUtc?.ToString("O")??""),s.PlayedMs,s.ShortPlayedMs,s.Mode,Cell(names[s.SourceId])));
            await File.WriteAllTextAsync(path,csv.ToString(),new UTF8Encoding(true),ct);
        }
    }
}
