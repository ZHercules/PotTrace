using System.IO;
using System.Text;
using PotTrace.Storage;

namespace PotTrace.App.Hosting;

public sealed class RuntimeDiagnostics
{
    private readonly object gate=new();
    private readonly Dictionary<string,(long Minute,int Count)> seen=[];
    private const int Limit=256*1024;

    public void Report(string directory,Exception error)
    {
        if (!Path.IsPathFullyQualified(directory)) return;
        var code=error switch
        {
            UnauthorizedAccessException => "access",
            InvalidDataException => "format",
            IOException => "io",
            TimeoutException or OperationCanceledException => "timeout",
            _ => "host"
        };
        lock (gate)
        {
            try
            {
                // This also covers startup failures before a protected service
                // was assigned, including an unreadable or missing binding.
                if (PrivacyVault.Exists(directory)) return;
                var now=DateTimeOffset.UtcNow;
                long minute=now.ToUnixTimeSeconds()/60;
                var previous=seen.GetValueOrDefault(code);
                if (previous.Minute==minute)
                {
                    seen[code]=(minute,Math.Min(1_000_000,previous.Count+1));
                    return;
                }
                seen[code]=(minute,0);
                var line=FormattableString.Invariant($"{now:yyyy-MM-ddTHH:mm}Z host {code} suppressed={previous.Count}\n");
                var path=Path.Combine(directory,"diagnostics.log");
                if (File.Exists(path) && new FileInfo(path).Length+Encoding.UTF8.GetByteCount(line)>Limit)
                {
                    if (File.Exists(path+".1")) File.Move(path+".1",path+".2",true);
                    File.Move(path,path+".1",true);
                }
                File.AppendAllText(path,line);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException or InvalidDataException
                or System.Security.SecurityException or ArgumentException) { }
        }
    }
}
