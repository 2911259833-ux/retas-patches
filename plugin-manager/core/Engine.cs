using System;
using System.IO;
using System.IO.Compression;
using System.Linq;
using System.Text;
using System.Reflection;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Collections.Generic;
using System.Web.Script.Serialization;
using Retas.DevKit;

internal sealed class State {
    public int schema=2;
    public string basis;
    public Installed[] plugins=new Installed[0];
    public Dictionary<string,string> managed=new Dictionary<string,string>(StringComparer.OrdinalIgnoreCase);
    public int managerShortcut;
    public bool? shortcutDefaultsApplied;
    public bool? largeAddress;
    public bool hostChecksum;
    public uint? recordedChecksum;
    public Dictionary<string,string[]> executableBlocks;
    public string layoutInputs;
    public string[] layoutWorkers;
}
internal sealed class Change {public string key,prior,next;}
internal sealed class SelectionChangedException:IOException {
    internal SelectionChangedException():base("其他操作已改变插件状态。请刷新后重新选择。"){}
}
internal sealed partial class Engine {
    internal const string Version="0.7.0";
    const string BridgeName="StylosCanvasFilter.dll", ExeName="Stylos.exe";
    internal const string Legacy258="73906da16050ced70d7bbc38ce7dcbc7b92cd193888c57ddff34b6162b517b5e";
    const string StateName=".stylos-plugins/installed-v2.json";
    internal readonly string Dir,Store;
    readonly string profile;
    static readonly JavaScriptSerializer Json=Packages.Json;
    static readonly Assembly assembly=typeof(Engine).Assembly;
    internal static string Hash(byte[] b){return Packages.Hash(b);}
    static byte[] Resource(string name){
        using(var s=assembly.GetManifestResourceStream(name)){
            if(s==null)throw new InvalidDataException("Unsupported Stylos 2.6.0 baseline: "+name);
            using(var m=new MemoryStream()){s.CopyTo(m);return m.ToArray();}
        }
    }
    internal Engine(string directory):this(directory,Path.Combine(Environment.GetEnvironmentVariable("APPDATA")??Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),@"CELSYS\RETAS STUDIO\Stylos\2.0\Preference\shortcut.rac")){}
    internal Engine(string directory,string shortcutProfile){
        Dir=Path.GetFullPath(directory);Store=Path.Combine(Dir,".stylos-plugins");profile=Path.GetFullPath(shortcutProfile);
        if(!File.Exists(Path.Combine(Dir,ExeName)))throw new FileNotFoundException("请选择 Stylos.exe 所在目录。");
    }
    static bool DigestName(string s){return s!=null && s.Length==64 && s.All(c=>(c>='0'&&c<='9')||(c>='a'&&c<='f'));}
    static string PackageKey(string hash){if(!DigestName(hash))throw new InvalidDataException("包摘要无效。");return ".stylos-plugins/packages/"+hash+".zip";}
    string Resolve(string key){
        if(key=="@profile")return profile;
        if(key==RotateValue || key==PickerValue)return key;
        string full=Dir;
        foreach(string part in key.Split('/')){
            if(part!=".stylos-plugins" && !Packages.Leaf(part))throw new InvalidDataException("无效路径："+key);
            full=Path.Combine(full,part);
            if((Directory.Exists(full)||File.Exists(full)) && (File.GetAttributes(full)&FileAttributes.ReparsePoint)!=0)
                throw new IOException("无法管理重解析路径："+full);
        }
        return full;
    }
    static byte[] Bytes(string file){
        if(file==RotateValue || file==PickerValue)return ShortcutRegistry(file);
        return File.Exists(file)?File.ReadAllBytes(file):null;
    }
    static string Digest(string file){return Hash(Bytes(file));}
    static void Atomic(string file,byte[] value){
        if(file==RotateValue || file==PickerValue){SetShortcutRegistry(file,value);return;}
        if(value==null){if(File.Exists(file))File.Delete(file);return;}
        string parent=Path.GetDirectoryName(file);Directory.CreateDirectory(parent);
        string tmp=Path.Combine(parent,Guid.NewGuid().ToString("N")+".tmp");
        try{
            using(var s=new FileStream(tmp,FileMode.CreateNew,FileAccess.Write,FileShare.None)){s.Write(value,0,value.Length);s.Flush(true);}
            if(File.Exists(file))File.Replace(tmp,file,null);else File.Move(tmp,file);
        }finally{if(File.Exists(tmp))File.Delete(tmp);}
    }
    [DllImport("kernel32.dll")]
    static extern IntPtr OpenProcess(uint access,bool inherit,int pid);
    [DllImport("kernel32.dll",CharSet=CharSet.Unicode)]
    static extern bool QueryFullProcessImageName(IntPtr handle,uint flags,StringBuilder path,ref int length);
    [DllImport("kernel32.dll")]
    static extern bool CloseHandle(IntPtr handle);
    static string ProcessPath(Process p){
        IntPtr handle=OpenProcess(0x1000,false,p.Id);
        if(handle==IntPtr.Zero)return null;
        try{
            int length=32768;var path=new StringBuilder(length);
            return QueryFullProcessImageName(handle,0,path,ref length)?path.ToString():null;
        }finally{CloseHandle(handle);}
    }
    internal int VisitStylos(Action<Process> visit=null){
        string exe=Path.Combine(Dir,ExeName);
        int matches=0;
        foreach(var p in Process.GetProcessesByName("Stylos"))using(p){
            if(!String.Equals(ProcessPath(p),exe,StringComparison.OrdinalIgnoreCase))continue;
            matches++;
            if(visit!=null){
                try{visit(p);}
                catch(InvalidOperationException){if(!p.HasExited)throw;}
            }
        }
        return matches;
    }
    internal void StartStylos(){
        if(VisitStylos()!=0)return;
        using(Process.Start(new ProcessStartInfo(Path.Combine(Dir,ExeName)){WorkingDirectory=Dir,UseShellExecute=false})){}
    }
    public bool Running(bool sharedProfile=false){
        foreach(var p in Process.GetProcesses())using(p){
            try{
                if(!p.ProcessName.StartsWith("Stylos",StringComparison.OrdinalIgnoreCase) ||
                   p.ProcessName.Equals("StylosPluginManager",StringComparison.OrdinalIgnoreCase))continue;
                // A 32-bit manager must also recognize a 64-bit renderer.
                string path=ProcessPath(p);
                if(path!=null && (sharedProfile || String.Equals(Path.GetDirectoryName(path),Dir,StringComparison.OrdinalIgnoreCase)))return true;
            }
            catch(System.ComponentModel.Win32Exception){}catch(InvalidOperationException){}
        }
        return false;
    }
    FileStream Lock(){Resolve(".stylos-plugins/apply.lock");Directory.CreateDirectory(Store);
        return new FileStream(Path.Combine(Store,"apply.lock"),FileMode.OpenOrCreate,FileAccess.ReadWrite,FileShare.None);}
    string Journal{get{return Resolve(".stylos-plugins/transaction-v2.json");}}
    string Saved(string hash){if(!DigestName(hash))throw new InvalidDataException("备份摘要无效。");return Resolve(".stylos-plugins/backups/"+hash);}
    void Restore(){
        if(!File.Exists(Journal))return;
        foreach(var c in Json.Deserialize<List<Change>>(File.ReadAllText(Journal)).AsEnumerable().Reverse()){
            string file=Resolve(c.key),now=Digest(file);
            if(now==c.prior)continue;
            if(now!=c.next)throw new IOException("恢复期间文件已变化："+file);
            byte[] prior=c.prior=="-"?null:File.ReadAllBytes(Saved(c.prior));
            if(Hash(prior)!=c.prior)throw new IOException("备份校验失败："+file);
            Atomic(file,prior);
        }
        File.Delete(Journal);
    }
    internal void Recover(){if(File.Exists(Journal))using(var guard=Lock()){
        if(Running())throw new IOException("请退出 Stylos 后恢复未完成的事务。");Restore();}}
    static byte[] Encode(object x){return Encoding.UTF8.GetBytes(Json.Serialize(x));}
    void CommitFiles(Dictionary<string,byte[]> desired,Dictionary<string,string> verified=null,State oldState=null,Dictionary<string,string> desiredHashes=null){
        var changes=new List<Change>();
        foreach(var kv in desired){
            if(kv.Value==null)continue;
            string file=Resolve(kv.Key);
            if(Directory.Exists(file))throw new IOException("文件位置已有目录："+kv.Key);
            string ancestor=kv.Key;
            int slash;
            while((slash=ancestor.LastIndexOf('/'))>=0){
                ancestor=ancestor.Substring(0,slash);
                if(desired.ContainsKey(ancestor) || File.Exists(Resolve(ancestor)))
                    throw new IOException("父目录位置被文件占用："+ancestor);
            }
        }
        foreach(var kv in desired){
            string file=Resolve(kv.Key);byte[] old=Bytes(file);
            string prior=Hash(old),next,expected;
            if(desiredHashes==null || !desiredHashes.TryGetValue(kv.Key,out next))next=Hash(kv.Value);
            if(verified!=null && verified.TryGetValue(kv.Key,out expected) && prior!=expected){
                if(oldState!=null && oldState.managed.ContainsKey(kv.Key))VerifyBytes(oldState,kv.Key,expected,old,prior);
                throw new IOException("准备事务期间文件已变化："+kv.Key);
            }
            if(prior==next)continue;
            if(old!=null){
                string bak=Saved(prior);if(!File.Exists(bak))Atomic(bak,old);
                if(Digest(bak)!=prior)throw new IOException("备份损坏："+bak);
            }
            changes.Add(new Change{key=kv.Key,prior=prior,next=next});
        }
        if(changes.Count==0)return;
        Atomic(Journal,Encode(changes));
        try{
            foreach(var c in changes){
                string file=Resolve(c.key);
                if(Digest(file)!=c.prior)throw new IOException("文件已变化："+file);
                Atomic(file,desired[c.key]);
                if(Digest(file)!=c.next)throw new IOException("写入校验失败："+file);
            }
            File.Delete(Journal);
        }catch{Restore();throw;}
    }
    State Current(){
        return Current(Bytes(Resolve(StateName)));
    }
    State Current(byte[] snapshot){
        if(snapshot!=null){
            var s=Json.Deserialize<State>(Encoding.UTF8.GetString(snapshot).TrimStart('\uFEFF'));
            if(s.schema!=2 || !DigestName(s.basis))throw new IOException("安装状态无效。");
            return s;
        }
        if(File.Exists(Resolve(".stylos-plugins/state.json")))throw new IOException("检测到旧版安装。请从解压目录打开新版管理器选择该宿主，或使用 --migrate 并提供对应的完整插件包。");
        string basis=Digest(Resolve(ExeName));
        if(basis!=Legacy258 && !assembly.GetManifestResourceNames().Contains("bootstrap."+basis))throw new IOException("不支持此 Stylos 基线。");
        return new State{basis=basis};
    }
    public Selection Read(){
        var snapshot=Bytes(Resolve(StateName));
        var state=Current(snapshot);var s=new Selection{revision=Hash(snapshot)};
        foreach(var row in state.plugins){
            var p=Packages.Open(File.ReadAllBytes(Resolve(PackageKey(row.hash))));
            if(p.hash!=row.hash || p.id!=row.id)throw new InvalidDataException("已安装包校验失败："+row.id);
            s.plugins.Add(p.id,p);if(row.enabled)s.enabled.Add(p.id);
        }
        return s;
    }
    static bool Conflict(Plugin a,Plugin b){return a.id!=b.id &&
        (a.conflicts.Contains(b.id)||b.conflicts.Contains(a.id)||(a.exclusive!=null && a.exclusive==b.exclusive));}
    internal const string ExtendedWarning="扩展单键可能与现有工具或命令冲突。强烈建议先安装并启用「快捷键备份」，创建备份后再重新分配按键。";
    internal static bool WarnExtended(Selection next,Selection prior){
        return next.enabled.Contains("extended-shortcuts") && (!prior.enabled.Contains("extended-shortcuts") ||
            next.plugins["extended-shortcuts"].hash!=prior.plugins["extended-shortcuts"].hash);
    }
    public void Edit(Selection s,Plugin p,string op){
        if(op=="uninstall"){s.plugins.Remove(p.id);s.enabled.Remove(p.id);return;}
        if(op=="disable"){s.enabled.Remove(p.id);return;}
        if(op=="install"){
            bool keepDisabled=s.plugins.ContainsKey(p.id) && !s.enabled.Contains(p.id);
            s.plugins[p.id]=p;
            if(keepDisabled)return;
        }
        else if(op!="enable" || !s.plugins.ContainsKey(p.id))throw new InvalidDataException("未知插件操作。");
        s.enabled.RemoveWhere(id=>Conflict(s.plugins[id],p));s.enabled.Add(p.id);
    }
    static string ModulePath(Plugin p){return ".stylos-plugins/active/"+p.id+"/module.dll";}
    static void RootFile(Dictionary<string,byte[]> map,string name,byte[] bytes){
        if(!Packages.Leaf(name) || new[]{ExeName,BridgeName,ManagerName}.Contains(name,StringComparer.OrdinalIgnoreCase))
            throw new InvalidDataException("受保护的宿主文件："+name);
        if(map.ContainsKey(name))throw new InvalidDataException("插件文件插入冲突："+name);
        map.Add(name,bytes);
    }
    byte[] Original(State state){string file=Resolve(ExeName);if(Digest(file)!=state.basis)file=Saved(state.basis);
        byte[] bytes=File.ReadAllBytes(file);if(Hash(bytes)!=state.basis)throw new IOException("宿主基线校验失败。");return bytes;}
    void VerifyFile(State state,string name,string expected){
        byte[] data=Bytes(Resolve(name));VerifyBytes(state,name,expected,data,Hash(data));
    }
    byte[] VerifiedContents(State state,string name){
        var data=Bytes(Resolve(name));
        VerifyBytes(state,name,state.managed[name],data,Hash(data));
        return data;
    }
    static void VerifyBytes(State state,string name,string expected,byte[] data,string actual){
        if(actual==expected)return;
        string detail="";string[] prior;
        if(data!=null && state.executableBlocks!=null && state.executableBlocks.TryGetValue(name,out prior)){
            var blocks=ImageIdentity.BlockHashes(data);
            var changed=Enumerable.Range(0,Math.Max(prior.Length,blocks.Length))
                .Where(i=>i>=prior.Length || i>=blocks.Length || prior[i]!=blocks[i]);
            detail="；差异块起始偏移："+String.Join(", ",changed.Take(16).Select(i=>"0x"+((long)i*ImageIdentity.BlockSize).ToString("X")));
        }
        throw new IOException("已管理文件发生外部修改："+name+"；预期 SHA-256 "+expected+"；实际 "+actual+detail);
    }
    string VerifyHost(State old,State next){
        byte[] disk;
        return VerifyHost(old,next,out disk);
    }
    string VerifyHost(State old,State next,out byte[] disk){
        next.largeAddress=old.largeAddress;next.hostChecksum=old.hostChecksum;
        string expected;
        if(!old.managed.TryGetValue(ExeName,out expected))expected=old.basis;
        disk=Bytes(Resolve(ExeName));
        string actual=Hash(disk);
        if(actual==expected)return actual;
        bool large,sum;
        if(!ImageIdentity.RecognizeAddressMode(disk,expected,Hash,out large,out sum,old.recordedChecksum)){
            VerifyBytes(old,ExeName,expected,disk,actual);
        }
        next.largeAddress=large;next.hostChecksum=sum;return actual;
    }
    internal string Verify(){
        using(var guard=Lock()){
            var state=Current();
            var checkedState=new State();
            VerifyHost(state,checkedState);
            foreach(var file in state.managed)if(file.Key!=ExeName)VerifyFile(state,file.Key,file.Value);
            var hostHash=Digest(Resolve(ExeName));string expected;
            bool different=state.managed.TryGetValue(ExeName,out expected) && expected!=hostHash;
            return "基线 "+state.basis+Environment.NewLine+"Stylos.exe "+hostHash+Environment.NewLine+
                (different?"完整对照通过，仅 LAA / PE 校验和不同；应用时将保留。":"受管文件校验通过。");
        }
    }
    static void CheckPluginHost(Plugin p,string target){
        if((p.host!=target && !(p.compatibleHosts??new string[0]).Contains(target)) ||
           (target=="stylos-2.5.8-x86" && (p.module!=null || p.shortcuts!=null)))
            throw new InvalidDataException(p.name+" 与此宿主不兼容："+target);
    }
    void ApplyLocked(Selection s,State old,bool setup,bool updateBindings=true){
        if(s.revision!=Digest(Resolve(StateName)))throw new SelectionChangedException();
        var active=Dependencies.Ordered(s);
        foreach(var p in active){
            var other=active.FirstOrDefault(q=>Conflict(p,q));
            if(other!=null)throw new InvalidDataException("插件启用冲突："+p.name+" ("+p.id+") / "+other.name+" ("+other.id+")");
        }
        var files=new Dictionary<string,byte[]>(StringComparer.OrdinalIgnoreCase);
        var workers=new Dictionary<string,byte[]>(StringComparer.OrdinalIgnoreCase);
        bool native=old.basis!=Legacy258;
        string target=native?"stylos-2.6.0-x86":"stylos-2.5.8-x86";
        foreach(var p in s.plugins.Values)CheckPluginHost(p,target);
        byte[] basis=Original(old);
        if(!File.Exists(Saved(old.basis)))Atomic(Saved(old.basis),basis);
        var next=new State{basis=old.basis,managerShortcut=old.managerShortcut,
            plugins=s.plugins.Values.OrderBy(p=>p.id,StringComparer.Ordinal).Select(p=>new Installed{id=p.id,hash=p.hash,enabled=s.enabled.Contains(p.id)}).ToArray()};
        var verified=new Dictionary<string,string>(old.managed,StringComparer.OrdinalIgnoreCase);
        byte[] diskHost;
        verified[ExeName]=VerifyHost(old,next,out diskHost);
        // Only layout-bearing packages can change a linked image. A different manager
        // build also invalidates reuse because its linker or bootstrap may have changed.
        string layouts=String.Join(";",active.Where(p=>p.members.ContainsKey("layout.json")).Select(p=>p.hash));
        next.layoutInputs=Hash(Encoding.UTF8.GetBytes(assembly.ManifestModule.ModuleVersionId+";"+old.basis+";"+layouts));
        const string layoutFile=".stylos-plugins/layout.json";
        string oldHost;
        if(next.layoutInputs==old.layoutInputs && old.layoutWorkers!=null && old.managed.TryGetValue(ExeName,out oldHost) && oldHost==verified[ExeName]){
            files[ExeName]=diskHost;
            files[layoutFile]=VerifiedContents(old,layoutFile);
            next.managed.Add(ExeName,oldHost);next.managed.Add(layoutFile,old.managed[layoutFile]);
            foreach(string worker in old.layoutWorkers){
                workers.Add(worker,VerifiedContents(old,worker));
                next.managed.Add(worker,old.managed[worker]);
            }
        }else{
            byte[] boot=native?Images.Delta(basis,Resource("bootstrap."+old.basis)):basis;
            var allocations=new Dictionary<string,PatchRegion[]>(StringComparer.OrdinalIgnoreCase);
            var adapter=native?Json.Deserialize<Layout>(Encoding.UTF8.GetString(Resource("adapter"))):new Layout{claims=new Claim[0],ownedSections=new string[0]};
            files[ExeName]=Images.Compose(basis,boot,adapter,active,workers,allocations);
            if(next.largeAddress.HasValue)ImageIdentity.SetAddressMode(files[ExeName],next.largeAddress.Value,next.hostChecksum);
            files[layoutFile]=Encode(new {host=Hash(files[ExeName]),images=allocations});
        }
        next.layoutWorkers=workers.Keys.ToArray();
        next.recordedChecksum=ImageIdentity.StoredChecksum(files[ExeName]);
        foreach(var kv in workers)RootFile(files,kv.Key,kv.Value);
        if(native)files[BridgeName]=Resource("bridge");
        var ini=new StringBuilder();var modules=active.Where(p=>p.module!=null).ToList();
        ini.AppendLine("[Features]").AppendLine("ShortcutBackup="+(active.Any(p=>p.managerFeature=="shortcut-backup")?"1":"0"));
        ini.AppendLine("ConfigBackup="+(active.Any(p=>p.managerFeature=="config-backup")?"1":"0"));
        ini.AppendLine("[Modules]").AppendLine("Count="+modules.Count);
        var prerequisites=new Dictionary<string,HashSet<string>>();
        foreach(var p in active){
            var needed=new HashSet<string>();
            foreach(var dep in p.requires??new Dependency[0]){
                needed.UnionWith(prerequisites[dep.id]);
                if(s.plugins[dep.id].module!=null)needed.Add(dep.id);
            }
            prerequisites.Add(p.id,needed);
        }
        for(int i=0;i<modules.Count;i++){
            var p=modules[i];string path=ModulePath(p);
            if(Resolve(path).Length>=260)throw new PathTooLongException("Stylos 模块路径过长："+p.id);
            files.Add(path,p.members[p.module]);
            ini.AppendLine("[Module"+i+"]").AppendLine("Id="+p.id).AppendLine("Title="+(p.settings??p.name))
                .AppendLine("Page="+p.legacyPage).AppendLine("Requires="+String.Join(",",prerequisites[p.id].OrderBy(id=>id,StringComparer.Ordinal)));
            foreach(var targetPlugin in Dependencies.AvailableOptional(p,s)){
                var requiredModules=new SortedSet<string>(prerequisites[targetPlugin.id],StringComparer.Ordinal);
                if(targetPlugin.module!=null)requiredModules.Add(targetPlugin.id);
                ini.AppendLine("Optional."+targetPlugin.id+"=+"+String.Join(",",requiredModules));
            }
        }
        foreach(var p in active){
            foreach(var n in p.files)RootFile(files,n,p.members["files/"+n]);
            foreach(var n in p.assets)files.Add(".stylos-plugins/active/"+p.id+"/"+n,p.members["payload/"+n]);
        }
        files[".stylos-plugins/modules.ini"]=Encoding.Unicode.GetPreamble().Concat(Encoding.Unicode.GetBytes(ini.ToString())).ToArray();
        foreach(var kv in files)if(!next.managed.ContainsKey(kv.Key))next.managed.Add(kv.Key,Hash(kv.Value));
        foreach(var p in s.plugins.Values){
            string path=PackageKey(p.hash);
            files.Add(path,p.archive);next.managed.Add(path,p.hash);
        }
        next.executableBlocks=new Dictionary<string,string[]>();
        foreach(var kv in files.Where(k=>k.Key.EndsWith(".exe",StringComparison.OrdinalIgnoreCase) || k.Key.EndsWith(".dll",StringComparison.OrdinalIgnoreCase))){
            string hash;string[] blocks;
            if(!old.managed.TryGetValue(kv.Key,out hash) || hash!=next.managed[kv.Key] ||
                old.executableBlocks==null || !old.executableBlocks.TryGetValue(kv.Key,out blocks) || blocks==null)
                blocks=ImageIdentity.BlockHashes(kv.Value);
            next.executableBlocks.Add(kv.Key,blocks);
        }
        foreach(var kv in old.managed){
            if(!files.ContainsKey(kv.Key))files.Add(kv.Key,null);
        }
        foreach(var kv in next.managed){
            if(kv.Key!=ExeName && !old.managed.ContainsKey(kv.Key)){
                if(File.Exists(Resolve(kv.Key)))throw new IOException("该文件已有其他所有者："+kv.Key);
                verified[kv.Key]="-";
            }
        }
        if(setup){
            byte[] me=File.ReadAllBytes(assembly.Location);
            if(File.Exists(Resolve(ManagerName)) && Digest(Resolve(ManagerName))!=Hash(me))OwnedManager();
            files[ManagerName]=me;files[".stylos-plugins/manager.sha256"]=Encoding.ASCII.GetBytes(Hash(me));
        }
        next.shortcutDefaultsApplied=old.shortcutDefaultsApplied;
        if(updateBindings && native && File.Exists(profile)){
            char key;byte[] prior=Bytes(profile),bound=prior;
            bool firstProfile=old.shortcutDefaultsApplied==false || !File.Exists(Resolve(StateName)) ||
                (old.shortcutDefaultsApplied==null && old.managerShortcut==0);
            if(firstProfile){
                bound=ShortcutBinding.Bind(bound,out key,"EDIT_PLUGIN_MANAGER",3,"PJM");
                if(!Object.ReferenceEquals(prior,bound))next.managerShortcut=key;
            }
            foreach(var p in active){
                if(p.shortcuts==null || p.shortcuts.Length==0)continue;
                var previous=firstProfile?null:old.plugins.FirstOrDefault(row=>row.id==p.id && row.enabled);
                if(previous!=null && previous.hash==p.hash)continue;
                // A missing RAC row can mean the user cleared it in Stylos.
                var previousBindings=previous==null?null:Packages.Open(File.ReadAllBytes(Resolve(PackageKey(previous.hash)))).shortcuts;
                foreach(var b in p.shortcuts){
                    if(previousBindings!=null && previousBindings.Any(existing=>existing.command==b.command))continue;
                    bound=ShortcutBinding.Bind(bound,out key,b.command,b.modifiers,b.candidates);
                }
            }
            next.shortcutDefaultsApplied=true;verified["@profile"]=Hash(prior);files["@profile"]=bound;
        }else if(updateBindings && native)next.shortcutDefaultsApplied=false;
        files[StateName]=Encode(next);CommitFiles(files,verified,old,next.managed);s.revision=Digest(Resolve(StateName));
    }
    public void Apply(Selection s,bool setup=false){
        using(var guard=Lock()){
            if(Running())throw new IOException("请先退出此目录的 Stylos。");
            Restore();
            ApplyLocked(s,Current(),setup || !File.Exists(Resolve(StateName)));
        }
    }
    internal bool BridgeUpdatePending(){var state=Current();string hash;
        return state.managed.TryGetValue(BridgeName,out hash) && hash!=Hash(Resource("bridge"));}
    internal void UpgradeBridge(){Apply(Read());}
}
