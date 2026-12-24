using System.IO;
using PotTrace.App.Hosting;

namespace PotTrace.App.Tests;

public sealed class RuntimeDiagnosticsTests
{
    [Fact]
    public void DiagnosticsUseKnownCodesRotateAndStopBeforeProtectedStartup()
    {
        var dir=Directory.CreateTempSubdirectory("PotTrace-log-");
        try
        {
            var file=Path.Combine(dir.FullName,"diagnostics.log");
            var diagnostics=new RuntimeDiagnostics();
            var error=new IOException("DO_NOT_LOG.mp4");
            for (int i=0;i<5;i++)
            {
                File.WriteAllBytes(file,new byte[256*1024]);
                new RuntimeDiagnostics().Report(dir.FullName,error);
            }
            for (int i=0;i<25;i++) diagnostics.Report(dir.FullName,error);
            Assert.Equal(3,dir.GetFiles("diagnostics.log*").Length);
            Assert.InRange(File.ReadAllLines(file).Length,2,3);
            var previous=File.ReadAllText(file);
            Assert.DoesNotContain("DO_NOT_LOG",previous);
            File.WriteAllText(Path.Combine(dir.FullName,"privacy.enabled"),"PTC1");
            diagnostics.Report(dir.FullName,new InvalidDataException());
            Assert.Equal(previous,File.ReadAllText(file));
        }
        finally { dir.Delete(true); }
    }
}
