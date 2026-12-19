using System.Runtime.InteropServices;

namespace PotTrace.App.Hosting;

// Calls are serialized by the host ingestion gate. Unbiased interrupt time
// excludes sleep, unlike UTC, and does not follow manual clock corrections.
public sealed class ReconnectionWindow(Func<long>? milliseconds = null)
{
    private readonly Func<long> clock = milliseconds ?? AwakeTime;
    private readonly Dictionary<Guid,long> deadlines = [];
    public bool Pending => deadlines.Count != 0;
    public void Freeze(Guid instance) => deadlines.TryAdd(instance,checked(clock()+15_000));
    public void Forget(Guid instance) => deadlines.Remove(instance);
    public bool IsWaiting(Guid instance) => deadlines.ContainsKey(instance);
    public Guid[] Expired()
    {
        long now=clock();
        return deadlines.Where(x=>now>=x.Value).Select(x=>x.Key).ToArray();
    }
    public Guid[] Instances => deadlines.Keys.ToArray();

    private static long AwakeTime() =>
        QueryUnbiasedInterruptTime(out var ticks) ? (long)(ticks/10_000) : Environment.TickCount64;
    [DllImport("kernel32.dll")]
    private static extern bool QueryUnbiasedInterruptTime(out ulong unbiasedTime);
}
