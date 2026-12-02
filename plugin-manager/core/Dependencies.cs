using System;
using System.IO;
using System.Linq;
using System.Collections.Generic;
using System.Text.RegularExpressions;

internal sealed class Dependency {
    public string id;
    public VersionRange[] ranges;
}
internal sealed class VersionRange {
    public string minimum,maximum;
    public bool includeMinimum=true,includeMaximum=false;

    static Version Parse(string text){
        Version version;
        if(!Regex.IsMatch(text,@"\A[0-9]+\.[0-9]+(?:\.[0-9]+)?\z") || !Version.TryParse(text,out version))
            throw new InvalidDataException("无效的依赖版本："+text);
        return new Version(version.Major,version.Minor,Math.Max(version.Build,0));
    }
    internal bool Matches(string text){
        var version=Parse(text);
        var lower=minimum==null?null:Parse(minimum);
        var upper=maximum==null?null:Parse(maximum);
        if(lower!=null && upper!=null && (lower>upper || (lower==upper && !(includeMinimum && includeMaximum))))
            throw new InvalidDataException("前置插件版本范围为空。");
        return (lower==null || version>lower || (includeMinimum && version==lower)) &&
               (upper==null || version<upper || (includeMaximum && version==upper));
    }
    public override string ToString(){return (includeMinimum?"[":"(")+(minimum??"−∞")+", "+(maximum??"∞")+(includeMaximum?"]":")");}
}
internal static class Dependencies {
    internal static void CheckManifest(Plugin p){
        var seen=new HashSet<string>();
        foreach(var d in (p.requires??new Dependency[0]).Concat(p.optionalRequires??new Dependency[0])){
            if(d==null || !Packages.Id(d.id) || d.id==p.id || !seen.Add(d.id) || (d.ranges!=null && d.ranges.Length==0))
                throw new InvalidDataException("无效的前置插件声明："+p.id);
            foreach(var r in d.ranges??new VersionRange[0]){
                if(r==null)throw new InvalidDataException("无效的前置插件范围。");
                r.Matches("0.0.0");
            }
        }
    }
    internal static IEnumerable<Plugin> AvailableOptional(Plugin p, Selection selection){
        foreach(var d in p.optionalRequires??new Dependency[0]){
            Plugin target;
            if(selection.enabled.Contains(d.id) && selection.plugins.TryGetValue(d.id,out target) &&
               (d.ranges==null || d.ranges.Any(r=>r.Matches(target.version))))yield return target;
        }
    }
    internal static List<Plugin> Ordered(Selection selection){
        var remaining=selection.enabled.Select(id=>selection.plugins[id]).OrderBy(p=>p.order).ThenBy(p=>p.id,StringComparer.Ordinal).ToList();
        foreach(var p in remaining)foreach(var d in p.requires??new Dependency[0]){
            Plugin dep;
            if(!selection.plugins.TryGetValue(d.id,out dep) || !selection.enabled.Contains(d.id) ||
               (d.ranges!=null && !d.ranges.Any(r=>r.Matches(dep.version))))
                throw new InvalidDataException(p.name+" 需要启用 "+d.id+" "+(d.ranges==null?"（任意版本）":String.Join(" ∪ ",d.ranges.Select(r=>r.ToString())))+
                    "。当前："+(dep==null?"未安装":dep.version+(selection.enabled.Contains(d.id)?"":"（已停用）")));
        }
        var order=new List<Plugin>();
        var done=new HashSet<string>();
        while(remaining.Count!=0){
            var next=remaining.FirstOrDefault(p=>p.requires==null || p.requires.All(d=>done.Contains(d.id)));
            if(next==null)throw new InvalidDataException("前置插件形成循环："+String.Join("、",remaining.Select(p=>p.id)));
            remaining.Remove(next);done.Add(next.id);order.Add(next);
        }
        return order;
    }
}
