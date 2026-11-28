# Turnbinds

Turnbinds is a Windows utility for Counter-Strike 2 and other Source games. Hold a key or mouse button to turn left or right at a steady speed using simulated mouse movement. Switch between preset speeds in-game for surf and other movement modes.

The original `turnbinds.exe` was created by mat (t5mat). labanshee added the graphical interface. [Original Turnbinds project](https://github.com/t5mat/turnbinds)

## Getting started

Download [turnbinds-v3.exe](./turnbinds-v3.exe) and [turnbinds-v3.ini](./turnbinds-v3.ini) into the same folder, then run the executable on Windows. Turnbinds saves changes automatically.

- The **On/Off** switch turns the binds on and off. Next to it you'll see whether Turnbinds is ready, waiting for your game, or paused.
- Click a speed to use it, or press your next-speed key in-game. The bottom of the window reminds you which keys cycle speeds and slow you down.
- **Settings** is where you edit speeds, rebind keys, set up your mouse and choose which games Turnbinds works in. Click any number to type an exact value, or scroll over it to nudge it. Under **Mouse** you can pull your sensitivity straight from CS2, and set your DPI, slow-turn speed and `m_yaw`.
- Everything works from the keyboard too. Tab moves between controls, Enter or Space presses, and the arrow keys nudge a slider or number (hold Shift for steps of 10). Keys 1 to 6 pick a speed.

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
