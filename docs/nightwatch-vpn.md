# Nightwatch VPN

The Nightwatch VPN is an optional, private network for co-op. It is an [OpenVPN](https://openvpn.net)
network run for this project. The launcher installs OpenVPN once (one Windows administrator prompt), and
**Connect** on the Play page (under **Advanced networking and troubleshooting**) joins the network. Hosts
and guests then reach each other without any port forwarding, and the parties on it show up in the Join
page's lobby, marked "VPN".

## When it is used

An **Online** party connects directly first. It uses the VPN only when you say yes to a question in the
game (a friend can't reach you) or press **Connect**. A **VPN / LAN** party needs none of it. Nothing
connects until then, and closing the launcher ends the connection.

With the launcher in the background and no game running for 10 minutes, the connection drops. It comes
back when you return to the launcher, pick Host or Join, or press Play. If you press **Disconnect**, it
stays off until you press Connect.

## What it knows about you

- **No account.** The launcher makes a private key on your PC (kept encrypted for your Windows user,
  never sent) and asks the server for a certificate that lasts a few days and renews itself.
- **What we can see:** that a certificate is in use, your public IP address while connected, and how
  much traffic passes.
- **What other players can do:** the network's firewall lets players reach each other only on the party
  port and with ping, so another player cannot reach the rest of your PC through it. The party link
  between host and guest is encrypted; set a party password so other players on the network cannot join
  or read it.

## Removing it

**Uninstall**, next to Connect on the Play page, removes OpenVPN and its network components (one Windows
administrator prompt). Your private key stays on your PC for a later install. An OpenVPN you installed
yourself is left alone; remove that one in Windows Settings.

## On Linux and Steam Deck (Proton)

OpenVPN's Windows drivers cannot load under Wine, so there the tunnel is
[NetworkManager](https://networkmanager.dev)'s OpenVPN. **Install** (or **Connect**) on the Play page
makes your key as usual and writes it, with the profile, to `~/.local/share/nightwatch-vpn`. A helper
script (`nightwatch-vpn-linux.sh`, written beside the files) adds one NetworkManager connection called
**Nightwatch** and starts and stops it. The launcher runs the script itself from inside Proton.

What you may have to do once, by hand:

- **Install NetworkManager's OpenVPN plugin** if it is missing. SteamOS 3.8 ships it. On an older
  SteamOS (or if an update removed it), on a Steam Deck in Desktop Mode, in Konsole:

  ```
  sudo steamos-readonly disable
  sudo pacman-key --init && sudo pacman-key --populate
  sudo pacman -S --needed networkmanager-openvpn
  sudo steamos-readonly enable
  ```

  On other distributions the package is `network-manager-openvpn` (Debian, Ubuntu) or
  `NetworkManager-openvpn` (Fedora). Without the plugin,
  `sudo bash ~/.local/share/nightwatch-vpn/nightwatch-vpn-linux.sh up` starts the tunnel with plain
  `openvpn`, and `... down` ends it.
- **Run the script yourself** if the launcher says it cannot start it from inside Proton. It shows the
  exact line with a **Copy** button, and notices when the tunnel is up.

The connection is never started by itself, carries no Internet traffic and no DNS, and **Uninstall**
removes it and the key files.
