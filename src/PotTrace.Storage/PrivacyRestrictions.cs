using System.Security.Cryptography;
using System.Text.Json;
using PotTrace.Core;

namespace PotTrace.Storage;

internal enum Restriction { Private, Stopped, Deleted }
internal sealed record OpenRestriction(Guid Epoch,Restriction Level);

public sealed partial class PrivacyVault
{
    private static readonly IReadOnlyDictionary<Guid,OpenRestriction> EmptyRestrictions =
        new Dictionary<Guid,OpenRestriction>();
    internal IReadOnlyDictionary<Guid,OpenRestriction> Restrictions => state.Restrictions ?? EmptyRestrictions;

    internal void Restrict(Guid instance,OpenRestriction? next,SealedUpdate? permanent=null)
    {
        Check();
        var restrictions=new Dictionary<Guid,OpenRestriction>(Restrictions);
        if (next==null) restrictions.Remove(instance);
        else
        {
            if (restrictions.TryGetValue(instance,out var prior) && prior.Epoch==next.Epoch && prior.Level>=next.Level)
                return;
            restrictions[instance]=next;
        }
        // Leave space for the binding's keys, cursors and DPAPI envelope.
        if (restrictions.Count>400) throw new InvalidOperationException("Too many unresolved playback restrictions.");
        var tail=state.Tail;
        if (permanent!=null)
        {
            // The live restriction expires when the player switches movies.
            // Persist the owner's per-session choice in the same commit, even
            // if a crash prevents the final playback observation.
            var bytes=JsonSerializer.SerializeToUtf8Bytes(permanent);
            try { tail=Inbox.Append(tail,state.WriterSeed,bytes); }
            finally { CryptographicOperations.ZeroMemory(bytes); }
        }
        Save(state with { Restrictions=restrictions,Tail=tail });
    }
}

public sealed partial class PrivacyService
{
    private void LoadRestrictions()
    {
        foreach (var (id,rule) in vault.Restrictions)
        {
            privateOpens[id]=rule.Epoch;
            if (rule.Level>=Restriction.Stopped) blocked[id]=rule.Epoch;
            if (rule.Level==Restriction.Deleted) deleted[id]=rule.Epoch;
        }
    }

    private void Restrict(LiveSession live,Restriction level)
    {
        var id=live.Now.Instance;
        var epoch=live.Now.Session.MediaEpoch;
        var choice=level==Restriction.Private
            ? new SealedUpdate(Guid.NewGuid(),policy.Revision,EngineUpdate.Empty,
                new() { [live.Now.Session.SessionId]=new(null,true,false) },null)
            : null;
        vault.Restrict(id,new(epoch,level),choice);
        privateOpens[id]=epoch;
        current[id]=live with { Private=true, Permit=null, Now=live.Now with { MayPublish=false } };
        if (level==Restriction.Private) return;
        blocked[id]=epoch;
        if (level==Restriction.Deleted) deleted[id]=epoch;
        StopRequested?.Invoke(id,epoch);
        Close(id);
    }
}
