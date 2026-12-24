using PotTrace.Core;
using System.ComponentModel;
using System.Diagnostics;

namespace PotTrace.App.Hosting;

public static class PlayerLifetime
{
    // Use the actual local pipe client. Neither a reported PID nor a
    // playback timestamp can prove which process owned the checkpoint.
    public static PlayerProcess? Identify(Process player)
    {
        try { return new(player.Id,player.StartTime.ToFileTimeUtc()); }
        catch(Exception error) when(error is InvalidOperationException or Win32Exception) { return null; }
    }

    public static bool ConfirmedExit(PlayerProcess owner)
    {
        if(owner.Id<=0 || owner.StartedFileTime<=0)return false;
        try
        {
            using var player=Process.GetProcessById(owner.Id);
            return player.HasExited || (Identify(player) is {} actual && actual!=owner);
        }
        catch(ArgumentException) { return true; } // No such PID.
        catch(Exception error) when(error is InvalidOperationException or Win32Exception) { return false; }
    }
}
