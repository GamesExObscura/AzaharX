## Double Shot setup

Double Shot starts **off**, so AzaharX uses its normal screens and local controls until you choose a device. This build ignores earlier host codes and device selections.

Open **File > Double Shot > Set up/Pair GamePad...** and choose an option:

- **Handheld PC** shows your PC address and a new code to enter in the Handheld PC app.
- **GamePad** opens setup for the physical Wii U GamePad. Follow the symbols if pairing is needed. A GamePad that was already paired keeps its pairing, and no firmware update is needed.
- **Turn off Double Shot** restores the local controller and both screens, without restarting your game or asking for confirmation. You can select a device again later.

# Set up a physical Wii U GamePad

Hardware: a Wii U GamePad, Waveshare ESP32-C5-Zero, USB data cable, and a Windows x64 PC. Connect the C5 to the PC; its Wi-Fi link connects directly to the GamePad. The PC can use Ethernet. Keep the release folder extracted and together.

1. Install the C5 firmware once using the steps in FIRMWARE-INSTALL.md in the DoubleShot GamePad Edition release. Compatible updates preserve pairing and the saved country.
2. Open CemuX, AzaharX or melonDSX and select **File > Double Shot > Set up/Pair GamePad...**. Select **GamePad**. For the existing Handheld PC app, select **Handheld PC** instead; the PC displays its IP address and connection code.
3. For first pairing, or after syncing the GamePad back to a Wii U, turn it on, press its red SYNC button, and enter the four symbols displayed in the PC pairing window in order. No new firmware upload is needed to re-pair.
4. Start a game. With GamePad mode saved, DoubleShot starts with the emulator and connects automatically. AzaharX and melonDSX send the bottom screen to fill the GamePad. Closing the last participating emulator closes the background receiver and USB worker.
5. Hold HOME for three seconds to open the blue DoubleShot menu on the GamePad. Tap **NFC file folders on PC**, then the figure category, and select its folder in the PC folder dialog. Subfolders can be browsed from the GamePad. The DoubleShot window stays hidden on the PC.

Game-requested microphone and camera access is automatic. Physical amiibo use is also game-driven: open the game's amiibo scan/save screen and place the figure on the GamePad's NFC point. Digital figure files remain selectable from the DoubleShot menu.

In CemuX, a short HOME press opens the native Wii U HOME menu on both the TV and GamePad. The separate DoubleShot menu appears only on the physical GamePad.

**Physical amiibo writes:** CemuX and AzaharX pause for several seconds while writing. Keep the figure flat and still until the game confirms completion and resumes. Moving it early can interrupt the write and corrupt its data, requiring an amiibo reset, owner/nickname registration and game setup again. Resetting removes stored registration/game data.

AzaharX fullscreen menu: move the pointer to the top edge of the fullscreen emulation window to reveal the menu bar. Click a menu label to open its options. Moving outside the bar and its open options closes both automatically. F11 retains its existing fullscreen function; no F10 shortcut was added.

Supply your own legally obtained game/system files using each emulator's normal setup. This package contains no Nintendo system dumps, games, amiibo dumps, keys or saved pairing data.
