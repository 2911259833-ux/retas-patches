using System;
using System.IO;
using System.Drawing;
using System.Windows.Forms;
using System.Linq;

internal sealed class ShortcutBackupWindow:Form {
    readonly Engine engine;
    readonly ListView versions=new ListView();
    readonly TextBox title=new TextBox();
    readonly Label location=new Label();
    readonly string preference=Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),"RETAS","shortcut-backup-folder.txt");
    string folder;
    internal ShortcutBackupWindow(Engine engine){
        this.engine=engine;
        Text="快捷键备份";StartPosition=FormStartPosition.CenterParent;MinimumSize=new Size(650,370);
        ClientSize=new Size(730,400);Font=new Font("Microsoft YaHei UI",9);
        folder=File.Exists(preference)?File.ReadAllText(preference):Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.MyDocuments),"Stylos 快捷键备份");
        var root=new TableLayoutPanel{Dock=DockStyle.Fill,Padding=new Padding(12),ColumnCount=1,RowCount=5};
        foreach(int i in new[]{0,1,2,3,4})root.RowStyles.Add(new RowStyle(i==3?SizeType.Percent:SizeType.AutoSize,i==3?100:0));
        Controls.Add(root);
        var path=Bar(root,0);Add(path,"选择备份位置…",delegate{
            using(var pick=new FolderBrowserDialog{SelectedPath=Directory.Exists(folder)?folder:""}){
                if(pick.ShowDialog(this)!=DialogResult.OK)return;
                Directory.CreateDirectory(Path.GetDirectoryName(preference));File.WriteAllText(preference,pick.SelectedPath);
                folder=pick.SelectedPath;RefreshFiles();
            }
        });
        location.AutoSize=true;path.Controls.Add(location);
        var create=Bar(root,1);create.Controls.Add(new Label{Text="版本标题",AutoSize=true,Margin=new Padding(3,7,3,0)});
        title.Width=200;create.Controls.Add(title);
        Add(create,"新建备份",delegate{engine.SaveKeys(NewPath(null),null);RefreshFiles();});
        Add(create,"导入…",delegate{
            using(var f=new OpenFileDialog{Filter="快捷键配置或备份|*.rac;*.skeys"}){
                if(f.ShowDialog(this)!=DialogResult.OK)return;
                engine.SaveKeys(NewPath(Path.GetFileNameWithoutExtension(f.FileName)),f.FileName);RefreshFiles();
            }
        });
        root.Controls.Add(new Label{Text="备份读取已保存的快捷键。恢复前请退出 Stylos。",AutoSize=true},0,2);
        versions.View=View.Details;versions.FullRowSelect=true;versions.HideSelection=false;versions.MultiSelect=false;versions.Dock=DockStyle.Fill;
        versions.Columns.Add("标题 / 版本",320);versions.Columns.Add("创建日期",200);root.Controls.Add(versions,0,3);
        var actions=Bar(root,4);
        Add(actions,"恢复所选版本…",delegate{var file=Selected();
            if(Confirm("用「"+Path.GetFileNameWithoutExtension(file)+"」替换当前快捷键？")){engine.RestoreKeys(file);MessageBox.Show(this,"已恢复，下次启动 Stylos 生效。",Text);}
        });
        Add(actions,"导出…",delegate{var file=Selected();
            using(var f=new SaveFileDialog{Filter="完整快捷键备份|*.skeys|原生快捷键配置|*.rac",FileName=Path.GetFileNameWithoutExtension(file)}){
                if(f.ShowDialog(this)==DialogResult.OK){
                    engine.ExportKeys(file,f.FileName,f.FilterIndex==2);
                }
            }
        });
        Add(actions,"重命名",delegate{string prior=Selected();File.Move(prior,NewPath(null));RefreshFiles();});
        Add(actions,"删除…",delegate{string file=Selected();if(Confirm("删除备份「"+Path.GetFileNameWithoutExtension(file)+"」？")){File.Delete(file);RefreshFiles();}});
        RefreshFiles();
    }
    bool Confirm(string message){return MessageBox.Show(this,message,Text,MessageBoxButtons.YesNo,MessageBoxIcon.Question,MessageBoxDefaultButton.Button2)==DialogResult.Yes;}
    static FlowLayoutPanel Bar(TableLayoutPanel panel,int row){var bar=new FlowLayoutPanel{Dock=DockStyle.Fill,AutoSize=true};panel.Controls.Add(bar,0,row);return bar;}
    void Add(FlowLayoutPanel panel,string text,Action action){
        var b=new Button{Text=text,AutoSize=true};panel.Controls.Add(b);
        b.Click+=(s,e)=>{try{action();}catch(Exception ex){MessageBox.Show(this,ex.Message,Text,MessageBoxButtons.OK,MessageBoxIcon.Warning);}};
    }
    string Selected(){if(versions.SelectedItems.Count==0)throw new IOException("请先选择备份版本。");return (string)versions.SelectedItems[0].Tag;}
    string NewPath(string fallback){
        string name=title.Text.Trim();
        if(name.Length==0)name=(fallback==null?"":fallback+" ")+DateTime.Now.ToString("yyyy-MM-dd HH-mm-ss");
        if(!Packages.Leaf(name))throw new IOException("请输入有效的备份标题。");
        return Path.Combine(folder,name+".skeys");
    }
    static DateTimeOffset BackupDate(string file){
        try{ShortcutSnapshot info;Engine.ReadKeys(file,out info);return DateTimeOffset.Parse(info.created);}
        catch(InvalidDataException){return DateTimeOffset.MinValue;}
        catch(ArgumentException){return DateTimeOffset.MinValue;}
        catch(InvalidOperationException){return DateTimeOffset.MinValue;}
        catch(IOException){return DateTimeOffset.MinValue;}
    }
    void RefreshFiles(){
        location.Text=folder;versions.Items.Clear();
        if(!Directory.Exists(folder))return;
        foreach(var item in Directory.GetFiles(folder,"*.skeys").Select(f=>new{file=f,date=BackupDate(f)}).OrderByDescending(f=>f.date)){
            var row=new ListViewItem(Path.GetFileNameWithoutExtension(item.file)){Tag=item.file};versions.Items.Add(row);
            row.SubItems.Add(item.date==DateTimeOffset.MinValue?"无法读取此备份":item.date.ToLocalTime().ToString("yyyy-MM-dd HH:mm:ss"));
        }
    }
}
