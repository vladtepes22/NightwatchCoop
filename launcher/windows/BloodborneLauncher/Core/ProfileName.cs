using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core;

/// <summary>The player's name as the profile chip and card edit it (user, 10 Dec 2026; work/renders/profile/README.md, option
/// B with C's card). Same setting as before (<c>party_name</c>, <see cref="SeamlessSettings.Name"/>): only the editor moved
/// from the Play page's "Your name" row to the card at the top right. The rules are the row's: 1-16 characters from
/// <c>A-Z a-z 0-9 _ -</c>, anything else becomes <c>_</c> as it is typed (<see cref="SeamlessSettings.SanitizeName"/>), a
/// name with no Latin letter or digit becomes <c>hunter_NNNN</c> with a note.</summary>
public static class ProfileName
{
    /// <summary>settings.json: the one-time hint under the chip was closed (Got it, or a click on the chip).</summary>
    public const string HintKey = "profile_hint_seen";

    public enum Outcome { Kept, Saved, Replaced }

    /// <summary>What a commit did: kept the old name (empty field or the same name), saved the typed name, or replaced a name
    /// without a Latin letter or digit by <c>hunter_NNNN</c> (the caller says so).</summary>
    public readonly record struct Commit(Outcome Outcome, string Name);

    /// <summary>Saves what the field holds when it commits (Enter, or a click away). Esc never calls this.</summary>
    public static Commit Save(LauncherSettings s, string typed)
    {
        var old = SeamlessSettings.Name(s);
        var clean = SeamlessSettings.SanitizeName(typed);
        if (clean.Length == 0 || clean == old) return new(Outcome.Kept, old);
        if (!SeamlessSettings.HasLatin(clean))
        {
            var hunter = SeamlessSettings.HunterName();
            s.Set("party_name", hunter);
            return new(Outcome.Replaced, hunter);
        }
        s.Set("party_name", clean);
        return new(Outcome.Saved, clean);
    }

    /// <summary>The letter in the avatar: the name's first Latin letter or digit, upper case.</summary>
    public static string Initial(string name)
    {
        foreach (var c in name)
            if (c is >= 'a' and <= 'z' or >= 'A' and <= 'Z' or >= '0' and <= '9') return char.ToUpperInvariant(c).ToString();
        return "?";
    }

    /// <summary>A name the launcher picked (<see cref="SeamlessSettings.DefaultName"/>): the hint says it was picked for the player.</summary>
    public static bool Picked(string name) => Regex.IsMatch(name, "^Hunter-[0-9a-f]{4}$");

    /// <summary>The hint under the chip, once: until it is closed.</summary>
    public static bool ShowHint(LauncherSettings s) => !s.Bool(HintKey);

    /// <summary>The chip shows its name and friends count only where the whole chip fits right of the centred tab strip
    /// (rowWidth: the tab row; margin: the chip's right margin; gap: the least room between strip and chip). Else the avatar.</summary>
    public static bool FitsFull(double rowWidth, double stripWidth, double fullChipWidth, double margin = 14, double gap = 8) =>
        (rowWidth - stripWidth) / 2 >= fullChipWidth + margin + gap;
}
