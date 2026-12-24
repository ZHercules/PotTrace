using System.Security.Cryptography;
using System.Text.Json;
using Microsoft.Data.Sqlite;

namespace PotTrace.Storage;

public sealed partial class PrivacyService
{
    private bool unavailable;
    internal long PublicationVersion { get; private set; }

    private static bool Recoverable(Exception e) => e is IOException or UnauthorizedAccessException
        or InvalidDataException or CryptographicException or SqliteException or JsonException or InvalidOperationException
        or ArgumentException or FormatException or OperationCanceledException or System.ComponentModel.Win32Exception;

    private void RecoverPublication()
    {
        if (policy.Options.Hidden) return;
        try { PublicationLedger.Read(root,vault,policy.Revision); unavailable=false; }
        catch (Exception e) when (Recoverable(e)) { unavailable=true; }
    }

    private void Publish(PrivacyMovie row,VisibleFields fields)
    {
        // An automatic merge may remove fields from a guest alias without
        // issuing a new policy revision. Invalidate outstanding snapshots.
        PublicationVersion++;
        try
        {
            var permit=PublicationLedger.Prepare(root,vault,policy.Revision,row,fields);
            try
            {
                if (isolated)
                {
                    using var worker=new PrivacyWorker(root);
                    worker.Call<bool>(Operation.Publish,permit);
                }
                else PublicationLedger.Publish(root,permit);
                PublicationLedger.Read(root,vault,policy.Revision);
                unavailable=false;
            }
            finally { CryptographicOperations.ZeroMemory(permit.Key); }
        }
        catch (Exception e) when (Recoverable(e)) { unavailable=true; }
        GuestChanged?.Invoke();
    }

    private void Reconcile(PrivacyAccess lease,PrivacyArchive archive)
    {
        if (policy.Options.Hidden) return;
        var history=archive.AuthorizationHistory();
        var preferences=GrantPreferences(archive);
        var grants=history.Select(x=>x.Grant).OfType<PrivacyGrant>().ToArray();
        var sessions=history.ToDictionary(x=>x.Session.SessionId,x=>x.Session);
        var rows=grants.Select(g=>PublicHistory.Project(sessions[g.SessionId],g,
            g.Fields.HasFlag(VisibleFields.Details) ? archive.Segments(g.SessionId) : [])).ToArray();
        try
        {
            if (PublicationLedger.Matches(root,vault,policy.Revision,rows,lease.Owner,preferences.GroupLimits))
            {
                if (unavailable) { unavailable=false; GuestChanged?.Invoke(); }
                return;
            }
        }
        catch (Exception e) when (Recoverable(e)) { /* Rebuild from owner data alone. */ }
        unavailable=true;
        GuestChanged?.Invoke();
        try
        {
            var visible=PublicHistory.Summarize(rows.Select(row=>PublicHistory.Restrict(row,preferences.GroupLimits)));
            Commit(lease,preferences,policy.Paused,CurrentGrants(history),visible);
        }
        catch (Exception e) when (Recoverable(e)) { unavailable=true; }
    }
}
