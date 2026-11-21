# Pokemon transfers

**Tools > Set DS Cartridge…** selects a Nintendo DS `.nds` file for the local
Bank/Transporter transfer workflow. It supports Pokemon Black, White, Black 2
and White 2. This feature does not run DS games.

Place a raw 512 KiB `.sav` with the same base filename beside the `.nds`, or
inside a `saves` subfolder beside it. For example:

```text
Black2.nds
saves/Black2.sav
```

Stop emulation before setting the cartridge. The menu finds the save
automatically and prepares working copies in the current AzaharX user folder:

```text
sdmc/roms/nds/<game-code>.nds
sdmc/roms/nds/saves/<game-code>.sav
```

The source save is backed up under `pokemon-transfer/backups`. Transfers update
the working save, leaving the original source file unchanged. Selecting the
current game again preserves its working save. To use the updated save in
another emulator, close the apps and copy the working `.sav` manually, keeping
a backup of the destination save first. Existing working copies are never
silently replaced.

## Bank and Transporter

The file picker provides the DS ROM/save files expected by
[Wokann's Bank and Transporter offline patches](https://github.com/Wokann/bank_and_mover_offline_patch/tree/v1.0.0).
Install your own Pokemon Bank and Poke Transporter v1.5 apps and their matching
patches/resources according to that project's instructions. AzaharX does not
include those apps, ROMs, saves, or the external patches.

Open Bank and Transporter separately from the normal Installed Titles game
list. Use Offline Mode. Bank needs a supported Gen 6/7 game with a progressed
save; initialize and save the local Bank before using Transporter. For a
cartridge destination, right-click the 3DS game and select **Insert Cartridge**.
Transporter uses the Gen 5 game's Box 1, then Bank collects its Transport Box.
Save and stop each app before opening the next one. The external project
documents its supported destination games and setup requirements.

The private test used the v1.0.0 patch release and Ultra Moon. The user confirmed
that the apps recognized the games/saves; actual Pokemon movement was not
verified because the source box was empty. The emulator's file staging, save
protection and native patch loading were checked separately. This workflow does
not provide Pokemon HOME or Nintendo cloud transfers.
