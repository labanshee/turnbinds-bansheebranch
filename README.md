# Turnbinds

Turnbinds is a Windows utility for Counter-Strike 2 and other Source games. Hold a key or mouse button to turn left or right at a steady speed using simulated mouse movement. Switch between preset speeds in-game for surf and other movement modes.

Turnbinds was created by mat (t5mat); labanshee added the graphical interface. [Original Turnbinds project](https://github.com/t5mat/turnbinds)

## Getting started

1. Download `turnbinds-v3.exe` from the [latest release](../../releases/latest).
2. Put it in a folder of its own, such as `Documents\Turnbinds`. Your settings are saved next to it in `turnbinds-v3.ini`.
3. Double-click it. There's nothing to install, and it needs 64-bit Windows 10 or 11.

**"Windows protected your PC"?** Windows shows this for apps that aren't code-signed, which Turnbinds isn't. Click **More info**, then **Run anyway**. You'll only be asked the first time. If your browser warns about the download, choose **Keep**.

To update, download the new exe and replace the old one; your settings stay. To uninstall, delete the folder.

- The **On/Off** switch turns the binds on and off. Next to it you'll see whether Turnbinds is ready, waiting for your game, or paused.
- Click a speed to use it, or press your next-speed key in-game. The bottom of the window reminds you which keys cycle speeds and slow you down.
- **Settings** is where you edit speeds, rebind keys, set up your mouse and choose which games Turnbinds works in. Click any number to type an exact value, or scroll over it to nudge it. Under **Mouse** you can pull your sensitivity straight from CS2, and set your DPI, slow-turn speed and `m_yaw`.
- Everything works from the keyboard too. Tab moves between controls, Enter or Space presses, and the arrow keys nudge a slider or number (hold Shift for steps of 10). Keys 1 to 6 pick a speed.

## Anti-cheat

Turnbinds moves your mouse for you. It never reads or changes the game, but anti-cheat can still tell the movement isn't coming from your hand.

- **FACEIT and other third-party anti-cheat:** quit Turnbinds before you play there. Those platforms ban scripts and macros that give an edge, and they can ban your account for it.
- **Valve matchmaking:** Valve doesn't publish what VAC checks for, and automated input can get you kicked from official matches. No one can tell you it's safe there.
- **Where to use it:** offline practice, and community surf, bhop and movement servers that allow turn binds. Rules differ from server to server, so check first.

Using Turnbinds is at your own risk.

## Building from source

Run this from the repository root with Docker:

```sh
docker build . -o ./build --progress=plain
```

This produces `build/turnbinds-v3.exe`, a 64-bit Windows executable built from `gui/src/`.
