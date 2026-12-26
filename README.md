# Pro2PC

Makes the Nintendo Switch 2 Pro Controller (`057E:2069`) work on Windows over USB or Bluetooth.
Games see an Xbox 360 controller with rumble; emulators get the gyro through DSU (Cemuhook).

## Usage

1. Get one of the versions from [Releases](https://github.com/IgorHSN/Pro2PC/releases):
   - **Installer** (`.exe`): creates shortcuts and an uninstaller; asks for administrator. If the
     ViGEmBus driver is missing, it offers to open the driver's own setup.
   - **Portable** (`-portable.zip`): extract it to a folder and open `Pro2PC.exe`; installs nothing
     and does not ask for administrator. If this PC does not have the ViGEmBus driver yet, run the
     included `ViGEmBus_1.22.0_x64_x86_arm64.exe` once.
2. **Cable:** just plug it in. **Bluetooth:** hold SYNC for 3 s, until the lights sweep.
   Do not pair it in Windows Settings: the controller rejects that kind of pairing.

**Disconnect** releases the controller and removes the virtual Xbox pad without closing the app;
**Connect** searches again (over Bluetooth, hold SYNC once more). The tray menu has the same command.

The **battery** shows up between the shoulder buttons, with a bolt while charging. The controller only
tells it in steps of 10%, and the app asks every 30 s.

**Theme** switches between automatic (follows Windows), light and dark. The colored ring marks the
connected controller and, for those navigating with Tab, the focused option.

Removing Pro2PC does not remove ViGEmBus, since other programs may use it. If nothing else does,
uninstall it in Windows Settings.

Minimizing hides the app in the tray; closing it quits and removes the virtual Xbox pad. Settings are
kept in `Pro2PC.ini`, next to the executable or, if that folder is protected, in
`%LOCALAPPDATA%\Pro2PC`.

### With Steam open

Over the cable, only one program at a time can configure the controller, and Steam usually gets there
first. The app then enters **shared mode**: buttons, sticks and rumble work, but without the gyro or
the factory calibration. When Steam closes, the app switches to full mode by itself. To get full mode
with Steam open, start this app and connect the controller **before** Steam.

Games launched from Steam may receive both the real and the virtual controller. If inputs come out
doubled, turn off Steam Input for the game or hide the real controller with HidHide, allowing
`Pro2PC.exe` in it.

### Gyro in emulators

In an emulator that supports DSU (also called Cemuhook or CemuhookUDP), set the motion source to
server `127.0.0.1`, port `26760`, controller 0. Map the buttons from the Xbox 360 controller.

### "Remember this PC"

Off by default. Without it, the app does not touch the pairing with the console, but you must hold
SYNC for every Bluetooth connection. With it on, the controller saves this PC, and the Switch 2 only
recognizes it again after being re-paired. Experimental.

## Troubleshooting

`pro2pc-cli.exe probe` shows what Windows sees; `pro2pc-cli.exe run` shows live data. The log of the
last run is in `Pro2PC.log`.

| Symptom | What to do |
| --- | --- |
| Interface 1 without the WinUSB driver | Try another port/cable and reconnect; Windows installs it by itself |
| DSU port in use | Close DS4Windows/BetterJoy or change `DsuPort` in the `.ini` |
| Stick moves on its own | Increase the deadzone |
| Gyro drifts | Rest the controller on a table and click Calibrate |

## Building

`.\build.ps1` (Visual Studio or Build Tools with C++). Runs the tests and fills `dist`.
`.\build.ps1 -Release` also builds the portable version and the installer, using
[Inno Setup 6](https://jrsoftware.org/isinfo.php). It downloads the official ViGEmBus setup once and
checks its SHA-256.
`py tests\independent_client.py build\Release\pro2pc-cli.exe` checks the virtual Xbox pad, the rumble
and DSU from outside the app, with no controller needed.

## Limits

- The app only reads the controller's flash; it never sends write, erase or firmware commands.
- No headphone audio, NFC or full HD Rumble (Xbox rumble is converted).
- ZL and ZR are digital on this controller.
- One controller at a time.

## Protocol sources

[ndeadly/switch2_controller_research](https://github.com/ndeadly/switch2_controller_research),
[SDL](https://github.com/libsdl-org/SDL/blob/main/src/joystick/hidapi/SDL_hidapi_switch2.c) (zlib),
[maxbruk/switch2pro-bridge](https://github.com/maxbruk/switch2pro-bridge) (MIT),
[jony25/switch2-pro-controller-windows](https://github.com/jony25/switch2-pro-controller-windows) (MIT),
[PRX-24hz/switch2pro-telemetry](https://github.com/PRX-24hz/switch2pro-telemetry) (battery gauge),
[ViGEmClient](https://github.com/nefarius/ViGEmClient) (MIT). Independent project, not affiliated with
Nintendo.

## License

[PolyForm Noncommercial 1.0.0](LICENSE.md): you may use, change and share Pro2PC for any noncommercial
purpose, keeping the license and the copyright notice. Commercial use is not allowed.

Third-party parts keep their own licenses: the ViGEmBus driver interface comes from ViGEmClient
([MIT](third_party/ViGEmClient-LICENSE.txt)), and both downloads include the unmodified ViGEmBus setup
by Nefarius Software Solutions e.U. ([BSD-3-Clause](third_party/ViGEmBus-LICENSE.txt)).
