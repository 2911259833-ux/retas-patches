using System;
using System.Collections.Generic;
using System.Windows.Forms;
using System.Drawing;
using System.IO;
using System.Linq;
using System.Runtime.InteropServices;
using System.Diagnostics;
using System.Text;
using System.Threading;
using System.Threading.Tasks;

internal sealed class ManagerWindow:Form {
    readonly Engine engine;Selection saved,draft;
    readonly ListView list=new ListView();readonly Label status=new Label();
    readonly Button enable=new Button(),remove=new Button(),settings=new Button(),apply=new Button();
    readonly System.Windows.Forms.Timer timer=new System.Windows.Forms.Timer();
    readonly Button startStylos=new Button(),closeStylos=new Button();
    readonly Button backupKeys=new Button();
    PluginFilter filter=new PluginFilter();
    DependencyIndex dependencies;
    int sortColumn;
    bool descending;
    static readonly StringComparer labelOrder=StringComparer.Create(System.Globalization.CultureInfo.GetCultureInfo("zh-CN"),true);
    readonly Button clearFilter=new Button();
    readonly Label filterCount=new Label{AutoSize=true,Margin=new Padding(6,7,0,0)};
    bool waiting,bridgeUpdate,busy;
    [DllImport("user32",CharSet=CharSet.Unicode)]static extern uint RegisterWindowMessage(string message);
    [DllImport("user32")]static extern IntPtr SendMessageTimeout(IntPtr w,uint m,IntPtr op,IntPtr arg,uint flags,uint timeout,out IntPtr result);
    delegate bool EnumWindow(IntPtr window,IntPtr arg);
    [DllImport("user32")]static extern bool EnumWindows(EnumWindow callback,IntPtr arg);
    [DllImport("user32")]static extern uint GetWindowThreadProcessId(IntPtr window,out uint pid);
    [DllImport("user32",CharSet=CharSet.Unicode)]static extern int GetClassName(IntPtr window,StringBuilder name,int length);
    [DllImport("user32")]static extern bool IsWindowEnabled(IntPtr window);
    [DllImport("user32")]static extern bool PostMessage(IntPtr window,uint message,IntPtr wp,IntPtr lp);
    static IntPtr StylosFrame(Process process){
        // Floating palettes can also look like main windows to Process.MainWindowHandle.
        IntPtr frame=IntPtr.Zero;
        var name=new StringBuilder(64);
        EnumWindows(delegate(IntPtr window,IntPtr unused){
            uint pid;
            GetWindowThreadProcessId(window,out pid);
            if(pid!=process.Id || GetClassName(window,name,name.Capacity)==0 || name.ToString()!="DrawFrameWnd")return true;
            frame=window;return false;
        },IntPtr.Zero);
        return frame;
    }
    public ManagerWindow(Engine e){
        engine=e;saved=e.Read();draft=saved.Duplicate();
        bridgeUpdate=e.BridgeUpdatePending();
        if(bridgeUpdate && !e.Running()){e.UpgradeBridge();bridgeUpdate=false;saved=e.Read();draft=saved.Duplicate();}
        Text="Stylos 插件管理器 "+Engine.Version;StartPosition=FormStartPosition.CenterScreen;MinimumSize=new Size(690,450);ClientSize=new Size(900,495);
        Font=new Font("Microsoft YaHei UI",9);AutoScaleMode=AutoScaleMode.Dpi;
        var root=new TableLayoutPanel{Dock=DockStyle.Fill,Padding=new Padding(12),ColumnCount=1,RowCount=6};
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));root.RowStyles.Add(new RowStyle(SizeType.Percent,100));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));root.RowStyles.Add(new RowStyle(SizeType.AutoSize));root.RowStyles.Add(new RowStyle(SizeType.AutoSize));Controls.Add(root);
        var hostBar=new TableLayoutPanel{ColumnCount=3,RowCount=1,AutoSize=true,Dock=DockStyle.Fill};
        hostBar.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100));
        hostBar.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));hostBar.ColumnStyles.Add(new ColumnStyle(SizeType.AutoSize));
        root.Controls.Add(hostBar,0,0);
        var dir=new Label{Text=e.Dir,AutoEllipsis=true,Dock=DockStyle.Fill,TextAlign=ContentAlignment.MiddleLeft};
        hostBar.Controls.Add(dir,0,0);
        startStylos.Text="启动 Stylos";startStylos.AutoSize=true;startStylos.Click+=(s,a)=>Guard(delegate{engine.StartStylos();UpdateHostButtons();});
        closeStylos.Text="关闭 Stylos";closeStylos.AutoSize=true;closeStylos.Click+=(s,a)=>Guard(CloseStylos);
        hostBar.Controls.Add(startStylos,1,0);hostBar.Controls.Add(closeStylos,2,0);
        list.View=View.Details;list.FullRowSelect=true;list.HideSelection=false;list.MultiSelect=false;list.Dock=DockStyle.Fill;
        var filters=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Fill};
        root.Controls.Add(filters,0,1);
        Button(filters,new Button(),"筛选…",delegate{
            using(var dialog=new PluginFilterWindow(Catalog(),filter)){
                if(dialog.ShowDialog(this)==DialogResult.OK){filter=dialog.Result;RefreshRows();}
            }
        });
        Button(filters,clearFilter,"清除筛选",delegate{filter=new PluginFilter();RefreshRows();});
        filters.Controls.Add(filterCount);
        list.Columns.Add("插件",236);list.Columns.Add("版本",80);list.Columns.Add("状态",75);list.Columns.Add("待应用",93);
        list.Columns.Add("依赖于",190);list.Columns.Add("标签",130);list.Columns.Add("作者",95);
        foreach(ColumnHeader column in list.Columns)column.Tag=column.Text;
        list.ColumnClick+=(sender,args)=>{
            descending=args.Column==sortColumn && !descending;
            sortColumn=args.Column;
            RefreshRows();
        };
        root.Controls.Add(list,0,2);
        var rowMenu=new ContextMenuStrip();
        var dependents=rowMenu.Items.Add("筛选依赖此插件的插件（含本体）",null,(s,a)=>{
            var p=Selected();if(p==null)return;
            filter=new PluginFilter{parent=p.id};RefreshRows();
        });
        var backupPlugin=rowMenu.Items.Add("备份此插件…",null,(s,a)=>Guard(delegate{
            RequireSaved();var p=Selected();
            using(var f=new SaveFileDialog{Filter="插件备份|*.zip",FileName="Stylos-"+p.id+"-Backup.zip"})
                if(f.ShowDialog(this)==DialogResult.OK)engine.BackupPlugin(f.FileName,p.id);
        }));
        rowMenu.Opening+=(s,a)=>{
            var p=Selected();a.Cancel=p==null;
            dependents.Enabled=p!=null && dependencies.HasChildren(p.id);
            backupPlugin.Enabled=p!=null && saved.plugins.ContainsKey(p.id);
        };
        list.ContextMenuStrip=rowMenu;
        var bar=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Fill,WrapContents=true};root.Controls.Add(bar,0,3);
        var add=new Button();Button(bar,add,"从安装包安装…",delegate{
            using(var f=new OpenFileDialog{Filter="Stylos 插件或合集 ZIP|*.zip",Multiselect=true,Title="选择插件安装包或分发合集"}){
                if(f.ShowDialog(this)!=DialogResult.OK)return;
                ImportPackages(f.FileNames);
            }
        });
        AllowDrop=true;
        DragEnter+=(s,a)=>{
            var files=a.Data.GetData(DataFormats.FileDrop) as string[];
            a.Effect=!busy && !waiting && (a.AllowedEffect & DragDropEffects.Copy)!=0 && files!=null && files.Length>0 &&
                files.All(f=>String.Equals(Path.GetExtension(f),".zip",StringComparison.OrdinalIgnoreCase) && File.Exists(f))
                ? DragDropEffects.Copy : DragDropEffects.None;
        };
        DragDrop+=(s,a)=>{
            var files=a.Data.GetData(DataFormats.FileDrop) as string[];
            if(!busy && !waiting && files!=null && files.Length>0)Guard(()=>ImportPackages(files));
        };
        Button(bar,enable,"启用",delegate{var p=Selected();if(p!=null){engine.Edit(draft,p,draft.enabled.Contains(p.id)?"disable":"enable");RefreshRows();}});
        Button(bar,remove,"卸载",delegate{var p=Selected();if(p!=null){engine.Edit(draft,p,"uninstall");RefreshRows();}});
        Button(bar,settings,"打开设置",OpenSettings);
        Button(bar,apply,"应用更改",delegate{if(waiting){waiting=false;RefreshRows();return;}if(e.Running()){waiting=true;RefreshRows();}else Commit();});
        status.AutoSize=true;status.Dock=DockStyle.Fill;status.Padding=new Padding(2,4,0,0);root.Controls.Add(status,0,5);
        var maintenance=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Fill,WrapContents=true};root.Controls.Add(maintenance,0,4);
        Button(maintenance,new Button(),"在线检查更新…",CheckOnline);
        Button(maintenance,new Button(),"从包更新管理器…",delegate{Maintenance(false);});
        Button(maintenance,new Button(),"备份全部插件…",delegate{
            RequireSaved();
            using(var f=new SaveFileDialog{Filter="插件备份|*.zip",FileName="Stylos-Plugins-Backup.zip"}){
                if(f.ShowDialog(this)==DialogResult.OK){engine.Backup(f.FileName);status.Text="备份已保存。";}
            }
        });
        Button(maintenance,new Button(),"恢复备份…",delegate{
            RequireSaved();
            using(var f=new OpenFileDialog{Filter="插件备份|*.zip"}){
                if(f.ShowDialog(this)!=DialogResult.OK)return;
                if(MessageBox.Show(this,"恢复备份中的版本和启停状态？完整备份会替换插件列表，单插件备份只更新该项及其互斥项。",Text,MessageBoxButtons.YesNo)!=DialogResult.Yes)return;
                string path=f.FileName;
                RunOperation("正在校验并恢复备份…",()=>engine.RestoreBackup(path,
                    ()=> (bool)Invoke(new Func<bool>(()=>MessageBox.Show(this,Engine.ExtendedWarning,Text,MessageBoxButtons.OKCancel,MessageBoxIcon.Warning)==DialogResult.OK)),
                    (message,items)=>(bool)Invoke(new Func<bool>(()=>ReviseRestore(message,items)))),restored=>{
                    if(restored==null){status.Text="已取消恢复。";return;}
                    saved=restored;draft=saved.Duplicate();RefreshRows();status.Text="备份已按所选启停状态恢复。";
                });
            }
        });
        Button(maintenance,new Button(),"校验受管文件…",delegate{MessageBox.Show(this,engine.Verify(),Text);});
        Button(maintenance,new Button(),"卸载管理器…",delegate{Maintenance(true);});
        Button(maintenance,backupKeys,"配置备份…",delegate{
            RequireSaved();
            using(Form window=Engine.ConfigEnabled(saved)?(Form)new ConfigBackupWindow(engine,null):new ShortcutBackupWindow(engine))window.ShowDialog(this);
            saved=engine.Read();draft=saved.Duplicate();RefreshRows();
        });
        list.SelectedIndexChanged+=(s,a)=>UpdateActions();
        list.DoubleClick+=(s,a)=>{if(settings.Enabled)Guard(OpenSettings);};
        timer.Interval=800;timer.Tick+=(s,a)=>{
            if(busy)return;
            if(waiting && !engine.Running()){waiting=false;Guard(Commit);}
            UpdateHostButtons();
        };
        UpdateHostButtons();timer.Start();
        FormClosed+=(s,a)=>timer.Dispose();
        FormClosing+=(s,a)=>{if(busy || (Dirty() && MessageBox.Show(this,"尚有未应用的更改。放弃更改并关闭？",Text,MessageBoxButtons.YesNo,MessageBoxIcon.Question)!=DialogResult.Yes))a.Cancel=true;};
        RefreshRows();
    }
    void ImportPackages(string[] files){
        RunOperation("正在读取插件包…",()=>Packages.FromFiles(files,true),ImportSelection);
    }
    void ImportSelection(PackageSelection input){
        if(input.managerUpdate!=null){ConfirmUpdate(input.managerUpdate);return;}
        var next=draft.Duplicate();foreach(var plugin in input.plugins)engine.Edit(next,plugin,"install");
        draft=next;RefreshRows();
        var hints=input.plugins.Where(p=>!saved.plugins.ContainsKey(p.id) && !String.IsNullOrWhiteSpace(p.installHint)).Select(p=>p.installHint);
        status.Text=String.Join(" ",new[]{"已读取 "+input.plugins.Count+" 个插件。"+input.Notice}.Concat(hints));
    }
    async void RunOperation<T>(string message,Func<T> work,Action<T> complete){
        if(busy)return;
        busy=true;Controls[0].Enabled=false;UseWaitCursor=true;status.Text=message;
        try{
            T result=default(T);
            try{
                bool stale=false;
                try{result=await Task.Run(work);}catch(SelectionChangedException){stale=true;}
                if(stale){
                    saved=await Task.Run(()=>engine.Read());draft=saved.Duplicate();RefreshRows();
                    throw new IOException("其他操作已改变插件状态。列表已刷新，请重新选择。");
                }
            }
            finally{UseWaitCursor=false;Controls[0].Enabled=true;busy=false;}
            complete(result);
        }catch(Exception ex){MessageBox.Show(this,ex.Message,Text,MessageBoxButtons.OK,MessageBoxIcon.Warning);UpdateActions();}
    }
    async void CheckOnline(){
        try{
            RequireSaved();Enabled=false;status.Text="正在检查官方发行包…";
            string package=await Task.Run(()=>engine.FetchLatest());
            ConfirmUpdate(package);
        }catch(Exception ex){if(!IsDisposed)MessageBox.Show(this,ex.Message,Text);}
        finally{if(!IsDisposed){Enabled=true;UpdateActions();}}
    }
    void RequireSaved(){if(waiting || Dirty())throw new IOException("请先应用当前更改，或关闭窗口放弃草稿。");}
    void ConfirmUpdate(string package){
        RequireSaved();
        var next=engine.CheckUpdate(package);
        if(MessageBox.Show(this,"更新管理器至 "+next.version+"？已安装的插件和启停状态会保留。",Text,MessageBoxButtons.YesNo)==DialogResult.Yes &&
            engine.StartMaintenance(package,true))Close();
    }
    void Maintenance(bool remove){
        RequireSaved();
        if(remove){
            if(MessageBox.Show(this,"卸载本目录的管理器和所有受管插件，并恢复基线主程序？插件备份和个人设置会保留。",Text,
                MessageBoxButtons.YesNo,MessageBoxIcon.Warning,MessageBoxDefaultButton.Button2)!=DialogResult.Yes)return;
            if(engine.StartMaintenance(null,true))Close();
        }else using(var f=new OpenFileDialog{Title="选择新版管理器发行包",Filter="管理器 ZIP|*.zip"}){
            if(f.ShowDialog(this)!=DialogResult.OK)return;
            ConfirmUpdate(f.FileName);
        }
    }
    bool ReviseRestore(string failure,List<RestoreItem> items){
        using(var dialog=new Form{Text="调整备份恢复",StartPosition=FormStartPosition.CenterParent,MinimizeBox=false,
            MinimumSize=new Size(500,350),ClientSize=new Size(640,430)}){
            var layout=new TableLayoutPanel{Dock=DockStyle.Fill,Padding=new Padding(12),RowCount=4,ColumnCount=1};
            layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent,100));
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute,66));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            layout.RowStyles.Add(new RowStyle(SizeType.Percent,100));
            layout.RowStyles.Add(new RowStyle(SizeType.AutoSize));
            dialog.Controls.Add(layout);
            layout.Controls.Add(new TextBox{ReadOnly=true,Multiline=true,ScrollBars=ScrollBars.Vertical,Dock=DockStyle.Fill,Text=failure},0,0);
            layout.Controls.Add(new Label{AutoSize=true,Dock=DockStyle.Fill,Text="勾选本次要停用的插件。标为「跳过备份包」的项目会保留本机已有版本并停用，尚未安装的会略过。"},0,1);
            var list=new CheckedListBox{Dock=DockStyle.Fill,CheckOnClick=true,HorizontalScrollbar=true,AccessibleName="本次停用或跳过的插件"};
            foreach(var item in items.Where(i=>i.entry.enabled || i.error!=null))list.Items.Add(item,item.excluded);
            layout.Controls.Add(list,0,2);
            var buttons=new FlowLayoutPanel{AutoSize=true,Dock=DockStyle.Fill,FlowDirection=FlowDirection.RightToLeft};
            var cancel=new Button{Text="取消恢复",AutoSize=true,DialogResult=DialogResult.Cancel};
            var retry=new Button{Text="继续恢复",AutoSize=true,DialogResult=DialogResult.OK,Enabled=false};
            list.ItemCheck+=(sender,e)=>{
                retry.Enabled=Enumerable.Range(0,list.Items.Count).Any(i=>
                    (i==e.Index?e.NewValue==CheckState.Checked:list.GetItemChecked(i))!=((RestoreItem)list.Items[i]).excluded);
            };
            buttons.Controls.Add(cancel);buttons.Controls.Add(retry);layout.Controls.Add(buttons,0,3);
            dialog.AcceptButton=retry;dialog.CancelButton=cancel;
            if(dialog.ShowDialog(this)!=DialogResult.OK)return false;
            for(int i=0;i<list.Items.Count;i++)((RestoreItem)list.Items[i]).excluded=list.GetItemChecked(i);
            return true;
        }
    }
    void Button(FlowLayoutPanel panel,Button b,string title,Action action){b.Text=title;b.AutoSize=true;b.Click+=(s,a)=>Guard(action);panel.Controls.Add(b);}
    void Guard(Action action){try{action();}catch(Exception ex){MessageBox.Show(this,ex.Message,Text,MessageBoxButtons.OK,MessageBoxIcon.Warning);UpdateActions();}}
    Plugin Selected(){return list.SelectedItems.Count==0?null:(Plugin)list.SelectedItems[0].Tag;}
    static string State(Selection s,Plugin p){return s.enabled.Contains(p.id)?"已启用":s.plugins.ContainsKey(p.id)?"已停用":"未安装";}
    bool Dirty(){return bridgeUpdate || !saved.Same(draft);}
    Plugin[] Catalog(){return draft.plugins.Values.Concat(saved.plugins.Values.Where(p=>!draft.plugins.ContainsKey(p.id))).OrderBy(p=>p.name).ToArray();}
    static int CompareVersions(string a,string b){
        if(a=="—" || b=="—")return (a!="—").CompareTo(b!="—");
        var left=a.Split('.');
        var right=b.Split('.');
        for(int i=0;i<left.Length;i++){
            string x=left[i].TrimStart('0'),y=right[i].TrimStart('0');
            int result=x.Length.CompareTo(y.Length);
            if(result==0)result=String.CompareOrdinal(x,y);
            if(result!=0)return result;
        }
        return 0;
    }
    int CompareRows(ListViewItem left,ListViewItem right){
        string a=left.SubItems[sortColumn].Text,b=right.SubItems[sortColumn].Text;
        int result;
        if(sortColumn==1)result=CompareVersions(a,b);
        else if(sortColumn==3)result=(a.Length!=0).CompareTo(b.Length!=0);
        else result=labelOrder.Compare(a,b);
        if(result==0)result=labelOrder.Compare(left.Text,right.Text);
        if(result==0)result=String.CompareOrdinal(((Plugin)left.Tag).id,((Plugin)right.Tag).id);
        return descending?-Math.Sign(result):result;
    }
    void RefreshRows(){
        var selected=Selected();list.BeginUpdate();list.Items.Clear();list.ShowItemToolTips=true;
        foreach(ColumnHeader column in list.Columns)
            column.Text=(string)column.Tag+(column.Index==sortColumn?(descending?" ▼":" ▲"):"");
        var catalog=Catalog();
        dependencies=new DependencyIndex(catalog);
        var rows=new List<ListViewItem>();
        foreach(var p in filter.Rows(catalog,dependencies)){var item=new ListViewItem(p.name){Tag=p};item.SubItems.Add(saved.Label(p));item.SubItems.Add(State(saved,p));string want=State(draft,p);
            Plugin previous;
            bool changedPackage=draft.plugins.ContainsKey(p.id) && (!saved.plugins.TryGetValue(p.id,out previous) || previous.hash!=p.hash);
            item.SubItems.Add(changedPackage ? want+" "+draft.Label(p) : want==State(saved,p)?"":want);
            string required=dependencies.Describe(p);item.SubItems.Add(required);
            if(required.Length!=0)item.ToolTipText="依赖于："+required;
            item.SubItems.Add(String.Join("、",p.tags??new string[0]));item.SubItems.Add(String.Join("、",p.authors??new string[0]));
            if(p.optionalRequires!=null && p.optionalRequires.Length!=0){
                var matched=new HashSet<string>(Dependencies.AvailableOptional(p,draft).Select(dep=>dep.id));
                item.ToolTipText+=Environment.NewLine+"当前选择的可选依赖："+String.Join("、",p.optionalRequires.Select(dep=>
                    dep.id+(matched.Contains(dep.id)?"（版本匹配且已启用）":"（未匹配）")));
            }
            rows.Add(item);}
        rows.Sort(CompareRows);
        list.Items.AddRange(rows.ToArray());
        clearFilter.Enabled=filter.Active;filterCount.Text=filter.Active?(filter.parent==null?"":"依赖于 "+dependencies.Name(filter.parent)+"（含本体）　")+"显示 "+list.Items.Count+" / "+catalog.Length+" 个插件":"";
        list.EndUpdate();
        if(selected!=null){
            var row=rows.Find(item=>((Plugin)item.Tag).id==selected.id);
            if(row!=null){row.Selected=true;row.Focused=true;row.EnsureVisible();}
        }
        UpdateActions();
    }
    void UpdateActions(){
        var p=Selected();bool installed=p!=null && draft.plugins.ContainsKey(p.id);
        enable.Enabled=remove.Enabled=installed&&!waiting;enable.Text=p!=null && draft.enabled.Contains(p.id)?"停用":"启用";
        backupKeys.Enabled=!waiting && (Engine.ConfigEnabled(saved) || saved.enabled.Any(id=>saved.plugins[id].managerFeature=="shortcut-backup"));
        backupKeys.Text=Engine.ConfigEnabled(saved)?"配置备份…":"快捷键备份…";
        settings.Enabled=p!=null && !String.IsNullOrEmpty(p.settings) && saved.enabled.Contains(p.id);
        apply.Enabled=Dirty();apply.Text=waiting?"取消等待":"应用更改";
        status.Text=waiting?"等待 Stylos 退出。请保存画稿并正常关闭；管理器将自动应用。":bridgeUpdate?"管理器的画布模块已更新，请应用更改。":Dirty()?"更改尚未写入。":"";
    }
    void Commit(){
        if(Engine.WarnExtended(draft,saved) && MessageBox.Show(this,Engine.ExtendedWarning,Text,MessageBoxButtons.OKCancel,
            MessageBoxIcon.Warning,MessageBoxDefaultButton.Button2)!=DialogResult.OK){RefreshRows();return;}
        var changes=draft.Duplicate();
        RunOperation("正在校验并应用插件更改…",()=>{engine.Apply(changes);return changes;},applied=>{
            bridgeUpdate=false;saved=applied;draft=saved.Duplicate();RefreshRows();status.Text="已应用，重新打开 Stylos 后生效。";
        });
    }
    void UpdateHostButtons(){
        bool open=engine.VisitStylos()!=0;
        startStylos.Enabled=!open && !waiting;
        closeStylos.Enabled=open;
    }
    void CloseStylos(){
        int pending=0;
        engine.VisitStylos(p=>{
            IntPtr frame=StylosFrame(p);
            if(frame==IntPtr.Zero || !IsWindowEnabled(frame) || !PostMessage(frame,0x10,IntPtr.Zero,IntPtr.Zero))pending++;
        });
        status.Text=pending==0?"已请求关闭此安装的 Stylos。":"请等待 Stylos 启动完成或处理已打开的对话框，然后再次关闭。";
        UpdateHostButtons();
    }
    void OpenSettings(){
        var p=Selected();if(p==null)return;
        bool opened=false;
        engine.VisitStylos(proc=>{
            if(opened)return;
            IntPtr result,frame=StylosFrame(proc);
            if(frame!=IntPtr.Zero && SendMessageTimeout(frame,RegisterWindowMessage("RETAS.Stylos.DevKit.v1"),(IntPtr)6,(IntPtr)RegisterWindowMessage("RETAS.Stylos.Settings."+p.id),2,1500,out result)!=IntPtr.Zero)
                opened=result!=IntPtr.Zero;
        });
        if(opened)return;
        MessageBox.Show(this,"请先启动此目录的 Stylos，并关闭已经打开的模态对话框。",Text);
    }
}
internal static class Program{
    [STAThread] static int Main(string[] args){
        bool gui=args.Length==0;
        try{
            if(args.Length==2 && args[0]=="--finish-maintenance")return Engine.FinishMaintenance(args[1]);
            
            string exe=System.Reflection.Assembly.GetExecutingAssembly().Location, dir=Path.GetDirectoryName(exe);
            Application.EnableVisualStyles();Application.SetCompatibleTextRenderingDefault(false);
            if((args.Length==1 && (args[0]=="--config-backups" || args[0]=="--shortcut-backups")) ||
               (args.Length==2 && args[0]=="--modifier-draft")){
                gui=true;var target=new Engine(dir);
                if(Engine.ConfigEnabled(target.Read())){
                    string initial=args[0]=="--shortcut-backups"?"shortcut-backup":args.Length==2?"modifier-manager":null;
                    using(var window=new ConfigBackupWindow(target,initial,args.Length==2?args[1]:null))Application.Run(window);
                }else if(args[0]=="--shortcut-backups" && target.ShortcutBackupsEnabled()){
                    using(var window=new ShortcutBackupWindow(target))Application.Run(window);
                }else throw new IOException("请先安装并启用配置备份管理器。");
                return 0;
            }
            if(gui && !File.Exists(Path.Combine(dir,"Stylos.exe"))){
                using(var f=new OpenFileDialog{Filter="Stylos.exe|Stylos.exe",Title="选择 Stylos 安装目录"}){
                    if(f.ShowDialog()!=DialogResult.OK)return 0;dir=Path.GetDirectoryName(f.FileName);}
                var target=new Engine(dir);target.Recover();
                if(target.HasLegacy){
                    if(MessageBox.Show("迁移当前 0.1 安装？请选择所有已安装插件对应的完整新版 ZIP。管理器会保存旧版备份，并保留各插件原有的启停状态。", "迁移旧版插件",MessageBoxButtons.YesNo,MessageBoxIcon.Question)!=DialogResult.Yes)return 0;
                    using(var packages=new OpenFileDialog{Title="选择对应的新版插件 ZIP（没有插件时可取消）",Filter="插件 ZIP|*.zip",Multiselect=true}){
                        var chosen=packages.ShowDialog()==DialogResult.OK?packages.FileNames:new string[0];
                        if(chosen.Length==0 && MessageBox.Show("未选择替换包。只迁移没有安装插件的旧版宿主？","迁移旧版插件",
                            MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)!=DialogResult.Yes)return 0;
                        var input=Packages.FromFiles(chosen,false);
                        target.Migrate(input.plugins);
                        if(input.skipped.Count>0)MessageBox.Show("迁移已完成。"+input.Notice,"迁移旧版插件");
                    }
                }else target.Apply(target.Read(),true);
            }
            if(gui){var target=new Engine(dir);target.Recover();using(var mutex=new Mutex(false,"Local\\StylosPluginManager-"+Engine.Hash(System.Text.Encoding.Unicode.GetBytes(dir.ToUpperInvariant())).Substring(0,16))){
                if(!mutex.WaitOne(0)){MessageBox.Show("此目录的插件管理器已经打开。","Stylos");return 0;}
                try{Application.Run(new ManagerWindow(target));}finally{mutex.ReleaseMutex();}
            }return 0;}
            if(args.Length<2)throw new ArgumentException("--setup|--list <folder> | --install <folder> <zip> | --enable|--disable|--uninstall <folder> <id>");
            dir=File.Exists(args[1])?Path.GetDirectoryName(Path.GetFullPath(args[1])):args[1];var e=new Engine(dir);e.Recover();
            if(args[0]=="--migrate"){var input=Packages.FromFiles(args.Skip(2).ToArray(),false);e.Migrate(input.plugins);if(input.skipped.Count>0)Console.WriteLine(input.Notice);return 0;}
            if(args.Length==2 && args[0]=="--verify"){Console.WriteLine(e.Verify());return 0;}
            if(args.Length==3 && args[0]=="--backup-keys"){e.SaveKeys(args[2],null);return 0;}
            if(args.Length==3 && args[0]=="--restore-keys"){e.RestoreKeys(args[2]);return 0;}
            if(args.Length==4 && args[0]=="--import-keys"){e.SaveKeys(args[3],args[2]);return 0;}
            if(args.Length==4 && args[0]=="--backup"){e.BackupPlugin(args[2],args[3]);return 0;}
            if(args.Length==3 && args[0]=="--backup"){e.Backup(args[2]);return 0;}
            if(args.Length==3 && args[0]=="--restore"){e.RestoreBackup(args[2]);return 0;}
            if(args.Length>=5 && args[0]=="--restore" && args[3]=="--disable"){e.RestoreBackup(args[2],disable:args.Skip(4));return 0;}
            if(args.Length==2 && args[0]=="--update"){e.StartMaintenance(e.FetchLatest(),false);return 0;}
            if(args.Length==3 && args[0]=="--update"){e.StartMaintenance(args[2],false);return 0;}
            if(args.Length==2 && args[0]=="--self-uninstall"){e.StartMaintenance(null,false);return 0;}
            var state=e.Read();
            if(args[0]=="--list"){foreach(var p in state.plugins.Values)Console.WriteLine(p.id+" "+(state.enabled.Contains(p.id)?"enabled":"disabled")+" "+p.version);return 0;}
            if(args[0]=="--setup" && args.Length==2){e.Apply(state,true);return 0;}
            var previous=state.Duplicate();
            if(args[0]=="--install" && args.Length>=3){
                var input=Packages.FromFiles(args.Skip(2).ToArray(),true);
                if(input.managerUpdate!=null){e.StartMaintenance(input.managerUpdate,false);return 0;}
                foreach(var p in input.plugins)e.Edit(state,p,"install");
                if(input.skipped.Count>0)Console.WriteLine(input.Notice);
                foreach(var p in input.plugins.Where(p=>!previous.plugins.ContainsKey(p.id) && !String.IsNullOrWhiteSpace(p.installHint)))Console.WriteLine(p.installHint);
            }else{
                if(args.Length!=3)throw new ArgumentException("缺少插件 ID 或组件 ZIP。");
                e.Edit(state,state.plugins[args[2]],args[0].TrimStart('-'));
            }
            if(Engine.WarnExtended(state,previous))Console.Error.WriteLine(Engine.ExtendedWarning);
            e.Apply(state);return 0;
        }catch(Exception ex){if(gui)MessageBox.Show(ex.Message,"Stylos 插件管理器",MessageBoxButtons.OK,MessageBoxIcon.Warning);else Console.Error.WriteLine(ex.Message);return 1;}
    }
}
