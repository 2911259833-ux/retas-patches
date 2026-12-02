using System;
using System.IO;
using System.Linq;
using System.Text;

internal sealed partial class Engine {
    static string[] EnvironmentIds(ConfigArchive archive){
        byte[] payload=archive.Data;
        var enabled=Json.Deserialize<string[]>(Encoding.UTF8.GetString(payload));
        if(enabled==null || enabled.Any(id=>!Packages.Id(id)) || enabled.Distinct().Count()!=enabled.Length)
            throw new InvalidDataException("备份中的插件启用列表无效。");
        if(archive.Info.enabled==null || !archive.Info.enabled.Keys.OrderBy(x=>x).SequenceEqual(enabled.OrderBy(x=>x)))
            throw new InvalidDataException("插件启用列表与备份清单不一致。");
        return enabled;
    }
    void RestoreEnvironment(Selection current,string[] enabled,Func<string,bool> confirm){
        var absent=enabled.Where(id=>!current.plugins.ContainsKey(id)).ToArray();
        if(absent.Length!=0)throw new IOException("请先安装备份所需的插件："+String.Join("、",absent));
        var next=current.Duplicate();
        next.enabled.Clear();next.enabled.UnionWith(enabled);
        if(WarnExtended(next,current) && !confirm(ExtendedWarning))throw new OperationCanceledException("已取消恢复。");
        ApplyLocked(next,Current(),false,false);
    }
}
