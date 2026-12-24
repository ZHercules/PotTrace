namespace PotTrace.Core;

public readonly record struct WallSlice(long From, long To, DateOnly Date, TimeSpan Start, TimeSpan Offset);

public static class PlaybackClock
{
    // Keep each midnight and offset transition as a hard boundary. In a fall-back hour
    // the preceding strip ends at the old wall clock and the new strip starts at the new clock.
    public static IEnumerable<WallSlice> WallSlices(SegmentRecord segment, TimeZoneInfo zone)
    {
        for (var utc = segment.StartedUtc.ToUniversalTime(); utc < segment.EndedUtc;)
        {
            var local = TimeZoneInfo.ConvertTime(utc, zone);
            var midnight = local.Date.AddDays(1);
            long end = Math.Min(segment.EndedUtc.UtcTicks, new DateTimeOffset(midnight, local.Offset).UtcTicks);
            if (zone.GetUtcOffset(new DateTimeOffset(end - 1, TimeSpan.Zero)) != local.Offset)
            {
                long lo = utc.UtcTicks, hi = end - 1;
                while (lo + 1 < hi)
                {
                    long mid = lo + (hi - lo) / 2;
                    if (zone.GetUtcOffset(new DateTimeOffset(mid, TimeSpan.Zero)) == local.Offset) lo = mid;
                    else hi = mid;
                }
                end = hi;
            }
            yield return new(utc.UtcTicks, end, DateOnly.FromDateTime(local.DateTime), local.TimeOfDay, local.Offset);
            utc = new(end, TimeSpan.Zero);
        }
    }
}
