# Wii U and 3DS Link

This source includes the user-verified same-PC and LAN link with CemuX, native UDS handling,
MH3U inserted-gamecard save access, and the two accepted Sonic color corrections.
The link module is in `src/wiiu_3ds_link`; it has no dependency on a private source
folder or a prebuilt private emulator.

For same-PC use, enable the experimental link from Tools in both emulators, then use
the games' original connection and transfer screens. The setting is off by default.
Use matching game regions and supported updates. Ordinary source builds include
the feature; this merge does not replace the installed Azahar release.

## Verified Flows

- Mii Maker transfer between the native applications.
- Sonic Lost World RC gadget transfer to Wii U.
- Sonic Boom: Shattered Crystal progress unlocks in Rise of Lyric.
- Smash 3DS controller input and custom Mii/fighter transfer to Wii U.
- MH3U save transfer in both directions and representative same-PC local multiplayer.

The two Sonic color policies affect the tested US Lost World and Shattered Crystal
titles only. Other title policies, including the existing Luigi's Mansion work,
remain intact. Their stale Vulkan shader-cache versions are isolated per title.

## Runtime Requirements

Keep each emulator's own system data, accounts and saves. Cemu's Mii wrapping
requires the user's own 16-byte `mii-wrap-key.bin` in its active configuration
directory; this key is not distributed in source. Automatic extraction/setup is
not implemented. MH3U's native blank/correctly linked destination requirement is
unchanged; the emulator does not delete or forge saves to bypass it.

## LAN Host/Join

No separate launcher or PowerShell command is needed. Before starting a game:

- In CemuX, use Tools > Wii U/3DS Link > Host LAN/Internet with passphrase.
- In AzaharX, use Tools > Wii U/3DS Link > Join LAN/Internet with passphrase.
- Enter the host PC's numeric IPv4 address, the same UDP port (default44660) and
  the same strong passphrase (at least16 characters). The host's0.0.0.0 bind value
  listens on its IPv4 interfaces; the client must enter the host's actual IP.
- Passphrases are session-only. No router, firewall, room or Pretendo settings
  are changed automatically. Leave any ordinary multiplayer room before enabling
  this alternative local-wireless backend; disable it to use ordinary rooms again.

The prior private implementation was user-tested across two PCs, including a full
Smash 3DS-controller match and native menu/IP/passphrase connection. Rebuilt release
transport/crypto/delay/focus/real-room regression tests pass; a new two-PC gameplay
retest is not implied by those automated checks. Native inputs remain in AzaharX.
Use a separate video/audio stream such as Sunshine/Moonlight or Parsec when the
other player needs to see the CemuX TV screen; streaming is not bundled.

Direct Internet use requires a reachable host IPv4/UDP port and any necessary
manual forwarding. Carrier-grade NAT may prevent hosting. Actual Internet gameplay
and real-console interoperability are not verified or claimed. Complete MH3U
guild-card/DLC coverage and four-player stress testing remain separate follow-ups.
