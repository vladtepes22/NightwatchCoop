using System.Text.RegularExpressions;
using BloodborneLauncher.Core;

/// <summary>The profile card's name editor (user, 10 Dec 2026; work/renders/profile/): what a commit saves, keeps or replaces,
/// the avatar letter, the first-start hint, and where the chip drops to the avatar alone.</summary>
internal static class ProfileNameTests
{
    private static void Check(bool ok, string what)
    {
        if (!ok) throw new InvalidOperationException("Profile name: " + what);
    }

    internal static void Run()
    {
        Save();
        Looks();
        Fit();
        Console.WriteLine("PASS: Profile name (save / keep / hunter_NNNN, avatar letter, first-start hint, chip fit)");
    }

    private static void Save()
    {
        var s = new LauncherSettings();
        s.Set("party_name", "Hunter-3fa2");
        var kept = ProfileName.Save(s, "");
        Check(kept.Outcome == ProfileName.Outcome.Kept && kept.Name == "Hunter-3fa2" && s.Str("party_name") == "Hunter-3fa2",
              "an empty field must keep the name (it never makes a new default)");
        Check(ProfileName.Save(s, "Hunter-3fa2").Outcome == ProfileName.Outcome.Kept, "the same name is no change");
        var saved = ProfileName.Save(s, "Gehrman");
        Check(saved.Outcome == ProfileName.Outcome.Saved && saved.Name == "Gehrman" && SeamlessSettings.Name(s) == "Gehrman", "a good name is saved");
        saved = ProfileName.Save(s, "bad name!");
        Check(saved.Outcome == ProfileName.Outcome.Saved && s.Str("party_name") == "bad_name_", "the row's sanitizer applies (space and ! become _)");
        saved = ProfileName.Save(s, "abcdefghijklmnopqrs");
        Check(saved.Name == "abcdefghijklmnop", "16 characters at most");
        var hunter = ProfileName.Save(s, "___-");
        Check(hunter.Outcome == ProfileName.Outcome.Replaced && Regex.IsMatch(hunter.Name, "^hunter_[0-9]{4}$") && s.Str("party_name") == hunter.Name,
              "a name with no Latin letter or digit becomes hunter_NNNN");
        Check(ProfileName.Save(s, "中文").Outcome == ProfileName.Outcome.Replaced, "non-Latin text becomes hunter_NNNN");
        Check(SeamlessSettings.Validate(s) == null, "a saved name passes the start check");
    }

    private static void Looks()
    {
        Check(ProfileName.Initial("Hunter-3fa2") == "H" && ProfileName.Initial("_x9") == "X" && ProfileName.Initial("-_9a") == "9"
              && ProfileName.Initial("___") == "?" && ProfileName.Initial("") == "?", "avatar letter");
        Check(ProfileName.Picked("Hunter-3fa2") && ProfileName.Picked(SeamlessSettings.DefaultName()) && !ProfileName.Picked("Hunter-3FA2")
              && !ProfileName.Picked("Hunter") && !ProfileName.Picked("hunter_1234"), "a launcher-picked name");
        var s = new LauncherSettings();
        Check(ProfileName.ShowHint(s), "the hint shows on a first start");
        s.Set(ProfileName.HintKey, true);
        Check(!ProfileName.ShowHint(s), "the hint shows once");
    }

    private static void Fit()
    {
        // The tab strip is ~613 px wide; the whole chip with an 11-character name and a friends count ~150 px.
        Check(ProfileName.FitsFull(1040, 613, 150), "the default window (1040 px) shows the whole chip");
        Check(ProfileName.FitsFull(970, 613, 150), "970 px still fits");
        Check(!ProfileName.FitsFull(940, 613, 150), "940 px: the avatar alone");
        Check(!ProfileName.FitsFull(1040, 613, 230), "a chip wider than the room: the avatar alone");
        Check(ProfileName.FitsFull(1040, 613, 191.5) && !ProfileName.FitsFull(1040, 613, 192), "room = half the spare width - margin 14 - gap 8");
    }
}
