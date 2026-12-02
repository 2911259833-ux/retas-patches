using System;
using System.IO;
using System.IO.Compression;
using System.Text;
using System.Linq;
using System.Collections.Generic;
using Microsoft.Win32;

internal sealed class ShortcutSnapshot {
    public string format,created,hash;
    public int? rotate,picker;
}
internal sealed partial class Engine {
    const string RotateValue="@rotation-binding",PickerValue="@picker-settings";
    const string RotateKey=@"Software\StylosHoldRotate",PickerKey=@"Software\RETAS\HoverPlanePicker";
    static byte[] ShortcutRegistry(string key){
        bool rotate=key==RotateValue;
        using(var reg=Registry.CurrentUser.OpenSubKey(rotate?RotateKey:PickerKey)){
            object value=reg==null?null:reg.GetValue(rotate?"Trigger":"Settings");
            if(value==null)return null;
            if(rotate && value is int)return BitConverter.GetBytes((int)value);
            if(!rotate && value is byte[] && ((byte[])value).Length==44)return (byte[])value;
            throw new InvalidDataException("无法读取插件快捷键："+key);
        }
    }
    static void SetShortcutRegistry(string key,byte[] bytes){
        bool rotate=key==RotateValue;
        using(var reg=Registry.CurrentUser.CreateSubKey(rotate?RotateKey:PickerKey)){
            string name=rotate?"Trigger":"Settings";
            if(bytes==null)reg.DeleteValue(name,false);
            else if(rotate && bytes.Length==4)reg.SetValue(name,BitConverter.ToInt32(bytes,0),RegistryValueKind.DWord);
            else if(!rotate && bytes.Length==44)reg.SetValue(name,bytes,RegistryValueKind.Binary);
            else throw new InvalidDataException("快捷键数据无效。");
        }
    }
    internal bool ShortcutBackupsEnabled(){
        var s=Read();return s.enabled.Any(id=>s.plugins[id].managerFeature=="shortcut-backup");
    }
    void RequireShortcutBackup(){
        if(!ShortcutBackupsEnabled())throw new IOException("请先安装并启用「快捷键备份」。");
    }
    static byte[] Rac(string file){
        if(!File.Exists(file) || new FileInfo(file).Length>4*1024*1024)throw new IOException("请选择有效的 shortcut.rac。");
        var bytes=File.ReadAllBytes(file);ShortcutBinding.Validate(bytes);return bytes;
    }
    static byte[] ArchiveKeys(byte[] rac,ShortcutSnapshot info){
        info.format="retas.shortcuts/1";info.hash=Hash(rac);
        using(var mem=new MemoryStream()){
            using(var zip=new ZipArchive(mem,ZipArchiveMode.Create,true)){
                AddMember(zip,"shortcut.rac",rac);AddMember(zip,"version.json",Encode(info));
            }
            return mem.ToArray();
        }
    }
    internal static byte[] ReadKeys(string path,out ShortcutSnapshot info){
        if(new FileInfo(path).Length>5*1024*1024)throw new InvalidDataException("快捷键备份过大。");
        using(var file=File.OpenRead(path))using(var zip=new ZipArchive(file,ZipArchiveMode.Read)){
            info=Json.Deserialize<ShortcutSnapshot>(Encoding.UTF8.GetString(ZipMember(zip,"version.json",8192)));
            byte[] rac=ZipMember(zip,"shortcut.rac",4*1024*1024);
            DateTimeOffset date;
            if(info==null || info.format!="retas.shortcuts/1" || Hash(rac)!=info.hash ||
               !DateTimeOffset.TryParse(info.created,out date) ||
               (info.picker.HasValue && (info.picker<0 || info.picker>0xfff)) ||
               (info.rotate.HasValue && (info.rotate<0 || info.rotate>0x107ff)))
                throw new InvalidDataException("快捷键备份校验失败。");
            ShortcutBinding.Validate(rac);return rac;
        }
    }
    internal void ExportKeys(string path,string destination,bool native){
        if(String.Equals(Path.GetFullPath(destination),profile,StringComparison.OrdinalIgnoreCase))
            throw new IOException("要替换当前配置，请使用「恢复所选版本」。");
        ShortcutSnapshot info;byte[] keys=ReadKeys(path,out info);
        Atomic(destination,native?keys:ArchiveKeys(keys,info));
    }
    internal static void NewArchive(string path,byte[] bytes){
        string folder=Path.GetDirectoryName(Path.GetFullPath(path));Directory.CreateDirectory(folder);
        string tmp=Path.Combine(folder,Guid.NewGuid().ToString("N")+".tmp");
        try{File.WriteAllBytes(tmp,bytes);File.Move(tmp,path);}finally{File.Delete(tmp);}
    }
    internal void SaveKeys(string path,string import){
        RequireShortcutBackup();
        using(var guard=Lock()){
            if(File.Exists(Journal))throw new IOException("请先恢复未完成的事务。");
            NewArchive(path,CaptureKeys(import));
        }
    }
    byte[] CaptureKeys(string import){
        if(import!=null && !import.EndsWith(".rac",StringComparison.OrdinalIgnoreCase)){
            ShortcutSnapshot data;byte[] imported=ReadKeys(import,out data);
            return ArchiveKeys(imported,data);
        }
        var info=new ShortcutSnapshot{created=DateTimeOffset.UtcNow.ToString("o")};
        if(import==null){
            byte[] rotate=Bytes(RotateValue),picker=Bytes(PickerValue);
            info.rotate=rotate==null?1:BitConverter.ToInt32(rotate,0);
            info.picker=picker==null?119:BitConverter.ToInt32(picker,4);
        }
        return ArchiveKeys(Rac(import??profile),info);
    }
    internal void RestoreKeys(string path){
        using(var guard=Lock()){
            RequireShortcutBackup();
            if(Running(true))throw new IOException("请先退出使用该用户快捷键的所有 Stylos。");
            Restore();
            RestoreKeysLocked(path);
        }
    }
    void RestoreKeysLocked(string path){
        ShortcutSnapshot info;
        var files=new Dictionary<string,byte[]>{{"@profile",ReadKeys(path,out info)}};
        if(info.rotate.HasValue)files[RotateValue]=BitConverter.GetBytes(info.rotate.Value);
        if(info.picker.HasValue){
            var settings=Bytes(PickerValue);
            if(settings==null){settings=new byte[44];settings[0]=1;}
            BitConverter.GetBytes(info.picker.Value).CopyTo(settings,4);files[PickerValue]=settings;
        }
        CommitFiles(files);
    }
}
