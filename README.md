# Antimony 1.1.2

Levi Launcher mod for Minecraft Bedrock 1.26.66.1 (Android, arm64). Walks the player between positions you set in a WindUIBE window and draws the route as an overlay. Formerly called Route Walker.

WindUIBE is built into this mod (the loader is compiled in at build time from https://github.com/RealBatu20/WindUIBE, MIT). No separate WindUI levipack is needed. Remove the old Route Walker mod before installing Antimony, they hook the same game functions.

## What works in this build

- UI: Route, Control and About tabs (WindUIBE).
- Walking between positions (hooks NormalTick, writes the MoveInput component and the player's yaw).
- Ground, hole and lava checks through the block reader (GetBlock and IsSolidBlockingBlock hooks).
- Route overlay: line between positions, or numbered block outlines. OFF by default (`overlay=1` in the config). Registering it through the launcher Mod Menu API crashed the game on launcher 1.7.2 in v1.1.0, so it is deferred until a world is rendering and protected by the crash guard.
- Diagnostic log and config file for finding the missing game offsets.

## Not in this build

- Auto mine, bridging, hotbar switching. The route pauses with a message if they are on.
- The hooks and the built-in WindUI overlay have not been run on a device yet. Read `LOG_GUIDE.md` and send the log after the first test.

## Build

Push to `main`, or Actions -> Build Antimony.levipack -> Run workflow. Download the `Antimony` artifact; it holds `Antimony.levipack`. A tag like `v1.1.2` also publishes a release. The build needs network access (it fetches WindUIBE and the other libraries) and python3.

## Files

- `main.cpp`, `RouteWalkerMod.*` mod lifecycle, the embedded WindUI start and the three worker threads (UI, hooks, config reload).
- `RouteWalkerUi.*`, `WindUI.h`, `WindUI.hpp` UI. WindUI files are unchanged from WindUIBE (MIT, `WindUI-LICENSE.txt`). The loader itself is not stored here, `CMakeLists.txt` fetches it (pinned commit) and renames its lifecycle exports to `WindUIBE_*`.
- `icon.png` mod thumbnail.
- `RouteState.h` positions, settings, start and stop requests.
- `RouteEngine.*`, `RouteDriver.*`, `RouteAssist.*`, `RouteUiReporter.cpp`, `IGame.h` route logic, independent of the game.
- `RouteGame.*` the game side: hooks, block reading, walking, probe, crash guard.
- `RouteSignatures.h` byte signatures (BedrockTools 1.5.14), all 12 checked unique on build-id e96ddd68541814923c35460f8b99f27a66c51232.
- `GameMove.h` entt component lookup, MoveInput write, feet, eye and yaw reads. Every pointer is read with `RwSafe.h`.
- `RwSafe.h` safe memory reads and writes. `RwDiag.h` log and crash guard. `RwConfig.h` config file.
- `RouteOverlay*.{h,cpp}` projection math, Mod Menu drawing, and the setupCamera hook.
- `LOG_GUIDE.md` how to collect and read the log.

## Config

`Download/RouteWalker_config.txt` is created on first start. See `LOG_GUIDE.md` for every key. Log: `Download/RouteWalker_diagnostic.txt`.
