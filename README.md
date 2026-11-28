# Turnbinds

Turnbinds is a Windows utility for Counter-Strike 2 and other Source games. Hold a key or mouse button to turn left or right at a steady speed using simulated mouse movement. Switch between preset speeds in-game for surf and other movement modes.

The original `turnbinds.exe` was created by mat (t5mat). labanshee added the graphical interface. [Original Turnbinds project](https://github.com/t5mat/turnbinds)

## Getting started

Download [turnbinds-v3.exe](./turnbinds-v3.exe) and [turnbinds-v3.ini](./turnbinds-v3.ini) into the same folder, then run the executable on Windows. Version 3.0.0 saves changes to its settings automatically.

1. Under **Controls**, click a binding and press the key or mouse button you want to use. You can bind **Turn left**, **Turn right**, **Slow-down key (hold)**, and **Switch speed**.
2. Under **Turn Speeds**, set your presets in degrees per second. Use **+** or **−** to add or remove a preset. The app shows how long a full 360° turn takes at each speed. Press your **Switch speed** bind in-game to cycle through the presets.
3. Under **Mouse**, enable **Match my CS2 settings automatically** or enter your in-game sensitivity manually. Set **Mouse DPI** to see the estimated mouse travel for a full turn. Set **Slow-down key speed** to the percentage of the current preset you want while holding the slow-down bind. The advanced `m_yaw` field lets you match a custom in-game value.
4. Under **Games**, enable **Only turn while one of these games is in front** to restrict turn binds to the selected games. Use **Add a game** to edit the list, and the bottom toggle to turn the binds on or off.

## Anti-cheat

Turnbinds sends simulated mouse input. Games, servers, and anti-cheat services can restrict or block simulated input. Check the rules for the game, server, or service you play on.

## Building the console version

The C++ source in `src/` builds the original console-based Turnbinds 2.2.0. The Windows GUI is distributed here as the bundled `turnbinds-v3.exe`.

Run this from the repository root with Docker to build the 64-bit Windows console executable at `build/turnbinds.exe`:

```sh
docker build . -o ./build --progress=plain
```

The bundled `turnbinds.exe` uses `turnbinds.ini`. In its console, use the up and down arrows to navigate, Enter to edit a setting or rebind a control, and the left and right arrows to cycle values or toggle a setting. Press Esc or Ctrl+C to quit.
