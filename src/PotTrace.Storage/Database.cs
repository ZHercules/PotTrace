using Microsoft.Data.Sqlite;
using System.Runtime.CompilerServices;
using System.Security.Cryptography;
namespace PotTrace.Storage;

public sealed class Database
{
    private static readonly ConditionalWeakTable<SqliteConnection, object> Encrypted = new();
    private readonly byte[]? key;
    private readonly HashSet<SqliteConnection> connections = [];
    private readonly bool create;
    private bool closed;
    public Database(string path) { Path=path;create=true; }
    public Database(string path, byte[] key) : this(path,key,true) { }
    internal Database(string path, byte[] key, bool create)
    {
        if (key.Length != 32) throw new ArgumentException("Expected a 256-bit database key.", nameof(key));
        Path=path;
        this.key=key.ToArray();
        this.create=create;
    }

    public string Path {get;}
    internal SemaphoreSlim WriteGate {get;}=new(1,1);

    internal void Revoke()
    {
        lock(connections)
        {
            closed=true;
            if(key is not null) CryptographicOperations.ZeroMemory(key);
            foreach(var active in connections.ToArray()) active.Dispose();
            connections.Clear();
        }
    }

    internal SqliteConnection Open()
    {
        ObjectDisposedException.ThrowIf(closed,this);
        if(key is null && System.IO.Path.GetFileName(Path).Equals("pottrace.db",StringComparison.OrdinalIgnoreCase)
            && PrivacyVault.Exists(System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(Path))!))
            throw new InvalidOperationException("Protected history cannot be opened as a legacy database.");
        var c=new SqliteConnection(new SqliteConnectionStringBuilder {
            DataSource=Path,ForeignKeys=key is null ? true : null,DefaultTimeout=3,Pooling=key is null,
            RecursiveTriggers=true, // REPLACE must also account for the displaced session.
            Mode=create ? SqliteOpenMode.ReadWriteCreate : SqliteOpenMode.ReadWrite
        }.ToString());
        try
        {
            c.Open();
            if(key is not null)
            {
                lock(connections)
                {
                    ObjectDisposedException.ThrowIf(closed,this);
                    ConfigureCipher(c,key);
                    connections.Add(c);
                    c.StateChange+=(_,change)=>
                    {
                        if(change.CurrentState==System.Data.ConnectionState.Closed)
                            lock(connections) connections.Remove(c);
                    };
                }
            }
            c.CreateFunction<string,string>("path_key",path=>path.ToUpperInvariant(),isDeterministic:true);
            c.CreateFunction<string,string,bool>("name_contains", (name,search)=>name.Contains(search,StringComparison.OrdinalIgnoreCase),isDeterministic:true);
            return c;
        }
        catch { c.Dispose();throw; }
    }

    private static void ConfigureCipher(SqliteConnection c, byte[] key)
    {
        // Pass a raw random key via sqlite3_key. Never put it in a connection string or SQL.
        Span<byte> raw=stackalloc byte[67];
        try
        {
            raw[0]=(byte)'x';
            raw[1]=raw[^1]=(byte)'\'';
            if(!Convert.TryToHexString(key,raw[2..^1],out int written) || written!=64
                || SQLitePCL.raw.sqlite3_key(c.Handle!,raw)!=SQLitePCL.raw.SQLITE_OK)
                throw new CryptographicException("Cannot set database key.");
        }
        finally { CryptographicOperations.ZeroMemory(raw); }
        using var version=Command(c,null,"PRAGMA cipher_version");
        if(version.ExecuteScalar() is not string {Length:>0})
            throw new CryptographicException("SQLCipher is required.");
        using var configure=Command(c,null,"PRAGMA temp_store=MEMORY; PRAGMA foreign_keys=ON; PRAGMA synchronous=FULL;");
        configure.ExecuteNonQuery();
        using var check=Command(c,null,"PRAGMA temp_store");
        if(check.ExecuteScalar() is not 2L)throw new CryptographicException("In-memory temporary storage is required.");
        Encrypted.Add(c,new object());
    }
    public static async Task<Database> CreateAsync(string path)
    {
        Directory.CreateDirectory(System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(path))!);
        var db=new Database(path);
        using var c=db.Open();
        using var tables=Command(c,null,"SELECT count(*) FROM sqlite_master WHERE type='table'");
        var empty=(long)(await tables.ExecuteScalarAsync())! == 0;
        int version=empty ? 0 : Version(c);
        if(version is not (0 or 1 or 2) || (!empty && version==0))throw new InvalidDataException("Unsupported history schema");
        if(version==1)
        {
            BackupTo(c,path+".before-v2-"+Guid.NewGuid().ToString("N"));
            await BackupService.ValidateSchemaAsync(c,version,default);
        }
        using(var wal=Command(c,null,"PRAGMA journal_mode=WAL"))await wal.ExecuteNonQueryAsync();
        if(version<2)await MigrateAsync(c,version,default);
        else RecordLibrary.Install(c);
        return db;
    }
    // Rehearse the entire migration in a private SQLite snapshot, including WAL.
    // The source is opened read-only. No writer, settings or live checkpoint is started.
    public static async Task<int> CheckUpgradeAsync(string path,CancellationToken ct)
    {
        if(PrivacyVault.Exists(System.IO.Path.GetDirectoryName(System.IO.Path.GetFullPath(path))!))
            throw new InvalidDataException("Protected history requires a compatible host.");
        var options=new SqliteConnectionStringBuilder {DataSource=path, Mode=SqliteOpenMode.ReadOnly,
            Pooling=false,DefaultTimeout=3};
        using var source=new SqliteConnection(options.ToString());
        await source.OpenAsync(ct);
        int version=Version(source);
        if(version is not (1 or 2))throw new InvalidDataException("Unsupported history schema");
        if(version==2)
        {
            await BackupService.ValidateSchemaAsync(source,version,ct);
            return version;
        }
        using var staged=new SqliteConnection("Data Source=;Pooling=False;Foreign Keys=True");
        await staged.OpenAsync(ct);
        source.BackupDatabase(staged);
        await BackupService.ValidateSchemaAsync(staged,version,ct);
        await MigrateAsync(staged,version,ct);
        await BackupService.ValidateSchemaAsync(staged,2,ct);
        return version;
    }

    internal static int Version(SqliteConnection c)
    {
        using var cmd=Command(c,null,"SELECT max(Version) FROM SchemaVersion");
        return Convert.ToInt32(cmd.ExecuteScalar());
    }
    internal static void BackupTo(SqliteConnection source,string path,CancellationToken stop=default)
    {
        if(Encrypted.TryGetValue(source,out _))
            throw new InvalidOperationException("Protected history requires an encrypted backup.");
        DiskSpace.Require(source.DataSource);
        DiskSpace.Require(path,DiskSpace.Size(source));
        var staged=path+"."+Guid.NewGuid().ToString("N")+".part";
        try
        {
            using(var target=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=staged,Pooling=false}.ToString()))
            {
                target.Open();
                using var copy=SQLitePCL.raw.sqlite3_backup_init(target.Handle,"main",source.Handle,"main");
                if (copy.IsInvalid) throw new IOException("Cannot start backup.");
                while(true)
                {
                    stop.ThrowIfCancellationRequested();
                    DiskSpace.Require(source.DataSource);
                    DiskSpace.Require(path);
                    int code=SQLitePCL.raw.sqlite3_backup_step(copy,128);
                    if(code==SQLitePCL.raw.SQLITE_DONE)break;
                    if(code!=SQLitePCL.raw.SQLITE_OK)throw new IOException("Incomplete backup.");
                }
            }
            stop.ThrowIfCancellationRequested();
            DiskSpace.Require(path);
            stop.ThrowIfCancellationRequested();
            File.Move(staged,path,true);
        }
        finally { File.Delete(staged); }
    }
    internal static async Task MigrateAsync(SqliteConnection c,int version,CancellationToken ct)
    {
        c.CreateFunction<string,string>("path_key",path=>path.ToUpperInvariant(),isDeterministic:true);
        c.CreateFunction<string,string>("original_name",System.IO.Path.GetFileName,isDeterministic:true);
        using var tx=c.BeginTransaction();
        if(version==0)await Run("001_initial.sql");
        await Run("002_movie_library.sql");
        RecordLibrary.Install(c,tx);
        ct.ThrowIfCancellationRequested();
        tx.Commit();

        async Task Run(string name)
        {
            using var stream=typeof(Database).Assembly.GetManifestResourceStream("PotTrace.Storage.Migrations."+name)!;
            using var reader=new StreamReader(stream);
            using var cmd=Command(c,tx,await reader.ReadToEndAsync(ct));
            await cmd.ExecuteNonQueryAsync(ct);
        }
    }
    public async Task<string> IntegrityCheckAsync()
    {using var c=Open();using var cmd=c.CreateCommand();cmd.CommandText="PRAGMA integrity_check;";return (string)(await cmd.ExecuteScalarAsync())!;}
    internal static SqliteCommand Command(SqliteConnection c,SqliteTransaction? tx,string sql,params (string Name,object? Value)[] args)
    {
        var cmd=c.CreateCommand();cmd.Transaction=tx;cmd.CommandText=sql;
        foreach(var (name,value) in args)cmd.Parameters.AddWithValue(name,value??DBNull.Value);
        return cmd;
    }
}
