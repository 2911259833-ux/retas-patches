using System;
using System.Collections.Generic;
using System.Drawing;
using System.Linq;
using System.Windows.Forms;

internal sealed class FilterConditions {
    internal readonly HashSet<string> tags = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    internal readonly HashSet<string> authors = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
    internal bool all;
    internal bool Empty { get { return tags.Count == 0 && authors.Count == 0; } }

    internal bool Matches(Plugin plugin) {
        var tests = tags.Select(tag => (plugin.tags ?? new string[0]).Contains(tag, StringComparer.OrdinalIgnoreCase))
            .Concat(authors.Select(name => (plugin.authors ?? new string[0]).Contains(name, StringComparer.OrdinalIgnoreCase)));
        return all ? tests.All(hit => hit) : tests.Any(hit => hit);
    }
}

internal sealed class PluginFilter {
    internal readonly FilterConditions include = new FilterConditions { all = true };
    internal readonly FilterConditions exclude = new FilterConditions();
    internal bool Active { get { return !include.Empty || !exclude.Empty; } }
    internal bool Matches(Plugin plugin) {
        return (include.Empty || include.Matches(plugin)) && (exclude.Empty || !exclude.Matches(plugin));
    }
}

internal sealed class PluginFilterWindow : Form {
    readonly PluginFilter result = new PluginFilter();
    internal PluginFilter Result { get { return result; } }

    internal PluginFilterWindow(IEnumerable<Plugin> plugins, PluginFilter current) {
        Text = "筛选插件";
        StartPosition = FormStartPosition.CenterParent;
        MinimumSize = new Size(560, 350);
        ClientSize = new Size(630, 410);
        Font = new Font("Microsoft YaHei UI", 9);
        var root = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 2, Padding = new Padding(8) };
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        root.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50));
        root.RowStyles.Add(new RowStyle(SizeType.Percent, 100));
        root.RowStyles.Add(new RowStyle(SizeType.AutoSize));
        Controls.Add(root);
        var tags = plugins.SelectMany(p => p.tags ?? new string[0]).Concat(current.include.tags).Concat(current.exclude.tags);
        var authors = plugins.SelectMany(p => p.authors ?? new string[0]).Concat(current.include.authors).Concat(current.exclude.authors);
        AddGroup(root, 0, "包含", tags, authors, current.include, result.include);
        AddGroup(root, 1, "排除", tags, authors, current.exclude, result.exclude);
        var bottom = new FlowLayoutPanel { FlowDirection = FlowDirection.RightToLeft, Dock = DockStyle.Fill, AutoSize = true };
        root.Controls.Add(bottom, 0, 1);
        root.SetColumnSpan(bottom, 2);
        var cancel = new Button { Text = "取消", DialogResult = DialogResult.Cancel };
        var ok = new Button { Text = "确定", DialogResult = DialogResult.OK };
        bottom.Controls.Add(cancel);
        bottom.Controls.Add(ok);
        AcceptButton = ok;
        CancelButton = cancel;
    }

    static void AddGroup(TableLayoutPanel root, int column, string title, IEnumerable<string> tags,
                         IEnumerable<string> authors, FilterConditions current, FilterConditions next) {
        var group = new GroupBox { Text = title, Dock = DockStyle.Fill };
        root.Controls.Add(group, column, 0);
        var panel = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 5, Padding = new Padding(5) };
        group.Controls.Add(panel);
        for (int i = 0; i < 5; i++)
            panel.RowStyles.Add(i == 2 || i == 4 ? new RowStyle(SizeType.Percent, 50) : new RowStyle(SizeType.AutoSize));
        var match = new ComboBox { DropDownStyle = ComboBoxStyle.DropDownList, Dock = DockStyle.Top };
        match.Items.AddRange(new object[] { "匹配全部勾选项（AND）", "匹配任一勾选项（OR）" });
        next.all = current.all;
        match.SelectedIndex = current.all ? 0 : 1;
        match.SelectedIndexChanged += (s,e) => next.all = match.SelectedIndex == 0;
        panel.Controls.Add(match, 0, 0);
        AddValues(panel, 1, "标签", tags, current.tags, next.tags);
        AddValues(panel, 3, "作者", authors, current.authors, next.authors);
    }

    static void AddValues(TableLayoutPanel panel, int row, string title, IEnumerable<string> choices,
                          HashSet<string> current, HashSet<string> next) {
        panel.Controls.Add(new Label { Text = title, AutoSize = true }, 0, row);
        var list = new CheckedListBox { CheckOnClick = true, IntegralHeight = false, Dock = DockStyle.Fill };
        foreach (string label in choices.Distinct(StringComparer.OrdinalIgnoreCase).OrderBy(x => x))
            list.Items.Add(label, current.Contains(label));
        next.UnionWith(current);
        list.ItemCheck += (s,e) => {
            string label = (string)list.Items[e.Index];
            if (e.NewValue == CheckState.Checked) next.Add(label);
            else next.Remove(label);
        };
        panel.Controls.Add(list, 0, row + 1);
    }
}
