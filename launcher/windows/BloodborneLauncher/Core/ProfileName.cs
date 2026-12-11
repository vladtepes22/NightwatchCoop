namespace BloodborneLauncher.Core;

/// <summary>The player's name as the profile chip and card edit it (user, 10 Dec 2026; work/renders/profile/README.md, option
/// B with C's card). Same setting as before (<c>party_name</c>, <see cref="SeamlessSettings.Name"/>): only the editor moved
/// from the Play page's "Your name" row to the card at the top right. The rules are the row's: 1-16 characters from
/// <c>A-Z a-z 0-9 _ -</c>, anything else becomes <c>_</c> as it is typed (<see cref="SeamlessSettings.SanitizeName"/>), a
/// name with no Latin letter or digit becomes <c>hunter_NNNN</c> with a note.</summary>
public static class ProfileName
{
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

    /// <summary>The chip shows its name only where the whole chip fits right of the centred tab strip (rowWidth: the tab row;
    /// margin: the chip's right margin; gap: the least room between strip and chip). Else the status dot and the friends part.</summary>
    public static bool FitsFull(double rowWidth, double stripWidth, double fullChipWidth, double margin = 14, double gap = 8) =>
        (rowWidth - stripWidth) / 2 >= fullChipWidth + margin + gap;
}
