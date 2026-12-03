using System;
using System.Linq;
internal static class VerifyFilter {
    static void Check(bool result) { if (!result) throw new Exception("Filter contract failed"); }
    static void Main() {
        var combined = new Plugin { tags=new[]{"快捷键","修饰键"}, authors=new[]{"Richard","A"} };
        var single = new Plugin { tags=new[]{"修饰键"}, authors=new[]{"珠峰"} };
        var legacy = new Plugin();
        var root=new Plugin{id="root",name="Root"};
        var child=new Plugin{id="child",name="Child",requires=new[]{new Dependency{id="root"}}};
        var leaf=new Plugin{id="leaf",optionalRequires=new[]{new Dependency{id="child"}}};
        var lone=new Plugin{id="lone",requires=new[]{new Dependency{id="absent"}}};
        var catalog=new[]{root,child,leaf,lone};
        var index=new DependencyIndex(catalog);
        Check(index.Parents.Select(p=>p.id).OrderBy(id=>id).SequenceEqual(new[]{"child","root"}));
        var family=new PluginFilter{parent="root"};
        Check(family.Rows(catalog,index).SequenceEqual(new[]{root,child,leaf}));
        Check(index.Describe(leaf)=="Child（可选）");
        Check(!index.HasChildren("absent"));
        family.include.tags.Add("unmatched");
        Check(family.Rows(catalog,index).Single()==root);
        child.optionalRequires=new[]{new Dependency{id="leaf"}};
        Check(new DependencyIndex(catalog).Family("child").SetEquals(new[]{"child","leaf"}));
        var f = new PluginFilter();
        Check(f.Matches(legacy));
        f.include.tags.Add("修饰键"); f.include.authors.Add("richard");
        Check(f.Matches(combined) && !f.Matches(single) && !f.Matches(legacy));
        f.include.all=false;
        Check(f.Matches(single));
        f.exclude.tags.Add("快捷键"); f.exclude.authors.Add("珠峰");
        Check(!f.Matches(combined) && !f.Matches(single));
        f.exclude.all=true;
        Check(f.Matches(combined) && f.Matches(single));
        f.exclude.authors.Clear(); f.exclude.authors.Add("richard");
        Check(!f.Matches(combined) && f.Matches(single));
    }
}
