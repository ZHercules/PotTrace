using Microsoft.Data.Sqlite;
namespace PotTrace.Storage;

public sealed class Database(string path)
{
    public string Path {get;}=path;
    internal SemaphoreSlim WriteGate {get;}=new(1,1);
    internal SqliteConnection Open()
    {
        var c=new SqliteConnection(new SqliteConnectionStringBuilder {DataSource=Path,ForeignKeys=true,DefaultTimeout=3}.ToString());
        c.Open();
        c.CreateFunction<string,string>("path_key",path=>path.ToUpperInvariant(),isDeterministic:true);
        c.CreateFunction<string,string,bool>("name_contains", (name,search)=>name.Contains(search,StringComparison.OrdinalIgnoreCase),isDeterministic:true);
        return c;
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
        return db;
    }
    // Rehearse the entire migration in a private SQLite snapshot, including WAL.
    // The source is opened read-only. No writer, settings or live checkpoint is started.
    public static async Task<int> CheckUpgradeAsync(string path,CancellationToken ct)
    {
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
    internal static void BackupTo(SqliteConnection source,string path)
    {
        using var target=new SqliteConnection(new SqliteConnectionStringBuilder{DataSource=path,Pooling=false}.ToString());
        target.Open();source.BackupDatabase(target);
    }
    internal static async Task MigrateAsync(SqliteConnection c,int version,CancellationToken ct)
    {
        c.CreateFunction<string,string>("path_key",path=>path.ToUpperInvariant(),isDeterministic:true);
        c.CreateFunction<string,string>("original_name",System.IO.Path.GetFileName,isDeterministic:true);
        using var tx=c.BeginTransaction();
        if(version==0)await Run("001_initial.sql");
        await Run("002_movie_library.sql");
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
