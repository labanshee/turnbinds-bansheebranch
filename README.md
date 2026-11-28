# Turnbinds

Turnbinds is a Windows utility for Counter-Strike 2 and other Source games. Hold a key or mouse button to turn left or right at a steady speed using simulated mouse movement. Switch between preset speeds in-game for surf and other movement modes.

The original `turnbinds.exe` was created by mat (t5mat). labanshee added the graphical interface. [Original Turnbinds project](https://github.com/t5mat/turnbinds)

## Getting started

Download [turnbinds-v3.exe](./turnbinds-v3.exe) and [turnbinds-v3.ini](./turnbinds-v3.ini) into the same folder, then run the executable on Windows. Turnbinds saves changes automatically.

- Use **On/Off** to enable or disable the turn binds. The status beside it shows whether Turnbinds is ready, waiting for a selected game, or paused.
- Click a turn speed to select it, or use your cycle bind in-game. The main window also shows your cycle and slowdown binds.
- Open **Settings** to edit speeds, rebind controls, calibrate your mouse, or choose which games can use turn binds. Click a speed value to enter it exactly. **Calibration** includes automatic CS2 settings matching, sensitivity, DPI, slowdown percentage, and `m_yaw`.

## Anti-cheat

Turnbinds sends simulated mouse input. Games, servers, and anti-cheat services can restrict or block simulated input. Check the rules for the game, server, or service you play on.

## Building from source

Run this from the repository root with Docker:

```sh
docker build . -o ./build --progress=plain
```

The build produces two 64-bit Windows executables:

- `build/turnbinds-v3.exe` is the GUI from `gui/src/`. Put a copy of `turnbinds-v3.ini` next to the executable to reuse your settings.
- `build/turnbinds.exe` is the original 2.2.0 console version from `src/`.

The bundled `turnbinds.exe` uses `turnbinds.ini`. In its console, use the up and down arrows to navigate, Enter to edit a setting or rebind a control, and the left and right arrows to cycle values or toggle a setting. Press Esc or Ctrl+C to quit.
