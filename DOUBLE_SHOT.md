# Double Shot

The Windows build includes the accepted Double Shot host by default. Disable it
with `-DENABLE_DOUBLE_SHOT=OFF` for a build without handheld streaming.

Use File > Double Shot Setup to display the PC address and pairing code. Connect
from Double Shot's CemuX or AzaharX tab once; each tab remembers its own host.
No connection-file import or separate launcher is required. Allow the application
through the firewall only on the network you intend to use.

The handheld supplies controls, motion, rumble, touch, microphone, camera and NFC
figures. Map Double Shot in the emulator's normal input configuration. Microphone,
HOME, camera and rumble-strength preferences persist in the receiver. Camera
availability also depends on the attached device and Windows camera permissions.

Skylanders retains its original portal-active removal restriction. LEGO Dimensions
is unavailable on AzaharX. Figure writes update the selected local dump; keep your
own backups. No copyrighted system files, console keys, figures, games or saves
are included. Native HOME requires the user's own system dump.

CemuX uses Vulkan for Double Shot video capture and keeps its existing HOME/manual
helper processes. AzaharX supports its accepted OpenGL/Vulkan screen handoff and
native HOME catalog selector. Catalogs are prepared from the readable local grid;
the 418-game capacity check is not a claim that 418 games were individually tested.

Shared host and receiver sources are under `externals/double-shot`. Its receiver
build script needs Visual Studio 2022 x64 tools and an SDL2 SDK/runtime. The CemuX
encoder is pinned to BetaZay/Barista revision
`47ed20865bd3c0f65794c26087235c3794b354fc`; upstream notices accompany it.
Internal PRIVATE-prefixed build symbols are historical names, not a dependency on
private folders. No RF-enabled dongle image is provided by this integration.
