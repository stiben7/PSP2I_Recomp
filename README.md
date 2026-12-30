# PSP2i Unofficial Remaster: test builds (Android)

This branch is for testers. It holds one test build of my unofficial remaster of Phantasy Star Portable 2 Infinity, and notes on what is in it. It is **not a release**: things can break. The latest release is on the [Releases page](https://github.com/stiben7/PSP2I_Recomp/releases).

## Download

**[psp2i-remaster-recomp-0.4-multiplayer-test.apk](https://github.com/stiben7/PSP2I_Recomp/raw/refs/heads/dev-testing/psp2i-remaster-recomp-0.4-multiplayer-test.apk)** (96 MB, built 2026-12-30, arm64, Android 7 or newer)

SHA-256: `af3202e3a1bbf4bebdca78de9aa6b70ecffa137e6b9291aa7e915cdcdce748ef`

1. **Back up your saves first.**
2. Install it over version 0.3 or 0.4; your settings and saves stay. If you built the app yourself, uninstall that one first: it is signed with a different key. Your data folder stays.
3. New here? You need your own disc image of the game. No game assets come with the app.

## Source code

This branch now also has my current source code. It is **newer than the test build above** and not finished: it adds the Android launcher with update notices, and PSU recordings for the mission music and sound effects. Building works as described in the [project README](https://github.com/stiben7/PSP2I_Recomp#readme). Clone it with `git clone --recurse-submodules -b dev-testing https://github.com/stiben7/PSP2I_Recomp.git`.

## What is new since 0.4

### Local multiplayer (Multi Mode)

Up to 4 players, connected directly, no server needed.

* **Everyone needs this same build**, on the same Wi-Fi.
* **Host:** Mode Select > Multi Mode > Form Party. Keep port 27321. Your address is in Settings > Multiplayer.
* **Others:** Mode Select > Multi Mode > Join Party, then type the host's address and port.
* Join one at a time, a few seconds apart. You can also join after the party has started.
* Keep the game open and the screen on. An app in the background stops, and the party drops you after a while.
* **Not on the same Wi-Fi?** Use a private network app such as Tailscale or ZeroTier and the host's address there, or the host opens TCP port 27321 on the router. I have not tested either yet.
* New Settings page **Multiplayer**: your address, port, VPN address, room, players, the last address you joined, and Internet missions (adds the online-only missions to local play).

### Chat keyboard

* A full-width keyboard for chat and names, with the game's own emoticons.
* A chat button on the screen opens it directly. Long-press to move it. Settings > Interface turns it off, or brings the PSP's small keyboard back.

### Button signs

* **Button type** (Settings > Interface): PS, Xbox, PS colour or Xbox colour. It changes the signs in menus, weapon actions, touch controls and the keyboard.
* **Swap Circle and Cross** (Settings > Controls) now changes the signs too, everywhere.
* The game's confirm button now also chooses on the keyboard and in Settings: Circle chooses and Cross closes, the other way round with the swap on.

### Saves

* PPSSPP and PSP saves open without a keys file.
* Import saves from a .zip, not only a folder. Your current saves are backed up first.
* Messages now say why an import did not work.

## Please test

* Finishing a mission together: rewards, and the way back to the lobby
* A mission with 3 or 4 players
* A party with a password
* Playing over the internet or a VPN
* Button signs on weapon actions in a mission, and the touch controls with the swap on

What I have seen working: three devices in one party, and two players in a mission together.

## Known problems

* When two players join within a few seconds of each other, the first can be cut off and has to join again.
* Some dialogue that loads later can still name the old buttons.

## Report a problem

[Open an issue](https://github.com/stiben7/PSP2I_Recomp/issues) with your device, what you were doing and how many players were in the party. The file `logs/psp2i_log.txt` in the game's data folder helps a lot. It can hold network addresses, so look through it before you post it in public.

## Credits

* **[zmbkilla](https://github.com/zmbkilla)**: the PSP2i recompilation this Android version is built on.
* **[rolandhazoto](https://gitlab.com/rolandhazoto/Plus1)**: InfinityPlus1 (MIT, notice in [LICENSE-InfinityPlus1.txt](LICENSE-InfinityPlus1.txt)), whose Multi Mode connection I use, and the idea of button signs that follow the swap.
* **Rozalin** and **M4he**: the PSP2i texture packs.
* **Phantasy Star Universe (SEGA)**: the detailed models and the lighting style.
* **PPSSPP**, for the save and texture pack formats this app reads.

I made this project with the help of AI tools: SeedVR2 for the upscales, Codex (ChatGPT) for the redraws, and Claude Code for the code and tooling. I checked the results in game on my own devices.

Free, for personal use with your own copy of the game. Phantasy Star Portable 2 Infinity © SEGA; Fanta artwork © The Coca-Cola Company. This is a fan project, not affiliated with or endorsed by SEGA.
