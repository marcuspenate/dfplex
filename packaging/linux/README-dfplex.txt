dfplex for Linux -- Dwarf Fortress 53.17 (Steam) + DFHack 53.17-r1
===================================================================

Install: DFHack 53.17-r1 must already be installed. Unpack the "hack" folder
from this archive into the folder that holds DFHack's own "hack" folder,
merging the two:
  - the DFHack app on Steam: ~/.local/share/Steam/steamapps/common/DFHack/
    (in Steam: right-click DFHack > Manage > Browse local files)
  - DFHack installed by hand: your Dwarf Fortress folder
dfplex.plug.so must end up next to DFHack's other plugins in hack/plugins.
Quit Dwarf Fortress before replacing an older dfplex.

Host a game: load your fortress, press Ctrl-Shift-M and choose Host (or type
dfplex host in the DFHack console). Settings are in dfhack-config/dfplex.json
in the Dwarf Fortress folder (created on first use) -- set a "password", and a
"host_name" (the name the others see), then host again. Players connect to TCP
port 8765: on your own network that just works; over the internet use a VPN
(Tailscale, ZeroTier, ...) or forward port 8765 on your router. Who may pause:
"pause" in the settings or in the window -- anyone, only the host, or
consensus (the game resumes once everyone who paused has resumed).
Host commands: dfplex status, dfplex kick NAME, dfplex ban NAME, dfplex bans,
dfplex unban ENTRY, dfplex host stop.

Join a game: press Ctrl-Shift-M (the DFPlex window, from the title screen too),
fill in the host's address (a name or an IP address), your name and the
password, and choose Join. The window remembers the last game you joined, so
next time Ctrl-Shift-M then J is enough. (Or in the DFHack console:
dfplex join HOST NAME PASSWORD -- or just dfplex join for the last game.)

While playing:
  Ctrl-T      chat with everyone (Enter sends, Esc cancels). /help in chat
              lists commands: /who, /follow NAME, /unfollow, /goto NAME,
              /goto ping
  Ctrl-X      mark the spot under your mouse for everyone ("look here")
  Esc, Enter  leave the game (Esc until no menu is open, Esc once more, then
              Enter). Ctrl-Shift-L also leaves.
The bottom right shows who is playing, whether and why the game is paused,
and chat. Other players' cursors, views (on the minimap), the areas they are
selecting and the buildings they are placing show in their colors.
A menu turns orange, with "NAME is here too" on its top edge, when another
player has the same thing open (DF keeps whoever changes it last).

Pausing: the pause and play buttons show what YOU asked for; play is green
while the game runs. With the "consensus" rule the game resumes only once
everyone who paused has pressed play again.

Security: traffic and the password are not encrypted, and players can do
anything in the fortress except open DF's options menu (save, settings,
quit), which stays with the host. Play with people you trust.

IF IT CRASHES -- please send these BEFORE starting DF again (DF overwrites
them on the next start): stderr.log from your Dwarf Fortress folder (its last
"dfplex ..." lines show how far things got), which dfplex you have (the name
of the archive), and what you were doing (joining, opening a menu, leaving,
...).
Bugs: https://github.com/marcuspenate/dfplex/issues

License: Zlib (port of DFPlex by white-rabbit).
Original DFPlex: https://www.bay12forums.com/smf/index.php?topic=176070.0
