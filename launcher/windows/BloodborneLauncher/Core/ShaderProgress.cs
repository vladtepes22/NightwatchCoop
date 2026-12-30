using System.Globalization;
using System.Text.RegularExpressions;

namespace BloodborneLauncher.Core
{
    /// <summary>How many of the shaders compiled before the game starts are done, and when the count last moved.
    /// <paramref name="Running"/> is false once that run is over. <paramref name="Preparing"/>: no shader is compiled yet,
    /// the count is that of the list being gone through (no total: not even that far).</summary>
    public sealed record ShaderCount(int Done, int Total, bool Running, DateTime MovedUtc, bool Preparing = false);

    /// <summary>Reads the engine start's "Shader progress:" lines from its output (GameRunner; engine
    /// start/shader_progress.h): "preparing" ("preparing 40 / 2110") while it reads the game's shader files, "412 / 941" while it compiles
    /// shaders, "none" when that run is over. "preparing" after a count: the work goes on. The lines are
    /// taken out of the log. The start writes them only when <see cref="Variable"/> is 1, and none when there is nothing
    /// to compile.</summary>
    public static partial class ShaderProgress
    {
        public const string Prefix = "Shader progress:";
        public const string Variable = "BB_SHADER_PROGRESS";

        private static readonly object Gate = new();
        private static ShaderCount? _current;
        private static DateTime _stepUtc = DateTime.MinValue;
        private static bool _gameStarted;

        /// <summary>Null: this start has compiled nothing (so far).</summary>
        public static ShaderCount? Current { get { lock (Gate) return _current; } }

        /// <summary>When the start last printed a line of its own, up to the one that starts the game. MinValue: none yet.</summary>
        public static DateTime StepUtc { get { lock (Gate) return _stepUtc; } }

        /// <summary>A line of the output, whatever it says: until the game runs, each one shows that the start goes on.</summary>
        public static void NoteStep(string line, DateTime utcNow)
        {
            lock (Gate)
            {
                if (_gameStarted) return;
                _stepUtc = utcNow;
                _gameStarted = line.StartsWith("Starting: ", StringComparison.Ordinal);
            }
        }

        [GeneratedRegex(@"^Shader progress:( preparing)?(?: (\d{1,9}) / (\d{1,9}))?$")]
        private static partial Regex Line();

        /// <summary>True when the line was a count (then it is not logged).</summary>
        public static bool Take(string line) => Take(line, DateTime.UtcNow);

        internal static bool Take(string line, DateTime utcNow)
        {
            if (!line.StartsWith(Prefix, StringComparison.Ordinal)) return false;
            var m = Line().Match(line);
            lock (Gate)
            {
                var preparing = m.Groups[1].Success;
                if (!preparing && !m.Groups[2].Success)
                {
                    if (_current != null) _current = _current with { Running = false, MovedUtc = utcNow };
                    return true;
                }
                if (preparing && _current is { Running: true, Preparing: false })
                {
                    _current = _current with { MovedUtc = utcNow };  // after the count: the work goes on
                    return true;
                }
                var done = m.Groups[2].Success ? int.Parse(m.Groups[2].Value, CultureInfo.InvariantCulture) : 0;
                var total = m.Groups[3].Success ? int.Parse(m.Groups[3].Value, CultureInfo.InvariantCulture) : 0;
                if (done <= total && (total > 0 || !m.Groups[2].Success)) _current = new ShaderCount(done, total, true, utcNow, preparing);
            }
            return true;
        }

        /// <summary>A new start, or the game stopped.</summary>
        public static void Clear()
        {
            lock (Gate)
            {
                _current = null;
                _stepUtc = DateTime.MinValue;
                _gameStarted = false;
            }
        }

        /// <summary>Whether the splash has waited long enough for the game's window: <paramref name="limit"/> after it
        /// opened, or after the shader count last moved or the start last printed a step (<see cref="StepUtc"/>). So a long
        /// compile or a slow PC keeps it, a stuck start does not. Twice as long while shaders are compiled: the start ends
        /// a stuck compiler itself (QuietLimitMs, 150 s) and then starts the game.</summary>
        public static bool GiveUp(DateTime openedUtc, ShaderCount? count, DateTime stepUtc, DateTime utcNow, TimeSpan limit)
        {
            var since = count != null && count.MovedUtc > openedUtc ? count.MovedUtc : openedUtc;
            if (stepUtc > since) since = stepUtc;
            return utcNow - since >= (count is { Running: true } ? limit * 2 : limit);
        }
    }
}
