using System;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Linq;
using System.Collections.Generic;
using System.Runtime.InteropServices;

internal sealed class ConfigRecord {
    public string format, provider, title, created, digest;
    public Dictionary<string,string> enabled, tracked;
}
internal sealed class ConfigArchive {
    internal ConfigRecord Info;
    internal byte[] Data;
    const int Limit=16*1024*1024;

    internal static ConfigRecord ReadInfo(string path){return Read(path,false).Info;}
    internal static ConfigArchive Load(string path){return Read(path,true);}
    static ConfigArchive Read(string path,bool payload){
        using(var stream=File.OpenRead(path)){
            if(stream.Length>Limit+1024*1024)throw new InvalidDataException("配置备份过大。");
            using(var zip=new ZipArchive(stream,ZipArchiveMode.Read)){
                if(zip.Entries.Count!=2)throw new InvalidDataException("配置备份成员无效。");
                var info=Packages.Json.Deserialize<ConfigRecord>(Encoding.UTF8.GetString(Packages.Member(zip.GetEntry("config.json"),256*1024)));
                var entry=zip.GetEntry("payload");
                if(entry==null || entry.Length>Limit)throw new InvalidDataException("备份数据无效。");
                byte[] data=payload?Packages.Member(entry,Limit):null;
                DateTimeOffset stamp;
                if(info==null || info.format!="retas.config/1" || !Packages.Id(info.provider) ||
                    String.IsNullOrWhiteSpace(info.title) || info.title.Length>120 ||
                    !DateTimeOffset.TryParse(info.created,out stamp) || info.tracked==null ||
                    (info.enabled!=null && info.enabled.Any(k=>!Packages.Id(k.Key) || String.IsNullOrEmpty(k.Value))) ||
                    info.tracked.Any(k=>String.IsNullOrEmpty(k.Key) || k.Value==null) || (payload && Engine.Hash(data)!=info.digest))
                    throw new InvalidDataException("配置备份校验失败。");
                return new ConfigArchive{Info=info,Data=data};
            }
        }
    }
    internal byte[] Encode(){
        if(Data.Length>Limit)throw new InvalidDataException("配置备份过大。");
        Info.format="retas.config/1";Info.digest=Engine.Hash(Data);
        using(var buf=new MemoryStream()){
            using(var zip=new ZipArchive(buf,ZipArchiveMode.Create,true)){
                using(var s=zip.CreateEntry("config.json").Open()){
                    byte[] json=Encoding.UTF8.GetBytes(Packages.Json.Serialize(Info));s.Write(json,0,json.Length);
                }
                using(var s=zip.CreateEntry("payload").Open())s.Write(Data,0,Data.Length);
            }
            return buf.ToArray();
        }
    }
    internal void Save(string path){Engine.NewArchive(path,Encode());}
    internal static string[] Differences(Dictionary<string,string> saved,Dictionary<string,string> live){
        return saved.Keys.Union(live.Keys).OrderBy(k=>k,StringComparer.Ordinal).Select(k=>{
            string before,now;saved.TryGetValue(k,out before);live.TryGetValue(k,out now);
            return before==now?null:k+"　"+(before??"未启用")+" → "+(now??"未启用");
        }).Where(s=>s!=null).ToArray();
    }
}

