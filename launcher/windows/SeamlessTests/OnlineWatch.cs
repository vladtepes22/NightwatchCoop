using System.IO;
using BloodborneLauncher.Core;
using BloodborneLauncher.Core.Online;

/// <summary>--online-watch &lt;http://127.0.0.1:port&gt; host|join &lt;user folder&gt; &lt;config folder&gt; &lt;code file&gt; &lt;seconds&gt;:
/// the launcher's online service beside one headless game of tools/smoke-coop.py (a scenario with "online": true), as the
/// launcher runs it beside a real game: it reads the game's party_status.json / party_code.txt and writes party_command.json.
/// Test mode only (a loopback http server; 127.0.0.1 codes allowed). A guest takes the party code from the code file the host
/// game writes. Prints states and counts only (no codes, keys or addresses).</summary>
internal static class OnlineWatch
{
    internal static async Task<int> Run(string[] args)
    {
        var server = OnlineOptions.ParseServer(args[1], allowLocalHttp: true);
        if (server == null || server.Scheme != Uri.UriSchemeHttp) { Console.WriteLine("online-watch: a local http server is expected"); return 2; }
        var role = args[2];
        var user = args[3];
        var config = args[4];
        var codeFile = args[5];
        var seconds = int.Parse(args[6]);
        Directory.CreateDirectory(config);
        var (primary, backup) = OnlineIdentity.Locations(config, true, config);
        var service = new OnlineService(new OnlineOptions(server, true, true, config, primary, backup));
        void Say(string text) => Console.WriteLine($"{DateTime.Now:HH:mm:ss} online-watch {role}: {text}");
        service.HostStateChanged += s => Say("mailbox " + s);
        service.GuestStateChanged += s => Say("join " + s);
        service.GuestCodesHanded += n => Say($"{n} guest code(s) handed to the game");
        service.Unsupported += () => Say("the server does not answer protocol 1");
        var until = DateTime.UtcNow.AddSeconds(seconds);
        string code = "";
        if (role == "join")
        {
            while (DateTime.UtcNow < until && code.Length == 0)
            {
                try
                {
                    if (File.Exists(codeFile))
                        code = File.ReadAllLines(codeFile).FirstOrDefault(l => l.StartsWith("internet="))?[9..].Trim() ?? "";
                }
                catch (IOException) { }
                if (code.Length == 0) await Task.Delay(500);
            }
            var party = GuestCodes.DecodeParty(code);
            Say(party == null ? "no BBP3 party code in the code file" : $"party code read (Internet route: {CodePolicy.InternetParty(party, true)})");
        }
        service.SetRun(new PartyRun(role, code, "", 4, OnlineEnvelope.NowMs()));
        service.Start();
        string? lastState = null;
        var hostCodeSeen = false;
        var lastMembers = 0;
        while (DateTime.UtcNow < until)
        {
            service.Update(new GameView(true, user));
            var status = SeamlessSession.Read(user);
            var state = status == null ? "none" : status.role + "/" + status.state;
            if (state != lastState) { Say("game " + state); lastState = state; }
            // review S1: the members come from the host's game (party_status.json members[].addr), matched to the senders
            if (service.Host?.Members().Count is { } members && members != lastMembers)
            {
                Say($"members {members} (the game's party)");
                lastMembers = members;
            }
            if (role == "host" && !hostCodeSeen && GuestCodes.DecodeParty(PartyCodes.ReadFile(user).Internet) is { } own)
            {
                hostCodeSeen = true;
                Say($"party code written (Internet route: {CodePolicy.InternetParty(own, true)})");
            }
            await Task.Delay(1000);
        }
        if (service.Host is { } host)
            Say($"handed {host.Handed}, relay answers {host.RelayAnswers}, refused {host.Refused.Values.Sum()}");
        if (service.Guest is { } guest) Say($"posts {guest.Posts}, relay codes {guest.RelayCodesHanded}");
        await service.DisposeAsync();
        return 0;
    }
}
