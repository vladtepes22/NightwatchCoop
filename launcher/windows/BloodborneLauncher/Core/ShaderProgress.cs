using System.Globalization;
using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core
{
    /// <summary>How many of the shaders compiled before the game starts are done, and when the count last moved.
    /// <paramref name="Running"/> is false once that run is over.</summary>
    public sealed record ShaderCount(int Done, int Total, bool Running, DateTime MovedUtc);

    /// <summary>Reads the engine start's "Shader progress:" lines from its output (GameRunner; engine
    /// start/shader_progress.h): "412 / 941" while it compiles shaders, "none" when that run is over. The lines are
    /// taken out of the log. The start writes them only when <see cref="Variable"/> is 1, and none when there is
    /// nothing to compile.</summary>
    public static partial class ShaderProgress
    {
        public const string Prefix = "Shader progress:";
        public const string Variable = "BB_SHADER_PROGRESS";

        private static readonly object Gate = new();
        private static ShaderCount? _current;

        /// <summary>Null: this start has compiled nothing (so far).</summary>
        public static ShaderCount? Current { get { lock (Gate) return _current; } }

        [GeneratedRegex(@"^Shader progress: (\d{1,9}) / (\d{1,9})$")]
        private static partial Regex Line();

        /// <summary>True when the line was a count (then it is not logged).</summary>
        public static bool Take(string line) => Take(line, DateTime.UtcNow);

        internal static bool Take(string line, DateTime utcNow)
        {
            if (!line.StartsWith(Prefix, StringComparison.Ordinal)) return false;
            var m = Line().Match(line);
            lock (Gate)
            {
                if (!m.Success)
                {
                    if (_current != null) _current = _current with { Running = false, MovedUtc = utcNow };
                    return true;
                }
                var done = int.Parse(m.Groups[1].Value, CultureInfo.InvariantCulture);
                var total = int.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture);
                if (total > 0 && done <= total) _current = new ShaderCount(done, total, true, utcNow);
            }
            return true;
        }

        /// <summary>A new start, or the game stopped.</summary>
        public static void Clear()
        {
            lock (Gate) _current = null;
        }

        /// <summary>Whether the splash has waited long enough for the game's window: <paramref name="limit"/> after it
        /// opened, or after the shader count last moved. So a long compile keeps it, a stuck one does not.</summary>
        public static bool GiveUp(DateTime openedUtc, ShaderCount? count, DateTime utcNow, TimeSpan limit)
        {
            var since = count != null && count.MovedUtc > openedUtc ? count.MovedUtc : openedUtc;
            return utcNow - since >= limit;
        }
    }
}
