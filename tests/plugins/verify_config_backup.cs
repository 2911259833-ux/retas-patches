using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Text;
using System.Windows.Forms;

// Run against a disposable Stylos installation with the two backup features enabled.
// A third enabled package can be disabled between capture and restore.
internal static class VerifyConfigBackup {
    static void Check(bool ok){if(!ok)throw new Exception("Configuration backup assertion failed");}
    static byte[] ModifierDraft(bool space){
        // Native .smods header and a v2 profile with no rules.
        var raw=new byte[12];raw[0]=2;raw[4]=(byte)(space?16:0);uint crc=UInt32.MaxValue;
        foreach(byte b in raw){crc^=b;for(int i=0;i<8;++i)crc=(crc>>1)^((0u-(crc&1u))&0xedb88320u);}
        using(var buf=new MemoryStream())using(var writer=new BinaryWriter(buf)){
            writer.Write(0x31444f4d);writer.Write(raw.Length);writer.Write(~crc);writer.Write(DateTime.UtcNow.ToFileTimeUtc());writer.Write(raw);
            return buf.ToArray();
        }
    }
    static void VerifyProviders(Engine engine,string dir){
        string draft=Path.Combine(dir,"draft.smods"),save=Path.Combine(dir,"modifier.rbackup");
        File.WriteAllBytes(draft,ModifierDraft(true));engine.CaptureConfig(save,"modifier-manager",draft);
        var archive=ConfigArchive.Load(save);Check(archive.Info.tracked["空格键作为修饰键"]=="开启");
        byte[] off=ModifierDraft(false);File.WriteAllBytes(draft,off);
        Check(!engine.RestoreConfig(archive,draft,p=>{Check(p.Contains("空格键作为修饰键") && p.Contains("开启 → 关闭"));return false;}));
        Check(File.ReadAllBytes(draft).SequenceEqual(off));
        Check(engine.RestoreConfig(archive,draft,p=>true));
        Check(engine.PrepareConfig("modifier-manager",draft,null).Info.tracked["空格键作为修饰键"]=="关闭");
        string rac=Path.Combine(dir,"legacy.rac");
        using(var w=new BinaryWriter(File.Create(rac))){
            w.Write(Encoding.ASCII.GetBytes("CARC"));w.Write((short)256);w.Write(4);
            w.Write(Encoding.ASCII.GetBytes("SLTS"));w.Write(4);w.Write(0);w.Write(4);w.Write(0);
        }
        var keys=engine.PrepareConfig("shortcut-backup",null,rac);
        string exported=Path.Combine(dir,"exported.rac");engine.ExportConfig(keys,exported,3);
        Check(File.ReadAllBytes(rac).SequenceEqual(File.ReadAllBytes(exported)) && keys.Info.enabled==null);
        using(var window=new ConfigBackupWindow(engine,null)){
            var buttons=window.Controls[0].Controls.OfType<FlowLayoutPanel>().SelectMany(x=>x.Controls.OfType<Button>()).Select(x=>x.Text).ToArray();
            foreach(string label in new[]{"备份插件启用状态","备份修饰键配置","备份快捷键"})Check(buttons.Contains(label));
        }
    }
    [STAThread]
    static int Main(string[] args){
        var engine=new Engine(args[0],Path.Combine(args[1],"shortcut.rac"));
        string dir=args[1],archive=Path.Combine(dir,"environment.rbackup");
        VerifyProviders(engine,dir);
        engine.CaptureConfig(archive,"environment-backup",null);
        var old=ConfigArchive.Load(archive);
        var s=engine.Read();Check(old.Info.enabled.ContainsKey("environment-backup"));
        s.enabled.Remove("shortcut-backup");engine.Apply(s);
        Check(!engine.RestoreConfig(old,null,prompt=>{Check(prompt.Contains("shortcut-backup") && prompt.Contains("是否继续"));return false;}));
        Check(!engine.Read().enabled.Contains("shortcut-backup"));
        Check(engine.RestoreConfig(old,null,prompt=>true) && engine.Read().enabled.Contains("shortcut-backup"));
        old.Data=Encoding.UTF8.GetBytes("[]");
        try{engine.RestoreConfig(old,null,prompt=>true);return 1;}catch(InvalidDataException){}
        old=ConfigArchive.Load(archive);s=engine.Read();s.enabled.Remove("environment-backup");engine.Apply(s);
        try{engine.RestoreConfig(old,null,prompt=>true);return 2;}catch(IOException ex){Check(ex.Message==Engine.MissingProvider);}
        var delta=ConfigArchive.Differences(new Dictionary<string,string>{{"空格键作为修饰键","开启"}},
            new Dictionary<string,string>{{"空格键作为修饰键","关闭"}});
        Check(delta.Single().Contains("开启 → 关闭"));
        Console.WriteLine("PASS archive round trip, environment restore, decline, missing provider and tracker differences");
        return 0;
    }
}
