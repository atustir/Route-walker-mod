# Getting information from the game (Route Walker 1.1.1)

The mod writes everything it sees into one text file. Send that file back and the missing offsets can be filled in.

## Where the files are

| File | What it is |
| --- | --- |
| `Download/RouteWalker_diagnostic.txt` | The log. Same text as the next row. Start here. |
| `route_walker_diag.txt` in the mod's `data` folder | Same log, kept as a backup if Download cannot be written. |
| `Download/RouteWalker_config.txt` | Settings. Created on first start. Edit and save, the mod reloads it within 3 seconds. |
| logcat tag `RouteWalker` | Same lines, if you have a logcat viewer. |

Both log files are cut back automatically when they pass 400 KB. Delete the log before a test session so it only holds that session.

## What to do in the game (about 5 minutes)

1. Install the WindUI levipack and the Route Walker levipack, enable both, start the game.
2. Join a world and stand still on flat ground for 10 seconds.
3. Walk test: open `RouteWalker_config.txt`, change `walk_test_id=0` to `walk_test_id=1`, save. Within 3 seconds the player should walk straight ahead for 2 seconds. Repeat with `walk_test_id=2` and `walk_test_mode=jump` to test jumping. Change the number each time.
4. Push the joystick forward for 3 seconds, release.
5. Scroll the hotbar from slot 1 to slot 9 and back.
6. Break one block by hand, then another block of a different type.
7. In the Route tab set Position 1 and Position 2 about 10 blocks apart on flat ground. In the Control tab turn Auto mine and Bridge OFF, press Start.
8. Leave the world and close the game normally.
9. Send `RouteWalker_diagnostic.txt` (upload it to the shared Claude folder on Drive or attach it to the chat).

## Lines worth looking at

| Line starts with | Meaning |
| --- | --- |
| `game signatures` | Each hook address next to the expected one. All five non-zero and equal to `expect` means the signatures match this build. |
| `NormalTick hook result 0` | The per-tick hook is installed. Anything else means the game logic cannot run. |
| `first local player tick` | The player was recognised. If it never appears, send the lines around `NormalTick ran ... never matched`. |
| `local player from ClientInstance vtable+0x130` | The camera hook found the player. |
| `status:` | Counters every 6 seconds: `local` = player ticks, `walkOk` = walk writes, `blockCalls` = block reads, `blocksReady=1` = block reading works. |
| `t<number> actor=...` | Once per second: feet, eye, yaw, MoveInput state. `BAD` next to a field means that offset is wrong. |
| `MOVEINPUT change` | Raw input bits when you touch the joystick. Confirms the walking input component. |
| `WALK TEST` | Start and end position of the test. Moved more than 3 blocks means walking works. |
| `air check`, `air block =` | Block reading set-up. Needed for ground and hole detection. |
| `block ... name=... kind=` | Block names seen. `kind=2` is lava, `kind=3` is water. If names show `?`, lava detection does not work yet. |
| `block name found at block+` | Where the block name sits in memory. |
| `BlockSource now` | The block world pointer that was chosen. |
| `StartDestroyBlock hook` | Fires when you break a block by hand. Gives the GameMode pointer and its vtable for auto mine. |
| `SCAN:` | Where inside the player object the BlockSource and GameMode pointers are stored. |
| `INV` and `HOTBAR:` | Inventory chain and slot contents. A `PlayerInventory+0x..` change line when you scroll the hotbar marks the selected-slot field. |
| `overlay:` | Overlay camera and what was drawn. |
| `route stopped`, `route progress`, `route finished` | What the route engine did. |
| `crash guard` | A step was switched off because the previous run ended while it was running. |

## Crash guard

Risky steps (the hooks, walking writes, block reads) write a small flag file `guard_<name>.flag` in the data folder before they run and delete it after a few good ticks. If the game crashed in between, the flag is still there on the next start and that step stays off, with a `crash guard '<name>'` line in the log. After a crash, start the game again once, then send the log: it will say which step it was.

To turn the step back on, set `probe_retry=1` in `RouteWalker_config.txt` and restart the game. Set it back to 0 afterwards.

## Settings

| Key | Default | Use |
| --- | --- | --- |
| `overlay` | 0 | 1 = draw the route overlay. Off by default because the launcher Mod Menu call crashed the game once. Turn on only after walking works. A crash right after `registering the overlay module` switches it off for the next start (`probe_retry=1` re-enables). |
| `fov`, `width`, `height` | 70, 1920, 1080 | Overlay projection. Set to your in-game FOV and your screen size in pixels if the lines sit in the wrong place. |
| `line_end_absolute` | 1 | Set to 0 if overlay lines look stretched or point at the wrong spot. |
| `route_tick` | 1 | 0 = never run the route engine, only log. |
| `hook_blocks`, `hook_gamemode`, `use_blocks` | 1 | 0 switches the block reader or the destroy-block hooks off (game restart needed). |
| `probe` | 1 | 0 = no probe lines, only status lines. |
| `probe_inventory` | 1 | 0 = skip the inventory probe. |
| `probe_interval_ticks` | 20 | Ticks between the periodic `t...` lines. |
| `probe_max_lines` | 900 | Probe line limit per game start. |
| `probe_retry` | 0 | 1 = clear all crash guard flags at the next start. |
| `walk_test_id`, `walk_test_ticks`, `walk_test_mode` | 0, 40, forward | Change the id to run one walk test. Mode is `forward` or `jump`. |

## Safety until the log is checked

- Auto mine and Bridge over holes are not in this build. The route pauses with a message if they are on and needed.
- Keep routes away from lava and deep water until the log shows `kind=2` for a lava block.
- Test in a creative or throw-away world first.
