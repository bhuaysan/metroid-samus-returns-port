MSR for BananaOS (Anbernic RG DS)
=================================

MSR plays Metroid: Samus Returns (European version) from your own
decrypted game card dump. MSR.sh holds no game data.

1. On a computer, copy MSR.sh and your decrypted dump (.cci or .3ds) into
   the folder roms/3ds on the handheld's card (/data/roms/3ds). The dump
   must be the European version of the game.
2. On the handheld, open the "Nintendo 3DS" shelf, start "MSR" and press A
   when it says it is installed. The menu restarts.
3. Start your game from the "Nintendo 3DS" shelf.

The first start of the game checks the whole dump and takes a few seconds
longer. Hold the home key for 1.5 seconds to go back to the menu (save in
the game first).

If MSR cannot play a file (an encrypted dump, a .cia or .cxi file, another
game or region), starting it says why on the screen.

Updating: copy the newer MSR.sh over the old one in roms/3ds and start
"MSR" again. Your saves stay.

Uninstalling: start "MSR" and press Y. This takes MSR off the shelf and
removes its programs; your saves stay in /data/msr (copy them away before
you delete that folder). Delete MSR.sh from roms/3ds as well, or start it
again to put MSR back.

Where things are:
  /data/msr/<build>/save       your saves (<build> names your game's version)
  /data/msr/logs               the log of the last two starts; if the game
                               does not start, its last lines say why
  /data/msr/logs/install.log   what each start of MSR did, one line each
  /data/banana/systems.conf    MSR adds two lines to its [3ds] section;
                               systems.conf.msr-state beside it notes them
                               for the uninstall (leave it there)
