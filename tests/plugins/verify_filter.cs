using System;
internal static class VerifyFilter {
    static void Check(bool result) { if (!result) throw new Exception("Filter contract failed"); }
    static void Main() {
        var combined = new Plugin { tags=new[]{"快捷键","修饰键"}, authors=new[]{"Richard","A"} };
        var single = new Plugin { tags=new[]{"修饰键"}, authors=new[]{"珠峰"} };
        var legacy = new Plugin();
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
