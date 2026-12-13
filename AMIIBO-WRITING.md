# DoubleShot GamePad Edition: physical amiibo update

Physical amiibo scanning and write-back are now user-confirmed during CemuX and AzaharX development. Games use the Wii U GamePad's NFC reader directly; no DoubleShot picker is needed for physical figures. CemuX erase/reset and owner/nickname registration were also confirmed working.

## Important: keep the amiibo still while writing

**Emulation in CemuX and AzaharX pauses for several seconds while writing to a physical amiibo. This temporary pause is expected in the current build. Keep the amiibo flat and completely still on the GamePad's NFC point until the game confirms that writing has finished and normal operation resumes. Do not move or lift it during the pause.**

Moving or removing the amiibo before completion can interrupt the write and corrupt its stored data. Recovery may require resetting the amiibo and repeating its owner/nickname registration and game setup. Resetting the amiibo removes its registration and stored game data.

## Validation and scope

CemuX physical scanning, erase/reset, registration and Smash saving were confirmed by the user, with verified physical writes in the logs. AzaharX physical scanning and writing were subsequently confirmed by the user; its latest NFC trace includes creation of the application area followed by a later scan and read of that area. The shared worker logs also show successful verified writes.

The worker fix completed three hardware load checks of 107 unchanged pages each, including full readback and native shutdown. These checks supplement the native game tests; they do not establish general audio/video smoothness acceptance.

This release carries the accepted GamePad functionality into CemuX 1.3.0 and AzaharX 1.3.0. The established Handheld PC mode, existing portal functions, pairing and saved country settings are preserved.
