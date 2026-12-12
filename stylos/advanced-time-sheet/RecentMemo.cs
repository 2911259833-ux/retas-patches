using System;
using System.Globalization;
using System.Linq;
using System.Runtime.Serialization;
using System.Runtime.Serialization.Json;
using System.Collections.Generic;

namespace AdvancedTimeSheet
{
    internal sealed class MemoCopy
    {
        [DataContract]
        private sealed class Library
        {
            [DataMember(Name = "categories")] public Weight[] Categories;
            [DataMember(Name = "entries")] public Entry[] Entries;
            [DataMember(Name = "countdownChance")] public int CountdownChance;
            [DataMember(Name = "stateChance")] public int StateChance;
        }

        [DataContract]
        private class Weight
        {
            [DataMember(Name = "id")] public string Id;
            [DataMember(Name = "weight")] public int Value;
        }

        [DataContract]
        private sealed class Entry : Weight
        {
            [DataMember(Name = "text")] public string Text;
            [DataMember(Name = "category")] public string Category;
            [DataMember(Name = "rule")] public string Rule;
            [DataMember(Name = "from")] public string From;
            [DataMember(Name = "until")] public string Until;
            [DataMember(Name = "lock")] public string Lock;
            [DataMember(Name = "annualStart")] public string AnnualStart;
            [DataMember(Name = "annualEnd")] public string AnnualEnd;
            [DataMember(Name = "countdown")] public string Countdown;
            [DataMember(Name = "daysAhead")] public int DaysAhead;
        }

        internal readonly string Id, Text, Lock;
        private readonly DateTime? expiry;
        private MemoCopy(string id, string text, string locked = null, DateTime? expiry = null)
        { Id = id; Text = text; Lock = locked; this.expiry = expiry; }
        internal bool Expired(DateTime date) => expiry.HasValue && date.Date > expiry.Value;

        private static readonly Lazy<Library> Content = new Lazy<Library>(() => {
            using (var stream = typeof(MemoCopy).Assembly.GetManifestResourceStream("AdvancedTimeSheet.RecentMemo.json"))
                return (Library)new DataContractJsonSerializer(typeof(Library)).ReadObject(stream);
        });
        private static readonly Random Random = new Random();

        private static DateTime? ParseDay(string day)
        {
            if (DateTime.TryParseExact(day, "yyyy-MM-dd", CultureInfo.InvariantCulture, DateTimeStyles.None, out var result))
                return result;
            return null;
        }

        private static readonly ChineseLunisolarCalendar Lunar = new ChineseLunisolarCalendar();

        internal static DateTime? Festival(string rule, int year)
        {
            if (year < 1 || year > 9999) return null;
            if (rule == "qingming")
            {
                // Central Weather Bureau's published tables, expressed as four-year ranges.
                if (year < 1912 || year > 2100) return null;
                int remainder = year % 4;
                int day = year < 1944 ? (remainder == 3 ? 6 : 5) :
                    year < 1976 ? 5 : year < 2008 ? (remainder == 0 ? 4 : 5) :
                    year < 2040 ? (remainder < 2 ? 4 : 5) :
                    year < 2072 ? (remainder < 3 ? 4 : 5) : year < 2100 ? 4 : 5;
                return new DateTime(year, 4, day);
            }
            if (rule == "eve") return Festival("lunar:1:1", year)?.AddDays(-1);
            var fields = rule.Split(':');
            int month = int.Parse(fields[1], CultureInfo.InvariantCulture), dayOfMonth = int.Parse(fields[2], CultureInfo.InvariantCulture);
            if (fields[0] == "fixed") return new DateTime(year, month, dayOfMonth);
            if (year < Lunar.GetYear(Lunar.MinSupportedDateTime) || year > Lunar.GetYear(Lunar.MaxSupportedDateTime)) return null;
            int leap = Lunar.GetLeapMonth(year);
            return Lunar.ToDateTime(year, leap > 0 && month >= leap ? month + 1 : month, dayOfMonth, 0, 0, 0, 0);
        }

