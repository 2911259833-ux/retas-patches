using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Collections.Generic;

internal sealed class BackupEntry {
    public string id, hash, file;
    public bool enabled;
}
internal sealed class BackupSet {public string format,scope;public BackupEntry[] plugins;}
internal sealed class RestoreItem {
    internal BackupEntry entry;
    internal Plugin package;
    internal string error;
    internal bool excluded;
    public override string ToString(){
        string label=package==null ? entry.id : package.name+" "+package.version+" ("+entry.id+")";
        return error==null ? label : label+" 〔跳过备份包〕 "+error;
    }
}
internal sealed partial class Engine {
    static byte[] ZipMember(ZipArchive zip,string name,int limit){return Packages.Member(zip.Entries.SingleOrDefault(e=>e.FullName==name),limit);}
    static void AddMember(ZipArchive zip,string name,byte[] bytes,CompressionLevel level=CompressionLevel.Optimal){
        using(var s=zip.CreateEntry(name,level).Open())s.Write(bytes,0,bytes.Length);
    }
    static string BackupFilename(Plugin p,HashSet<string> used){
        var invalid=Path.GetInvalidFileNameChars();
        string title=new string(p.name.Select(c=>invalid.Contains(c)?'_':c).ToArray()).Trim(' ','.');
        if(title.Length==0)title=p.id;
        string version=p.version.Length<=110?p.version:p.version.Substring(0,96)+"-"+p.hash.Substring(0,12);
        for(int index=0;;index++){
            string suffix=index==0?"":" ("+p.id+(index==1?"":"-"+index)+")";
            if(version.Length+suffix.Length>120)suffix=" ("+index+")";
            string ending="-"+version+suffix+".zip";
            int room=128-ending.Length;
            string file=title.Substring(0,Math.Min(title.Length,room))+ending;
            if(!Packages.Leaf(file))file=p.id.Substring(0,Math.Min(p.id.Length,room))+ending;
            if(used.Add(file))return file;
        }
    }
    byte[] MakeBackup(string only){
        var s=Read();
        if(only!=null && !s.plugins.ContainsKey(only))throw new InvalidDataException("插件未安装："+only);
        var items=s.plugins.Values.Where(p=>only==null || only==p.id).OrderBy(p=>p.id,StringComparer.Ordinal);
        var entries=new List<BackupEntry>();
        var used=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        using(var buf=new MemoryStream()){
            using(var zip=new ZipArchive(buf,ZipArchiveMode.Create,true)){
                foreach(var p in items){
                    string file=BackupFilename(p,used);
                    AddMember(zip,"packages/"+file,p.archive,CompressionLevel.NoCompression);
                    entries.Add(new BackupEntry{id=p.id,hash=p.hash,enabled=s.enabled.Contains(p.id),file=file});
                }
                AddMember(zip,"backup.json",Encode(new BackupSet{format="retas.packages/3",scope=only==null?"all":"plugin",plugins=entries.ToArray()}));
            }
            return buf.ToArray();
        }
    }
    public void Backup(string path){BackupPlugin(path,null);}
    public void BackupPlugin(string path,string id){
        string full=Path.GetFullPath(path);
        if(!full.EndsWith(".zip",StringComparison.OrdinalIgnoreCase) || full.StartsWith(Store+"\\",StringComparison.OrdinalIgnoreCase))
            throw new IOException("请选择状态目录之外的 ZIP 文件。");
        using(var guard=Lock()){if(File.Exists(Journal))throw new IOException("请先恢复事务。");Atomic(full,MakeBackup(id));}
    }
    public Selection RestoreBackup(string path,Func<bool> confirmExtended=null,Func<string,List<RestoreItem>,bool> revise=null,IEnumerable<string> disable=null){
        var prior=Read();
        string host=Current().basis==Legacy258?"stylos-2.5.8-x86":"stylos-2.6.0-x86";
        var items=new List<RestoreItem>();
        bool full;
        using(var file=File.OpenRead(path))using(var zip=new ZipArchive(file,ZipArchiveMode.Read)){
            var manifest=Json.Deserialize<BackupSet>(Encoding.UTF8.GetString(ZipMember(zip,"backup.json",1024*1024)));
            if(manifest==null || (manifest.format!="retas.packages/2" && manifest.format!="retas.packages/3") || manifest.plugins==null ||
               (manifest.scope!="all" && !(manifest.scope=="plugin" && manifest.plugins.Length==1)))
                throw new InvalidDataException("备份格式无效。");
            full=manifest.scope=="all";
            var ids=new HashSet<string>();
            var files=new HashSet<string>(StringComparer.OrdinalIgnoreCase);
            foreach(var row in manifest.plugins){
                if(row==null || !Packages.Id(row.id) || !DigestName(row.hash) || !ids.Add(row.id))throw new InvalidDataException("备份清单无效。");
                string name=manifest.format=="retas.packages/2"?row.hash+".zip":row.file;
                if(!Packages.Leaf(name) || !name.EndsWith(".zip",StringComparison.OrdinalIgnoreCase) || !files.Add(name))
                    throw new InvalidDataException("备份清单中的包名无效："+row.id);
                var item=new RestoreItem{entry=row};
                try{
                    byte[] bytes=ZipMember(zip,"packages/"+name,64*1024*1024);
                    if(Hash(bytes)!=row.hash)throw new InvalidDataException("SHA-256 校验失败。");
                    Plugin p;
                    if(!prior.plugins.TryGetValue(row.id,out p) || p.hash!=row.hash)p=Packages.Open(bytes);
                    if(p.id!=row.id)throw new InvalidDataException("插件 ID 与备份清单不符。");
                    item.package=p;
                    CheckPluginHost(p,host);
                }catch(InvalidDataException ex){item.error=ex.Message;}
                 catch(ArgumentException ex){item.error=ex.Message;}
                 catch(InvalidOperationException ex){item.error=ex.Message;}
                items.Add(item);
            }
        }
        foreach(string id in disable??Enumerable.Empty<string>()){
            var item=items.Find(i=>i.entry.id==id);
            if(item==null)throw new InvalidDataException("备份不包含插件："+id);
            item.excluded=true;
        }
        bool warned=false;
        while(true){
            var candidate=prior.Duplicate();
            if(full){candidate.plugins.Clear();candidate.enabled.Clear();}
            try{
                foreach(var item in items){
                    string id=item.entry.id;
                    if(item.error!=null){
                        if(!item.excluded)throw new InvalidDataException(id+"："+item.error);
                        Plugin installed;
                        if(prior.plugins.TryGetValue(id,out installed))candidate.plugins[id]=installed;
                        candidate.enabled.Remove(id);
                        continue;
                    }
                    candidate.plugins[id]=item.package;
                    if(item.excluded || !item.entry.enabled)candidate.enabled.Remove(id);
                    else if(full)candidate.enabled.Add(id);
                    else Edit(candidate,item.package,"enable");
                }
                if(!warned && WarnExtended(candidate,prior)){
                    if(confirmExtended!=null && !confirmExtended())return null;
                    if(confirmExtended==null)Console.Error.WriteLine(ExtendedWarning);
                    warned=true;
                }
                Apply(candidate);
                return candidate;
            }catch(InvalidDataException ex){
                if(revise==null || !items.Any(i=>i.entry.enabled || i.error!=null))throw;
                if(!revise(ex.Message,items))return null;
            }
        }
    }
}
