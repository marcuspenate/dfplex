dfplex for Windows -- Dwarf Fortress 53.17 (Steam) + DFHack 53.17-r1
=====================================================================

Install: DFHack 53.17-r1 must already be installed. Copy the "hack" folder from
this zip into the folder that holds DFHack's own "hack" folder, merging the two
and replacing files if asked:
  - the DFHack app on Steam: ...\steamapps\common\DFHack\
    (in Steam: right-click DFHack > Manage > Browse local files)
  - DFHack installed by hand: your Dwarf Fortress folder, next to
    "Dwarf Fortress.exe"
dfplex.plug.dll must end up next to DFHack's other plugins in hack\plugins.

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
while the game runs. If the host uses the "consensus" pause rule, the game
resumes only once everyone who paused has pressed play again -- pause while
someone else has paused and you hold it too, so you can step away.

If your connection drops, dfplex reconnects by itself and you get your open
menus and view back. Leaving and joining again under the same name within a
few minutes does the same.

IF IT CRASHES -- please send these BEFORE starting DF again:
  1. stderr.log from your Dwarf Fortress folder (DF overwrites it on the next
     start). Its last "dfplex ..." lines show how far the connection got.
  2. Windows' crash record: press Win+R, type eventvwr.msc, Enter. Open
     Windows Logs > Application, find the "Application Error" entry for
     "Dwarf Fortress.exe" at the time of the crash, and copy its text (it has
     "Faulting module name" and "Fault offset").
  3. What you were doing when it crashed (joining, moving, opening a menu,
     leaving, ...), and which dfplex you have (the name of the zip).
Bugs: https://github.com/marcuspenate/dfplex/issues

Windows can join games. Hosting with per-player menus is not supported on
Windows yet; the host runs DF on Linux. Floor edges/shadows may draw slightly
differently on Windows.

Port: TCP 8765 on the host. License: Zlib (port of DFPlex by white-rabbit).
Original DFPlex: https://www.bay12forums.com/smf/index.php?topic=176070.0
