using System;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Windows.Forms;
using Microsoft.Win32;

internal sealed class ConfigBackupWindow:Form {
    readonly Engine engine;
    readonly string draft;
    readonly FlowLayoutPanel capture=new FlowLayoutPanel();
    readonly ComboBox filter=new ComboBox();
    readonly TextBox title=new TextBox();
    readonly ListView versions=new ListView();
    readonly Label location=new Label(),details=new Label();
    readonly string preference=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"RETAS","config-backup-folder.txt");
    string folder;
    class Entry {
        internal string Path;
        internal ConfigRecord Info;
        internal string Error;
        internal bool Legacy;
    }
    class Kind {
        internal string Id,Title;
        public override string ToString(){return Title;}
    }
    internal ConfigBackupWindow(Engine e,string initial,string editorDraft=null){
        engine=e;draft=editorDraft;Text="配置备份管理器";StartPosition=FormStartPosition.CenterParent;
        ClientSize=new Size(820,485);MinimumSize=new Size(660,420);Font=new Font("Microsoft YaHei UI",9);
        folder=File.Exists(preference)?File.ReadAllText(preference):Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),"Stylos 配置备份");
        var root=new TableLayoutPanel{Dock=DockStyle.Fill,Padding=new Padding(10),ColumnCount=1,RowCount=5};
        for(int i=0;i<5;++i)root.RowStyles.Add(new RowStyle(i==2?SizeType.Percent:SizeType.AutoSize,i==2?100:0));
        Controls.Add(root);
        var top=Bar(root,0);Add(top,"选择备份位置…",delegate{
            using(var pick=new FolderBrowserDialog{SelectedPath=Directory.Exists(folder)?folder:""}){
                if(pick.ShowDialog(this)!=DialogResult.OK)return;
                Directory.CreateDirectory(Path.GetDirectoryName(preference));File.WriteAllText(preference,pick.SelectedPath);
                folder=pick.SelectedPath;RefreshCatalog(null);
            }
        });
        location.AutoSize=true;top.Controls.Add(location);
        capture.Dock=DockStyle.Fill;capture.AutoSize=true;root.Controls.Add(capture,0,1);
        versions.View=View.Details;versions.FullRowSelect=true;versions.MultiSelect=false;versions.HideSelection=false;versions.Dock=DockStyle.Fill;
        versions.Columns.Add("备份标题",235);versions.Columns.Add("备份内容",170);versions.Columns.Add("创建时间",155);versions.Columns.Add("追踪项",220);
        versions.SelectedIndexChanged+=(s,a)=>ShowDetails();root.Controls.Add(versions,0,2);
        details.AutoSize=true;details.MaximumSize=new Size(780,90);root.Controls.Add(details,0,3);
        var actions=Bar(root,4);filter.DropDownStyle=ComboBoxStyle.DropDownList;filter.Width=135;
        actions.Controls.Add(filter);filter.SelectedIndexChanged+=(s,a)=>ShowRows();
        Add(actions,"恢复…",Restore);Add(actions,"导入…",Import);Add(actions,"导出…",Export);
        Add(actions,"重命名",delegate{var v=Selected();File.Move(v.Path,Path.Combine(Path.GetDirectoryName(v.Path),Path.GetFileNameWithoutExtension(NewPath(null))+Path.GetExtension(v.Path)));RefreshCatalog(null);});
        Add(actions,"删除…",delegate{var v=Selected();if(Confirm("删除「"+Path.GetFileNameWithoutExtension(v.Path)+"」？")){File.Delete(v.Path);RefreshCatalog(null);}});
        RefreshCatalog(initial);
    }
    static FlowLayoutPanel Bar(TableLayoutPanel root,int row){
        var bar=new FlowLayoutPanel{Dock=DockStyle.Fill,AutoSize=true};root.Controls.Add(bar,0,row);return bar;
    }
    void Add(FlowLayoutPanel bar,string label,Action action){
        var button=new Button{AutoSize=true,Text=label};bar.Controls.Add(button);
        button.Click+=(s,e)=>{try{action();}catch(Exception ex){MessageBox.Show(this,ex.Message,Text,MessageBoxButtons.OK,MessageBoxIcon.Warning);}};
    }
    bool Confirm(string text){return MessageBox.Show(this,text,Text,MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)==DialogResult.Yes;}
    readonly List<Entry> catalog=new List<Entry>();
    void RefreshCatalog(string initial){
        var state=engine.Read();
        if(!Engine.ConfigEnabled(state))throw new IOException("请先启用配置备份管理器。");
        var kinds=new Dictionary<string,string>();
        capture.Controls.Clear();capture.Controls.Add(new Label{Text="备份标题",AutoSize=true,Margin=new Padding(3,7,3,0)});
        title.Width=150;capture.Controls.Add(title);
        foreach(string id in state.enabled.OrderBy(x=>x)){
            var p=state.plugins[id];string content=Engine.ConfigTitle(p);if(content==null)continue;
            string provider=id;kinds[id]=content;
            Add(capture,"备份"+content,delegate{engine.CaptureConfig(NewPath(content),provider,draft);RefreshCatalog(provider);});
        }
        catalog.Clear();location.Text=folder;
        if(Directory.Exists(folder))foreach(string file in Directory.EnumerateFiles(folder,"*.rbackup")){
            var entry=new Entry{Path=file};
            try{entry.Info=ConfigArchive.ReadInfo(file);kinds[entry.Info.provider]=entry.Info.title;}
            catch(Exception ex){entry.Error=ex.Message;}
            catalog.Add(entry);
        }
        string docs=Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments);
        string oldKeys=Path.Combine(Path.GetDirectoryName(preference),"shortcut-backup-folder.txt");
        string keysFolder=File.Exists(oldKeys)?File.ReadAllText(oldKeys):Path.Combine(docs,"Stylos 快捷键备份");
        string modsFolder=(string)Registry.GetValue(@"HKEY_CURRENT_USER\Software\RETAS\StylosModifiers","BackupFolder",null)??Path.Combine(docs,"Stylos 修饰键备份");
        AddLegacy(keysFolder,"*.skeys","shortcut-backup","快捷键",kinds);
        AddLegacy(modsFolder,"*.smods","modifier-manager","修饰键配置",kinds);
        string selected=initial??(filter.SelectedItem==null?null:((Kind)filter.SelectedItem).Id);
        filter.Items.Clear();filter.Items.Add(new Kind{Title="全部备份"});
        foreach(var pair in kinds)filter.Items.Add(new Kind{Id=pair.Key,Title=pair.Value});
        filter.SelectedIndex=Math.Max(0,filter.Items.Cast<Kind>().ToList().FindIndex(k=>k.Id==selected));ShowRows();
    }
    void AddLegacy(string directory,string mask,string id,string label,Dictionary<string,string> kinds){
        foreach(string dir in new[]{folder,directory}.Distinct(StringComparer.OrdinalIgnoreCase)){
            if(!Directory.Exists(dir))continue;
            foreach(string file in Directory.EnumerateFiles(dir,mask)){
                var entry=new Entry{Path=file,Legacy=true};
                try{
                    entry.Info=new ConfigRecord{provider=id,title=label,created=Engine.LegacyDate(file).ToString("o"),tracked=new Dictionary<string,string>()};
                    kinds[id]=label;
                }catch(Exception ex){entry.Error=ex.Message;}
                catalog.Add(entry);
            }
        }
    }
    ConfigArchive Contents(Entry entry){
        if(entry.Error!=null)throw new InvalidDataException(entry.Error);
        return entry.Legacy?engine.PrepareConfig(entry.Info.provider,draft,entry.Path):ConfigArchive.Load(entry.Path);
    }
    static string Tracked(ConfigRecord info){
        return String.Join("，",info.tracked.Select(k=>k.Key+" "+k.Value));
    }
    void ShowRows(){
        versions.BeginUpdate();versions.Items.Clear();var kind=filter.SelectedItem as Kind;
        foreach(var entry in catalog.OrderByDescending(i=>i.Info==null?"":i.Info.created)){
            if(kind!=null && kind.Id!=null && (entry.Info==null || kind.Id!=entry.Info.provider))continue;
            var row=new ListViewItem(Path.GetFileNameWithoutExtension(entry.Path)){Tag=entry};versions.Items.Add(row);
            row.SubItems.Add(entry.Info==null?"无法读取":entry.Info.title);
            if(entry.Info!=null){
                row.SubItems.Add(DateTimeOffset.Parse(entry.Info.created).ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss"));
                row.SubItems.Add(Tracked(entry.Info));
            }
        }
        versions.EndUpdate();ShowDetails();
    }
    void ShowDetails(){
        if(versions.SelectedItems.Count==0){details.Text="";return;}
        var e=Selected();details.Text=e.Info==null?e.Error:e.Info.enabled==null?"此备份未记录原环境插件版本":
            "启用的插件　"+String.Join("，",e.Info.enabled.Select(k=>k.Key+" "+k.Value));
    }
    Entry Selected(){
        if(versions.SelectedItems.Count==0)throw new IOException("请先选择一个备份。");
        return (Entry)versions.SelectedItems[0].Tag;
    }
    string NewPath(string fallback){
        string name=title.Text.Trim();
        if(name.Length==0 && fallback!=null)name=fallback+" "+DateTime.Now.ToString("yyyy-MM-dd HH-mm-ss");
        if(!Packages.Leaf(name))throw new IOException("请输入有效的备份标题。");
        return Path.Combine(folder,name+".rbackup");
    }
    void Restore(){
        var a=Contents(Selected());
        if(engine.RestoreConfig(a,draft,Confirm)){
            MessageBox.Show(this,a.Info.provider=="modifier-manager" && draft!=null?"已载入修饰键草稿，返回设置窗口后点「确定」生效。":"已恢复。",Text);
            RefreshCatalog(null);
        }
    }
    void Import(){
        using(var f=new OpenFileDialog{Filter="配置备份|*.rbackup;*.skeys;*.smods;*.rac"}){
            if(f.ShowDialog(this)!=DialogResult.OK)return;
            string ext=Path.GetExtension(f.FileName).ToLowerInvariant(),dest=NewPath(Path.GetFileNameWithoutExtension(f.FileName));
            if(ext==".rbackup")ConfigArchive.Load(f.FileName).Save(dest);
            else engine.CaptureConfig(dest,ext==".smods"?"modifier-manager":"shortcut-backup",draft,f.FileName);
            RefreshCatalog(null);
        }
    }
    void Export(){
        var entry=Selected();var archive=Contents(entry);
        bool keys=archive.Info.provider=="shortcut-backup",mods=archive.Info.provider=="modifier-manager";
        using(var f=new SaveFileDialog{FileName=Path.GetFileNameWithoutExtension(entry.Path),
            Filter="配置备份|*.rbackup"+(keys?"|快捷键备份|*.skeys|原生快捷键配置|*.rac":mods?"|修饰键备份|*.smods":"")}){
            if(f.ShowDialog(this)!=DialogResult.OK)return;
            engine.ExportConfig(archive,f.FileName,f.FilterIndex);
        }
    }
}