        private static string Render(Entry entry, DateTime day, bool lastDrawing, out bool occasion)
        {
            occasion = false;
            if (day < ParseDay(entry.From) || day > ParseDay(entry.Until)) return null;
            if (entry.Category == "holiday")
            {
                int days = new[] { day.Year, day.Year + 1 }.Select(y => Festival(entry.Rule, y))
                    .Where(date => date >= day).Select(date => (date.Value - day).Days).DefaultIfEmpty(int.MaxValue).Min();
                occasion = days == 0;
                return occasion ? entry.Text : days <= entry.DaysAhead ? RenderNumber(entry.Countdown, days) : null;
            }
            if (entry.Category == "anniversary")
            {
                string monthDay = day.ToString("MM-dd", CultureInfo.InvariantCulture);
                int after = string.CompareOrdinal(monthDay, entry.AnnualStart), before = string.CompareOrdinal(monthDay, entry.AnnualEnd);
                occasion = string.CompareOrdinal(entry.AnnualStart, entry.AnnualEnd) <= 0 ?
                    after >= 0 && before <= 0 : after >= 0 || before <= 0;
                return occasion ? entry.Text : null;
            }
            if (entry.Category == "state") return entry.Rule == "lastDrawing" && lastDrawing ? entry.Text : null;
            switch (entry.Rule)
            {
                case "weekday": return entry.Text.Replace("{weekday}", "日一二三四五六"[(int)day.DayOfWeek].ToString());
                case "weekend":
                    int weekDay = (int)day.DayOfWeek;
                    return weekDay >= 1 && weekDay <= 5 ? RenderNumber(entry.Text, 6 - weekDay) : null;
                case "monthEnd": return PositiveCountdown(entry.Text, DateTime.DaysInMonth(day.Year, day.Month) - day.Day, 31);
                case "newYear": return day.Month == 12 ? PositiveCountdown(entry.Text, 32 - day.Day, 30) : null;
                case "christmas": return day.Month == 12 ? PositiveCountdown(entry.Text, 25 - day.Day, 14) : null;
                case "dayOfYear": return RenderNumber(entry.Text, day.DayOfYear);
                case "yearRemaining": return RenderNumber(entry.Text, (new DateTime(day.Year, 12, 31) - day).Days);
                case "monthLast": return day.Day == DateTime.DaysInMonth(day.Year, day.Month) ? entry.Text : null;
                case "friday": return day.DayOfWeek == DayOfWeek.Friday ? entry.Text : null;
                default: return entry.Text;
            }
        }

        private static string RenderNumber(string text, int value) =>
            text.Replace("{n}", value.ToString(CultureInfo.InvariantCulture));

        private static string PositiveCountdown(string text, int days, int limit) =>
            days > 0 && days <= limit ? RenderNumber(text, days) : null;

        private static T Pick<T>(T[] items, Func<T, int> weight, Random random)
        {
            int choice = random.Next(items.Sum(weight));
            foreach (T item in items)
            {
                choice -= weight(item);
                if (choice < 0) return item;
            }
            return items.Last();
        }

        internal static MemoCopy Choose(DateTime day, bool unlocked, bool lastDrawing, string previous, Random random = null)
        {
            day = day.Date;
            var library = Content.Value;
            random = random ?? Random;
            var candidates = library.Entries.Where(entry => entry.Value > 0)
                .Select(entry => {
                    string text = Render(entry, day, lastDrawing, out bool occasion);
                    return new { Entry = entry, Text = text, Occasion = occasion };
                }).Where(entry => entry.Text != null).ToArray();
            var locked = candidates.FirstOrDefault(item => item.Entry.Lock != null && !unlocked);
            if (locked != null) return new MemoCopy(locked.Entry.Id, locked.Text, locked.Entry.Lock, ParseDay(locked.Entry.Until));
            var today = candidates.Where(item => item.Occasion).ToArray();
            var featured = today.Length != 0 ? today :
                candidates.Where(item => item.Entry.Category == "state" && random.Next(100) < library.StateChance).ToArray();
            if (featured.Length == 0 && random.Next(100) < library.CountdownChance)
                featured = candidates.Where(item => item.Entry.Category == "holiday").ToArray();
            if (featured.Length == 0)
            {
                var ordinary = candidates.Where(item => item.Entry.Id != previous &&
                    library.Categories.Any(category => category.Id == item.Entry.Category)).ToArray();
                var groups = library.Categories.Where(category => category.Value > 0 &&
                    ordinary.Any(item => item.Entry.Category == category.Id)).ToArray();
                if (groups.Length == 0) return new MemoCopy("placeholder", "记点什么吧……");
                var group = Pick(groups, category => category.Value, random);
                featured = ordinary.Where(item => item.Entry.Category == group.Id).ToArray();
            }
            if (featured.Length > 1) featured = featured.Where(item => item.Entry.Id != previous).ToArray();
            var selected = Pick(featured, item => item.Entry.Value, random);
            return new MemoCopy(selected.Entry.Id, selected.Text);
        }
    }
}