// A package can register a backup button by declaring backupTitle and exporting
// RetasConfigBackup from its active module. Never resolve a DLL from archive data.
internal sealed class NativeConfigProvider:IDisposable {
    [DllImport("kernel32",CharSet=CharSet.Unicode,SetLastError=true)]
    static extern IntPtr LoadLibraryEx(string path,IntPtr reserved,uint flags);
    [DllImport("kernel32",CharSet=CharSet.Ansi,ExactSpelling=true)]
    static extern IntPtr GetProcAddress(IntPtr module,string name);
    [DllImport("kernel32")] static extern bool FreeLibrary(IntPtr module);
    [UnmanagedFunctionPointer(CallingConvention.Cdecl,CharSet=CharSet.Unicode)]
    delegate bool Operation(uint action,string file,string draft,[Out] StringBuilder text,uint capacity);
    IntPtr module; Operation execute;
    readonly string draft;
    internal NativeConfigProvider(string path,string draftPath){
        draft=draftPath;module=LoadLibraryEx(path,IntPtr.Zero,0x100|0x800);
        if(module!=IntPtr.Zero){
            var fn=GetProcAddress(module,"RetasConfigBackup");
            if(fn!=IntPtr.Zero){execute=(Operation)Marshal.GetDelegateForFunctionPointer(fn,typeof(Operation));return;}
            Dispose();
        }
        throw new IOException("缺少可恢复备份的插件");
    }
    public void Dispose(){if(module!=IntPtr.Zero){FreeLibrary(module);module=IntPtr.Zero;}}
    internal Dictionary<string,string> Inspect(string file){
        var buf=new StringBuilder(4096);
        if(!execute(3,file,draft,buf,(uint)buf.Capacity))throw new InvalidDataException("插件无法读取配置追踪项。");
        var values=new Dictionary<string,string>();
        foreach(string line in buf.ToString().Split(new[]{'\n'},StringSplitOptions.RemoveEmptyEntries)){
            int sep=line.IndexOf('=');if(sep<=0)throw new InvalidDataException("配置追踪项格式错误。");
            values.Add(line.Substring(0,sep),line.Substring(sep+1).TrimEnd('\r'));
        }
        return values;
    }
    internal void Capture(string path){if(!execute(1,path,draft,null,0))throw new IOException("插件未能创建备份。");}
    internal void Restore(string path){if(!execute(2,path,draft,null,0))throw new IOException("插件未能恢复备份。");}
}
internal sealed partial class Engine {
    internal const string MissingProvider="缺少可恢复备份的插件";
    internal static string ConfigTitle(Plugin p){
        if(p.managerFeature=="environment-backup")return "插件启用状态";
        if(p.managerFeature=="shortcut-backup")return "快捷键";
        return p.backupTitle;
    }
    internal static bool ConfigEnabled(Selection s){return s.enabled.Any(id=>s.plugins[id].managerFeature=="config-backup");}
    static Plugin ConfigProvider(Selection s,string id){
        Plugin p;
        if(!ConfigEnabled(s) || !s.enabled.Contains(id) || !s.plugins.TryGetValue(id,out p) || ConfigTitle(p)==null)
            throw new IOException(MissingProvider);
        return p;
    }
    NativeConfigProvider OpenProvider(Plugin p,string draft){
        string path=Resolve(ModulePath(p));
        if(!File.Exists(path) || Digest(path)!=Hash(p.members[p.module]))throw new IOException(MissingProvider);
        return new NativeConfigProvider(path,p.id=="modifier-manager"?draft:null);
    }
    static Dictionary<string,string> EnabledVersions(Selection s){
        return s.enabled.OrderBy(id=>id,StringComparer.Ordinal).ToDictionary(id=>id,id=>s.plugins[id].version);
    }
    internal static string ConfigTemp(){return Path.Combine(Path.GetTempPath(),"retas-"+Guid.NewGuid().ToString("N")+".tmp");}
    internal void CaptureConfig(string path,string id,string draft,string import=null){
        PrepareConfig(id,draft,import).Save(path);
    }
    internal ConfigArchive PrepareConfig(string id,string draft,string import){
        using(var guard=Lock()){
            if(File.Exists(Journal))throw new IOException("请先恢复未完成的事务。");
            var s=Read();var p=ConfigProvider(s,id);
            var archive=new ConfigArchive{Info=new ConfigRecord{provider=id,title=ConfigTitle(p),created=DateTimeOffset.UtcNow.ToString("o"),
                enabled=import==null?EnabledVersions(s):null,tracked=new Dictionary<string,string>()}};
            string tmp=ConfigTemp();
            try{
                if(p.managerFeature=="environment-backup")archive.Data=Encode(s.enabled.OrderBy(x=>x).ToArray());
                else if(p.managerFeature=="shortcut-backup")archive.Data=CaptureKeys(import);
                else using(var provider=OpenProvider(p,draft)){
                    if(import==null)provider.Capture(tmp);
                    string source=import??tmp;
                    archive.Info.tracked=provider.Inspect(source);
                    using(var file=File.OpenRead(source)){
                        if(file.Length>16*1024*1024)throw new InvalidDataException("配置备份过大。");
                        using(var reader=new BinaryReader(file))archive.Data=reader.ReadBytes((int)file.Length);
                    }
                }
                if(import!=null)archive.Info.created=LegacyDate(import).ToString("o");
                return archive;
            }finally{File.Delete(tmp);}
        }
    }
    internal static DateTimeOffset LegacyDate(string path){
        if(String.Equals(Path.GetExtension(path),".skeys",StringComparison.OrdinalIgnoreCase)){
            ShortcutSnapshot keys;ReadKeys(path,out keys);return DateTimeOffset.Parse(keys.created);
        }
        if(String.Equals(Path.GetExtension(path),".smods",StringComparison.OrdinalIgnoreCase)){
            using(var f=File.OpenRead(path))using(var r=new BinaryReader(f)){
                if(f.Length<20 || r.ReadUInt32()!=0x31444f4d)throw new InvalidDataException("修饰键备份损坏。");
                f.Position=12;return new DateTimeOffset(DateTime.FromFileTimeUtc(r.ReadInt64()));
            }
        }
        return File.GetLastWriteTimeUtc(path);
    }
    internal void ExportConfig(ConfigArchive archive,string dest,int format){
        if(String.Equals(Path.GetFullPath(dest),profile,StringComparison.OrdinalIgnoreCase))
            throw new IOException("请通过恢复操作替换当前快捷键。");
        if(format==1){Atomic(dest,archive.Encode());return;}
        if(format==2){Atomic(dest,archive.Data);return;}
        string tmp=ConfigTemp();
        try{File.WriteAllBytes(tmp,archive.Data);ExportKeys(tmp,dest,true);}finally{File.Delete(tmp);}
    }
    internal bool RestoreConfig(ConfigArchive archive,string draft,Func<string,bool> confirm){
        using(var guard=Lock()){
            if(File.Exists(Journal))throw new IOException("请先恢复未完成的事务。");
            var s=Read();var info=archive.Info;var p=ConfigProvider(s,info.provider);
            string[] enabled=p.managerFeature=="environment-backup"?EnvironmentIds(archive):null;
            var differences=info.enabled==null?new List<string>{"此备份未记录插件版本"}:
                ConfigArchive.Differences(info.enabled,EnabledVersions(s)).ToList();
            string tmp=ConfigTemp();
            try{
                File.WriteAllBytes(tmp,archive.Data);
                using(var native=p.backupTitle==null?null:OpenProvider(p,draft)){
                    if(native!=null){
                        var tracked=native.Inspect(tmp);
                        differences.AddRange(ConfigArchive.Differences(info.tracked??tracked,native.Inspect(null)));
                    }
                    string warning=differences.Count==0?"恢复「"+ConfigTitle(p)+"」？":
                        "以下内容不同（备份 → 当前）\n"+String.Join("\n",differences)+"\n是否继续？";
                    if(!confirm(warning))return false;
                    if(p.managerFeature=="environment-backup"){
                        if(Running())throw new IOException("请先退出此目录的 Stylos。");
                        RestoreEnvironment(s,enabled,confirm);
                    }else if(p.managerFeature=="shortcut-backup"){
                        if(Running(true))throw new IOException("请先退出使用该用户快捷键的所有 Stylos。");
                        RestoreKeysLocked(tmp);
                    }else{
                        if((draft==null || p.id!="modifier-manager") && Running(true))throw new IOException("请先退出 Stylos 后恢复已保存的配置。");
                        native.Restore(tmp);
                    }
                }
            }finally{File.Delete(tmp);}
            return true;
        }
    }
}
