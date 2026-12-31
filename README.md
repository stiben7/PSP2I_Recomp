<h1 align="center"> Phantasy Star Portable 2 Infinity Recomp</h1>

<p align="center">
   <img src="asset/Logo.png" alt="Icon">
</p>

A recompilation project for **Phantasy Star Portable 2 Infinity (PSP2i)**, bringing the game to a native PC environment while preserving the original game's functionality and feel.

## AI Disclosure

This project makes **heavy use of AI-assisted development, primarily Claude**, for code analysis, reverse engineering assistance, debugging, implementation, and development tooling.

AI-generated code and suggestions are reviewed, tested, and integrated as part of the development process.

## Android edition (this fork)

This fork is built on [zmbkilla's PSP2I_Recomp](https://github.com/zmbkilla/PSP2I_Recomp) and its [psprecomp](https://github.com/zmbkilla/psprecomp) runtime: the recompilation itself is their work, and all credit for it goes to them. *Phantasy Star Portable 2 Infinity* belongs to SEGA; this is an unofficial fan project and contains no game files.

In my fork I made an Android build tuned for handhelds, which I test on my AYN Odin 2 Portal (Snapdragon 8 Gen 2, Adreno 740). I added optional graphics upgrades, a new interface, cheats and mods. Every graphics effect I added is optional and can be turned off in the settings panel.

> **AI disclosure:** I built this Android edition with the help of AI tools: **Claude Code** for code, reverse engineering and debugging; **SeedVR2** for upscaling portraits and textures; and **Codex (ChatGPT)** for enhancing the enemy portraits. I review and test every change on my own device.

> I have only tested the Android build with these changes. The shared renderer code (`port/host/gl_ge.c`) is also used by the macOS and Linux builds, which I have not rebuilt or tested yet.

### Support this project

I make this fan remaster in my free time. If you enjoy it and want to help me keep going, you can support me on Ko-fi:

<a href="https://ko-fi.com/zvenx"><img src="https://img.shields.io/badge/Ko--fi-Support%20this%20project-FF5E5B?logo=ko-fi&logoColor=white" alt="Support this project on Ko-fi"></a>

### How to get it

**Android**

1. Download `psp2i-remaster-recomp-0.4.apk` from [Releases](../../releases) and install it.
2. On the first start the app asks for four things: a data folder, **your own .iso** of the game, your PSP fonts (optional) and a texture pack .zip (optional).

The app does nothing without your own dump of the game: every model, texture, sound and line of text is read from your .iso. The dump has to be Phantasy Star Portable 2 Infinity (NPJH50332) with a decrypted EBOOT, the same one this build was made from. The app checks this and tells you if your .iso does not fit.

If you built the APK yourself before, uninstall that one first (it is signed with a different key). Your saves and settings stay in your data folder.

**Windows, macOS, Linux, or building the APK yourself**

The setup script builds the game on your computer from your own dump:

1. Download `psp2i-setup.zip` from [Releases](../../releases) and unzip it.
2. Windows: double-click `setup_recomp.bat`. macOS or x86_64 Linux: `bash setup_recomp.sh`.
3. Give it your .iso, choose the version to build, and a folder with about 9 GB free. An Android build ends up in `<folder>/Android/psp2i-android.apk`.

### What's new

**29 December 2026: Version 0.4, lock-on without the strafe, palette on the direction keys**

The game's lock-on makes the character side-step around the target for as long as it is locked. I made that optional: with the strafe off you stay locked and run freely, as in newer action games.

![Lock-on with the strafe removed](docs/android/lock_no_strafe.gif)

* **Enable strafe when locking** (Settings → Controls, On by default = the game's own way). Off:
  * The lock holds whichever way the character faces or runs, and the camera keeps looking at the target.
  * Pressing lock finds the nearest enemy in every direction, also behind you.
  * Attacking turns the character to the target at once, so guns hit what is locked.
  * A dodge goes where the stick points, not into the target.
  * When the locked enemy dies, the lock moves to the nearest one.
  * Menus, the palette and weapon swaps keep the lock on the same enemy.
  * With **L target lock** on Toggle, the lock ends in two ways only: the lock button, or nothing left in range.
  * A gun in the left hand alone can lock too.
* **L3 = first person.** One press goes into the game's first-person view (L + Right on a PSP), the next press leaves it.
* **Subpalette on the directional buttons.** In play the direction keys only moved the camera, which the right stick already does. With **D-pad in play** on Palette (Settings → Controls; the default for new players, Camera is the game's own way), a direction key brings the palette up by itself, no need to hold ×: Up and Down step through the weapons (hold to keep scrolling), Left and Right reach the other columns, and it closes a moment after the last key.

  ![The palette on the direction keys](docs/android/dpad_palette.gif)
  In a game menu the direction keys stay the menu's own.
* **Palette opens on the right page.** L or R held before the palette came up (a latched lock-on, a guard) used to turn its page at once, so it opened on the items. Now only a press made while the palette is up turns the page.
* **Textures Low and Medium swapped.** Where both exist, a hand-made texture looks better than a SeedVR2 upscale, so it is now the higher level: Low shows SeedVR2 first, Medium the hand-made one first. High is unchanged.

**29 December 2026: Version 0.3, an APK you can install**

No more building on a computer: install the APK, pick your own .iso, play. This entry also collects what I added since the last release.

*Getting started*

* **Ready-made APK.** The first-run screen asks for a data folder, your .iso, your PSP fonts (optional) and a texture pack (optional). If the .iso is not the right game or version, the app says why and lets you pick again.
* **Texture pack install in the app.** Pick a pack's .zip on the first-run screen or in Settings → Saves → HD texture pack; no unzipping by hand.
* **New on-screen controls.** PSP-style buttons: △ ○ × □ in their own colours, arrows on the direction keys, L and R, START and SELECT, and a clearer analog stick. Opacity and colour presets still apply.
* **Full button layout.** Settings → Controls → On-screen buttons: PSP or Full. Full adds a second stick for the camera, L2, R2, L3 and R3, for mods that need more buttons. (L3 has no use in the game yet.)
* **Touch stick answers at once.** The character moves on the first small thumb move, and full tilt no longer needs the thumb at the rim.

*Graphics*

* **Photon light.** Weapon photon blades light up what is near them. A setting in Graphics.
* **PSU-style lighting on characters**, Sun shading, the colour filter levels and the armor line glow (see 26 December below), now with a **live sun**: each area's sun direction comes from its sky, with a per-area file you can edit (`sun_areas.txt` in the data folder).
* **Room and lobby lights.** Indoor places are lit from their ceiling lamps; room lights are stronger; windows reflect.
* **Cloud shadows** fade out in caves.
* **Redrawn effects** (Textures High): sky and clouds, hit sparks, slash trails, explosions, fire, lightning, and the effects many Photon Arts and spells share.

*Performance*

* **Fewer freezes.** Log files are written by their own threads: writing to the SD card from the game and drawing threads froze the picture for up to 10 seconds.
* **HD images load in the background.** A draw whose HD image is not ready shows the game's own texture while a worker decodes it.
* **Shader cache.** Linked shader programs are kept on disk (10 programs: 270 ms down to 9 ms).
* **Smooth movies on slower chips.** Each movie picture was read out of the game's memory one pixel at a time (11 ms a frame). It is read in one go now; on a Snapdragon 7s Gen 2 tablet the opening went from about one late frame in five to none.
* **No wait for missing DLC.** A save that lists DLC the device does not have made the game try each file three times: 31 seconds of a still loading screen with 156 items. Missing files are skipped at once now (1 second).
* **Faster lobby loading.** The DLC folder is kept in memory from launch; the stall while the lobby loads went from 584 ms to about 270 ms.

*Mods and fixes*

* **Additional PA for melee and range, reworked.** Four art slots on every weapon, one-handed ones included: L+△ and L+□ call two more arts. In play L1 calls them; hold R too for the weapon in your left hand. R1 and R2 are the game's R, lock-on is on L2 and R3. Fixed: an L pick no longer replaces the main art.
* **Mission unlock mods.** Unlock Story Missions and Unlock Open Missions.
* **Playing without the PSP fonts:** notices no longer show underscores where the game uses wide spaces.
* **Playing without a texture pack:** fixed a crash when a save was loaded.
* **Eyepatch** no longer disappears from the character after a second save.

**27 December 2026: Cloud shadows**

PSU's Raffon fields have cloud shadows drifting over the ground; Infinity left them out. I read how PSU does it (a cloud picture laid over the map every 240 units, moving one repeat every 20 seconds) and brought it back.

* **Cloud shadows** (Off / Gentle / Strong). Soft shadows of the clouds drift over the ground, scenery and characters, in areas whose sky has moving clouds. Strong is as dark as PSU's. Needs Real shadows.
* **Lock-on toggle holds.** With Target lock on Toggle, guarding, dodging or any other action no longer drops the lock. It stays until you press the button again.
* **Texture dump saves costume parts.** With Texture dump on, costume pieces that have no HD version yet are saved to `new/parts`, ready to be redrawn.
* **One more glowing costume.** The decal of one more outfit joins the armor line glow.

**26 December 2026: PSU-style lighting and shading**

I compared the game with Phantasy Star Universe's PC client to see where its deeper look comes from. PSU has no colour grading and its textures have the same brightness; the difference is real shadows, glare, and how characters and areas are shaded. These options bring that over. All are in **Settings → Graphics**, off by default, and can be switched while playing.

* **Character lighting: PSU style.** A fourth choice next to Off, Soft and Full. Characters get a clear lit side and shaded side with a warm and cool tint, a soft rim, and a light streak across the hair like PSU's.
* **Sun shading** (Off / Gentle / Strong). Walls, slopes and the sides of objects that face away from the light are darker, while flat ground keeps its brightness. It uses the same light direction as the shadows, so rooms and fields get corners and depth. Needs Real shadows.
* **Color filter: four levels.** Natural (darker mid-tones so lamps and glows stand out, colours almost untouched), Enhanced, PSU less and PSU accurate, each a step deeper than the one before.
* **Armor lines glow.** The thin line patterns on costumes now feed the Glow effect: they shine in their own colour, follow the Glow slider, and stay dark where something covers them.
* **Salon, character select and wardrobe lighting.** Scenes with no map now get a studio light from above the camera's shoulder, so PSU-style character lighting no longer leaves the face in shadow there.
* **Shadow light: Area light (experimental).** Tries to find each map's own light direction from its painted shading, so shadows fall the way the area is lit. It only locks on in some areas; elsewhere the fixed light is used.
* **Rounding (experimental).** Cuts the triangles of characters, enemies and objects finer on the GPU and rounds them, so shoulders and arms lose their corners. It works, but it cost me about 9 fps on my Odin 2 Portal, and thin details and reflections can sink into the skin. Off unless you want to try it.
* The shadows no longer drag behind the camera when Area light is on.
* The armor line glow no longer shines through bodies in front of it.
* **Character models: Detailed** now works with every outfit in the field. Larger outfits used to stay a blue silhouette there because the detailed parts did not fit the memory the game gives a field character; detailed characters now get the amount the salon uses.
* Texture packs can hold smooth fade maps (`.ramp.png`) for line patterns and soft effects, so their edges stay clean at any size while the game still colours them.

### Roadmap

What I'm working on next, easiest first. Graphics comes first, then online play, then the Windows and macOS versions, then mods.

```mermaid
flowchart LR
    classDef done fill:#2e7d32,stroke:#1b5e20,color:#fff
    classDef next fill:#1565c0,stroke:#0d47a1,color:#fff
    classDef todo fill:#37474f,stroke:#263238,color:#fff

    subgraph G["1 · Graphics"]
        direction TB
        G0["HD UI, shadows, AO, glow<br/>Textures Very Low to High"]:::done
        G1["PSU color filter"]:::next
        G1b["HD clothes follow the<br/>Textures setting"]:::todo
        G1c["Head models switch<br/>without a restart"]:::todo
        G1d["UI fixes: icons and<br/>text spacing"]:::todo
        G2["Last blurry UI icons"]:::todo
        G3["Wall posters"]:::todo
        G4["Story scenes and<br/>loading screens"]:::todo
        G5["NPC detailed heads<br/>in missions"]:::todo
        G6["Last enemy textures"]:::todo
        G7["Shadow touch-ups"]:::todo
        G0 --> G1 --> G1b --> G1c --> G1d --> G2 --> G3 --> G4 --> G5 --> G6 --> G7
    end

    subgraph O["2 · Online"]
        direction TB
        O0["Local multiplayer, all<br/>systems together"]:::next
        O1["Online lobby server<br/>(12 players)"]:::todo
        O0 --> O1
    end

    subgraph P["3 · PC"]
        direction TB
        P1["Windows and macOS<br/>versions"]:::todo
    end

    subgraph M["4 · Mods"]
        direction TB
        M0["Extra Photon Arts<br/>Boost Photon Colors"]:::done
        M1["Eyepatch for all races"]:::todo
        M2["No room decoration limit"]:::todo
        M3["No armor module limit"]:::todo
        M4["Coloured names"]:::todo
        M5["Photon Blast colours"]:::todo
        M6["Mix any top and bottom"]:::todo
        M7["Weapon skins"]:::todo
        M0 --> M1 --> M2 --> M3 --> M4 --> M5 --> M6 --> M7
    end

    G --> O --> P --> M
```

Green is done, blue is what I'm doing now, grey is planned. Local multiplayer and the online lobby build on [InfinityPlus1](https://gitlab.com/rolandhazoto/Plus1) by rolandhazoto.

### Graphics

Same spot on my Odin 2 Portal, effects off and then on (real shadows High, ambient occlusion High, character lighting Full, glow 50%):

![Effects off and on](docs/android/effects_full.jpg)

Closer look: the tree throws a soft leafy shadow, my character casts a real shadow instead of the round blob, and the blade glows.

![Effects off and on, close-up](docs/android/effects_zoom.jpg)

All of these are in **Settings → Graphics** and can be switched while playing:

* **Real shadows** (Off / Low / Medium / High): shadows that follow the real shape of characters, enemies and bosses instead of the game's round blobs. Off brings the original round shadows back.
* **Object shadows**: trees, plants, furniture and scenery cast shadows too, with a longer shadow draw distance.
* **Contact shadows**: small, soft shadows where things touch the ground.
* **Ambient occlusion** (Off / Low / High): softly darkens corners, creases and the spots where objects meet.
* **Character lighting** (Off / Soft / Full / PSU style): Full also shades the characters themselves. PSU style gives them a lit and a shaded side, a rim and a hair streak, as in Phantasy Star Universe. (From the next version, the light covers the whole hair; before, it left out the solid part, which showed as a hard line across it.)
* **Sun shading** (Off / Gentle / Strong): sides of the scenery that face away from the light are darker; flat ground stays as it is. Needs Real shadows.
* **Cloud shadows** (Off / Gentle / Strong): the shadows of the clouds drift over the ground as in PSU, where the sky has moving clouds. Needs Real shadows.

  Raffon with its clouds moving (2x speed):

  ![Raffon clouds](docs/android/raffon_clouds.gif)
* **Shadow light** (Fixed / Area light): Area light is experimental and looks for each map's own light direction.
* **Color filter** (Off / Natural / Enhanced / PSU less / PSU accurate): contrast, saturation and gamma of the final picture, for PSU's deeper look.
* **Rounding** (experimental, off by default): rounds the corners of models on the GPU. Heavy.
* **Photon light**: weapon photon blades light the ground, the scenery and the character near them.

  Glow and Photon light off and on, in a dark spot:

  ![Photon light off and on](docs/android/photon_light_dark.jpg)

  While running, the blade lights the path:

  ![Photon light while running](docs/android/photon_light_run.jpg)
* **Enemy models** (Simple / Detailed): Detailed gives enemies the fuller meshes of Phantasy Star Universe, where it has them and they fit Infinity's skins. Below: Vahra, Infinity's own model (658 triangles, 128x128 texture) and the Detailed one (1,088 triangles), each with its mesh. The skin shown is Textures High, redrawn from PSU's texture at 1024x1024.

  ![Vahra, original and Detailed](docs/android/vahra_models.jpg)
* **Weapon detail** (Simple / Detailed, from the next version): Detailed gives weapons the fuller models of Phantasy Star Universe by SEGA, where it has them and they fit. It needs a file with the models that is not included here; without it, weapons stay as they are.
* **Glow** (0–100 slider): bloom around blades, spells, lamps, screens and the line patterns on armor.

  Glow at 0, 50 and 100:

  ![Glow at 0, 50 and 100](docs/android/glow_levels.jpg)
* **Render resolution** (native 272p, 408p, 544p, 612p, 720p, 1080p, 1440p), **FXAA anti-aliasing**, **anisotropic filtering**, **texture filtering** and **draw distance**.
* **Aspect ratio** (from 0.5; Android, macOS and Linux): 16:9 is the game's own. 16:10, 3:2, 4:3, 18:9, 20:9 and 21:9 show more of the scene and keep characters, menus and the HUD in shape. Stretch fills the screen and pulls everything along. Movies stay 16:9, and menus made for 16:9 show plain background in the extra space.
* **Textures** (Very Low / Low / Medium / High): which textures the game shows. Very Low is the PSP's own. Low shows SeedVR2 upscales first, Medium hand-made textures first, and High adds Codex (ChatGPT) versions where there is one. Up to version 0.3, Low and Medium were the other way round. Below: Koltova's skin at each level. The three pictures here were taken with the order of version 0.3, so where both exist their Low shows the hand-made texture and their Medium shows SeedVR2.

  ![Koltova at Very Low, Low, Medium and High](docs/android/textures_levels_koltova.jpg)

  In game, the same café pillar at Very Low, Low, Medium and High (High only changes enemies so far, so rooms look like Medium):

  ![Café at Very Low, Low, Medium and High](docs/android/textures_levels_room.jpg)

  In a fight with Koltova and Vahra: Very Low (top left), Low (top right), Medium (bottom left), High (bottom right):

  ![Field at Very Low, Low, Medium and High](docs/android/textures_levels_field.jpg)
* **Character models** (Simple / Detailed): Detailed gives your character the higher-detail head and body the game itself uses in the salon and on the save select screen, everywhere in the game. Simple keeps the lighter field models. For now the change needs a game restart. Below: Simple (left) and Detailed (right).

  ![Simple and Detailed character models](docs/android/models_heads.jpg)
* **HD movies** (off by default): an upscaled MP4 can replace any game movie (`movies/movies.ini`), played in sync with the game's own sound. The first upscales looked worse than the originals, so the original cutscenes play unless you switch this on.

In the same fight, all shadows and ambient occlusion off (left) and on (right):

![Shadows off and on in a fight](docs/android/shadows_field.jpg)

Rendering fixes:

* Weapon blades and costume parts that flashed for one frame (sub-lists read while the game was still writing them).
* Planet glow on the mission terminal was tiled 4x.
* Blue tint on some weapon parts.
* Arms separating from the body with some shop costumes.

### Performance

The game started at **6–9 fps** on the Odin. It now holds a **steady 60 fps** with all effects on.

* **Vertex uploads**: Adreno drivers waited for the GPU on every draw (one full sync per draw). Now uploads go into persistent mapped rings with fences.
* **Transform and lighting run on the GPU** (GLES 3.2), with a per-draw fallback to the CPU.
* **Memory access**: the recompiled code reads and writes guest memory at about 600,000 places. These were function calls; now they are inlined (`psprecomp` `mem.h`).
* **Object shadows**: the scenery sort no longer runs on every batch change. It used to cause 120 ms freezes in large areas.
* **Frame pacing**: a late frame is no longer presented twice. That used to fill the buffer queue and cause 1-second hitches at 44–48 fps.
* **Screens that are not exactly 60 Hz** (from 0.5, Android): the game now follows the screen's real refresh. My tablet's screen runs at about 57.7 Hz, so two frames a second were thrown away. On such a screen the game runs a little slower (about 4% there).
* **Every finished frame is shown** (from 0.5, Android): when a scene took too long, about half of the finished frames never reached the screen, and the fps counter did not show it.
* **Low-end devices** (from 0.5): copies that the next draw paints over are left out, simple surfaces use simpler shaders, and up to 720p the screen hardware enlarges the picture. On my tablet with a Unisoc T606, the first mission at 720p went from 27 to 46-52 fps with all effects off, and 612p holds the screen's full rate. I measured this in one mission only.
* **120 fps** (from 0.6, Android, experimental): Performance > Frame rate. The game itself steps 120 times a second, not only the picture. It needs a 120 Hz screen and a fast device; on a slower screen the game stays at 60. I compared running, dodging, attacks and menus with 60. Enemies, shops, story scenes and multiplayer are not tested at 120.
* **Flicker** (from 0.6): an older picture could come up for a moment after a newer one. Fixed.
* **Freeze on saving** (from 0.6): in a busy lobby the game could run out of its own memory and stop for good at "Overwrite save data?". It now gets more memory when it runs out.
* **Terrain detail** (from 0.6, experimental): draws fuller maps from a terrain file. That file is not included, and only Raffon Meadow has been tried, so leave it on Simple.
* **Threads**: the game and draw threads stay on the fast cores, with Android performance hints.
* Fixed VRAM readback hitches in the city and a fence stall in the control room.
* Fixed a freeze when skipping the opening movie.
* Audio no longer falls behind, and the 44.1 kHz output path is faster.

### Interface

Same screens with **HD UI** off (left) and on (right), taken on my Odin 2 Portal:

> **Work in progress:** some icons still need work, and some text spacing is off in places (for example a small gap inside a word), because the HD text uses a real font instead of the game's pixel letters. I'm fixing these as I find them.

**Menu icons and the HP / PP box**
![Menu icons](docs/android/ui_menu.jpg)

**Action palette**
![Palette](docs/android/ui_palette.jpg)

**Weapon information**: page 1 with the weapon list, then pages 2 (Photon Arts) and 3 (description)
![Weapon information](docs/android/ui_weapon_info.jpg)

**HUD sheet**: the game's sheet (left) and the HD one (right): redrawn R tab with a proper font, minimap arrow, and the small icons upscaled.
![HUD sheet](docs/android/ui_hud_sheet.jpg)

**Card counter crosshair**: it was a fixed low-res picture, now a clean drawing.
![Crosshair](docs/android/ui_card_crosshair.jpg)

* **Character name** (from 0.6, Android): the first entry on the Mods page renames the character you are playing, with the on-screen keyboard. It shows at once; save the game to keep it. A name has room for 31 characters.
* **Coloured names and chat** (names from 0.5, the rest from 0.6, Android): the keyboard's Color page colours the letters you type next. It has the game's own colours, and Custom for any other one, with sliders or a hex code. A colour of the game takes one character of the text, a custom one three.
* **Skin, hair and eye color** (from 0.6, Android): any color, by sliders or hex code, on the Mods page. Pick it in the salon, save it to the character, then save the game.
* **Hair tips** (from the next version, Android): the hair fades into a second color toward its tips. Pick the color and where the fade starts, right under Hair color on the Mods page. Other players on an older version see the hair without the fade.
* **Enemy sound variety** (Audio, from the next version): enemy sounds change pitch a little each time, as in Phantasy Star Universe. It uses the game's own sounds and starts switched on.
* **Small window** (from 0.6, Android): the button next to the eyepatch, the colors and the race opens them in a small window, so the character stays in view. Drag it, or press L1 / R1 to put it on the left or right.
* **Import mods** (from 0.6, Android): the first entry on the Mods page takes a zip or a folder with one or more mods in it. New mods start switched off; a mod you already have is replaced, and the old one is kept in the `mods_replaced` folder. Not tried on a device yet.
* **Longer chat messages** (from 0.6, Android): up to five lines in the speech bubble, about 75 letters, where the game cut them after two lines. Tap or drag in the text to move the cursor.
* **New settings panel** drawn in the game's style, with tabs for Graphics, Performance, Controls, Interface, Audio, Cheats and Mods. Open it with the floating gear button or by holding **Select + Start**. Two themes: Classic (PSP2 sky blue) and Infinity (grey and red).
* **Performance overlay** (Compact or Full: fps and frame time, plus temperature, GPU load, battery and memory) that can be moved, resized and faded.
* **On-screen touch controls**, hidden automatically while a gamepad is connected, with adjustable opacity and colour.
* **Chat**: while the chat is open, L1 and R1 page through the symbol sets, and the combat buttons (L lock, R1 Photon Art swap, L2, R2, R3) stay out of it.
* **R3 button** (Controls): Free by default, or Lock-on, which works like L.
* **L target lock** (Controls): Hold is the game's way, locked while the button is held. Toggle locks with one press and unlocks with the next, so a thumb is free for the camera.
* **Enable strafe when locking** (Controls, from 0.4): Off keeps the lock but lets the character run freely. See What's new.
* **D-pad in play** (Controls, from 0.4): Camera is the game's way. Palette, the default for new players, puts the subpalette on the direction keys: they open it and move in it without holding ×.
* **Right-stick turntable**: the right stick turns your character in the salon, the dressing room and on the character select screen. At terminals, storage crates and other menus it moves nothing.
* **HD UI** (one switch): menus, HUD sheets and icons redrawn as clean vector art, classic black PlayStation button prompts and analog nub, and sharp text.

### PSU music and sound effects (optional)

If you have your own copy of **Phantasy Star Universe (PC)**, the game can play PSU's clearer recordings of the same music and sound effects. Nothing from PSU is included here, and nothing in your PSU folder is changed. It takes about 800 MB.

* **Android**: copy your PSU folder (or only its `DATA` folder) to the device or an SD card, then open Settings, Audio, **Import PSU/Enhanced sounds** and choose that folder. A zip of it works too: the game unpacks what it needs and tidies up after. I haven't tested this button on a device yet.
* **macOS and Linux**: drop your PSU folder on the game window.
* **Windows**: drop your PSU folder on the game's program file, before starting it. I haven't tested this one yet.

The game finds the files it knows, copies or converts what it needs, checks it, and turns **PSU music** and **PSU sound effects** on. What your copy doesn't have stays the game's own, and so do the sounds PSU never had. You can switch both off in Settings, Audio (on a computer: `psu_music` and `psu_effects` in `psp2i.ini`).

### Fonts

* The game's text can use any TrueType font placed at `fonts/ui.ttf` in the game folder (I use **Michroma**, SIL Open Font License). Letters the font lacks fall back to the system Roboto, and Japanese to Noto Sans CJK.
* **Sharp HD text**: each letter the game draws is matched and redrawn at 4x from the font's distance field. Text stays crisp at any render resolution.
* **Re-spaced text**: the English patch places letters by its own width table. Words keep the game's layout but are re-divided by the new font's real letter widths, so nothing overlaps or drifts.
* Fixed symbols that stayed low-res: `&`, `j` (letters hanging left of the pen), and `%` and other symbols wider than the game's 20-pixel letter cell, which are now narrowed slightly to fit.

### Cheats and mods

* **Cheats**: reads PPSSPP / CWCheat files (`cheats/NPJH50332.ini` in the game folder, or PPSSPP's own `PSP/Cheats/NPJH50332.ini`). Cheats that patch the game's code also work: the 71 functions those codes touch are run by an interpreter while they are patched (`port/android/cheat_funcs.txt`). Your saves are copied to `save_backups/<date>` the first time a cheat is switched on each session.
* **Mods**: folders with a `mod.ini` that replace game files or add textures, each switchable in the Mods tab.
> **Note on the mods:** I have only tested them on my AYN Odin 2 Portal, so they might not work on every device. If a mod doesn't work for you, please [open an issue](https://github.com/stiben7/PSP2I_Recomp/issues) with your device name and what happened, and add your `psp2i_log.txt` if you can.

* **My mods** (in [`mods/`](mods/README.md)):
  * **Additional PA for melee and range**: melee weapons and guns get R+△ and R+□ Photon Arts, set in the game's own Photon Art slot window and used with R1, with the rod's R tab, names, icons and glow. R2 is guard.

    Inspired by PSO2, where every weapon can carry several Photon Arts at once. The game's own Photon Art window gets two new buttons, **R + △** and **R + □**:

    ![Assigning a Photon Art to R + triangle](docs/android/mod_pa_menu.jpg)

    Holding R switches the palette to the R arts, with the R tab lit (normal on the left, R held on the right):

    ![Palette, normal and with R held](docs/android/mod_pa_palette.jpg)

    The R arts in a fight with a double saber: Spiral Dance on R + △ and Cyclone Dance on R + □ (Glow at 35%, my usual setting):

    ![Photon Arts in a fight](docs/android/mod_pa_action.jpg)

    One-handed weapons work too. Here a weapon in each hand, left and right, each with its own arts, while I swap palettes:

    ![Swapping palettes with a weapon in each hand](docs/android/palette_swap.gif)
  * **Boost Photon Colors**: brighter element colours on weapon swings, and Photon Arts in the colour of the weapon's element.

    Every element gets Photon Arts in its own colour. Three examples (Glow at 35%, my usual setting):

    **Thunder** (yellow):
    ![Thunder Photon Arts](docs/android/mod_boost_thunder.jpg)

    **Neutral**, 0% element (green):
    ![Neutral Photon Arts](docs/android/mod_boost_neutral.jpg)

    **Light** (white): a special recolour. In the original game light Photon Arts are grey, so the mod makes them a true white. I may add a toggle later for anyone who prefers the original grey.
    ![Light Photon Arts](docs/android/mod_boost_light.jpg)

### Building this fork

```bash
git clone --recursive -b psp2i-unofficial-remaster+arm64recomp https://github.com/stiben7/PSP2I_Recomp.git
```

For a normal build, use the setup script ([How to get it](#how-to-get-it)): it clones this branch, generates the game code from your EBOOT and applies `port/patches/game_gen.patch` (my hand edits to the generated code). The `psprecomp` submodule points to [stiben7/psprecomp](https://github.com/stiben7/psprecomp/tree/android-fixes) (branch `android-fixes`), which holds my runtime changes. After that, follow [Building](#building) and use the Android setup script as upstream does.

### Other fixes

* Black screen on first start (the file pickers left an abandoned surface).
* PPSSPP and PSP saves load without a keys file: on Android, Settings → Saves → Import saves, then pick a zip with the save in it or the `SAVEDATA` folder. The save-data keys are the ones in PPSSPP's public source (credit: the PPSSPP project). New saves are written unencrypted, which PPSSPP also reads. To write encrypted saves for a real PSP, put your own `keys/psp_keys.txt` in the data folder. To build without the keys, delete `port/host/savekeys_builtin.c`. The Windows build still needs the keys file.
* Freeze after loading a save (the file thread's queue was being served from the wrong thread).
* Game message dialogs (`sceUtilityMsgDialog`) are shown.

## Still to do

Engine work still open: a better way to enhance the cutscenes (the first HD movies were not good enough), a 120 Hz mode on Android, optional colour/contrast, fog and metal-shine effects, and testing the shared renderer changes on macOS and Linux.

## About

**PSP2I_Recomp** is a recompilation project for *Phantasy Star Portable 2 Infinity*.

The current goal is to produce a native PC build of the game while maintaining compatibility with the original game logic and improving the experience with modern PC features.

This project is based on the output of the PSP recompilation toolchain and ongoing community reverse-engineering efforts.

## Capabilities

Current capabilities include:

* Native Windows, Android, Mac Os and Linux (experimental) executable
* Direct3D 11 rendering
* OpenGL rendering
* Render scale, resolution, fullscreen and UI scale options
* Draw distance option
* SDL3 input support
* Keyboard and controller input, with rebindable keyboard/mouse keys
* Right-stick camera control, mouse camera, stick sensitivity and deadzone
* Circle/Cross swap
* Experimental 120 fps mode (display must support 120fps to show option)
* Interpolated 120 fps mode (game runs 60 fps while rendering is done at 120 fps)
* Optional 60 FPS mode
* Original 30 FPS mode
* FPS fixes for animations, movement and timers at 60 / 120 fps
* FPS counter
* Master, music and sound effect volume
* Font option
* Official website loading (shown in the game window)
* mod options
* Model extraction (glTF) and loading of replacement models
* Password for Adhoc rooms
* Joining Adhoc rooms mid session
* PSN-only missions playable in Adhoc
* Restart game from the menu
* plugin system using web assembly: one `.wasm` file for every platform, loaded and reloaded while the game runs, with its own settings page in the menu
* Setup scripts that download the tools and build the game from your own ISO: Windows and Android with `setup_recomp.bat`, Mac, Linux and Android with `setup_recomp.sh`. Downloaded tools stay in one folder and can be deleted at the end (published as a release for each commit)

> This project is actively being developed. Capabilities and compatibility may change as development progresses.


## Features not planned/supported

PSP2I is not planned to support:

* Infrastructure: requires porting over ppsspp code which is GPL licensed. May require a separate plugin which recomp currently supports


## Issues

Current issues include:

- 120 fps adds more bugs compared to the current 60 fps patch.
- interpolated 120 fps has mild rendering bugs (aside from 60 fps bugs)

## Building

### Requirements

- Windows
- Visual Studio with C++ development tools
- CMake
- Git
- An internet connection for the first CMake configure: it fetches SDL3, FFmpeg's ATRAC decoder sources, OpenH264's headers, bzip2 and the webview library (see [Licences](#licences))
- A legally obtained copy of *Phantasy Star Portable 2 Infinity*

### Build

Clone the repository and the `psprecomp` dependency:

```bash
git clone https://github.com/zmbkilla/PSP2I_Recomp.git
cd PSP2I_Recomp
git clone https://github.com/zmbkilla/psprecomp.git
```

Build `allegrexrecomp`:

```bash
cmake -S psprecomp -B psprecomp/build
cmake --build psprecomp/build --config Release --target allegrexrecomp
```

Generate the PSP2i recompilation code from the game's `EBOOT.BIN`:

```bash
cd port

../psprecomp/build/tools/allegrexrecomp/Release/allegrexrecomp.exe emit ../FinalBuild/EBOOT.BIN gen recomp --hooks hooks.txt --fixes fixes.txt --switches switches.txt --fps30 fps30.txt --siteload siteload.txt --hook-all

cd ..
```

Build the PSP2i executable:

```bash
cmake -S port -B port/build
cmake --build port/build --config Release --parallel --target psp2i
```

The resulting executable is:

```text
port/build/Release/psp2i.exe
```

The build puts `SDL3.dll`, `psp2i_atrac.dll` (the music decoder) and a `licenses/` folder next to the executable; place them next to executable. No FFmpeg DLLs are needed any more. Cisco's OpenH264 (movies) is not part of the build: the game downloads it from Cisco on first start, and it must not be bundled into archives you share.

### Optional Checks

The following commands can be used to verify that the expected PSP2i hooks are present:

```bash
grep -c "0x08D3F3B4\|0x08D3F418\|0x08D4C5C0\|0x08D3F470\|0x08D4C604\|0x08B8D840" port/hooks.txt
grep -c "hook_hang_fatal\|hook_game_report" port/host/gamelog.c
```

These commands only verify the source files and do not modify the project.

### Notes

The recompilation step requires a game `EBOOT.BIN` obtained from a legally owned copy of the game. The original game data is not included in this repository.

`allegrexrecomp` must be built before running the `emit` command because the `emit` step uses the generated `allegrexrecomp.exe`.

The `emit` command reads `FinalBuild/EBOOT.BIN` and generates the recompilation sources in `port/gen/`, which are then compiled as part of the `psp2i` target.



## Credits

### PSP Recompilation Project

This project builds upon the work and tooling provided by **psprecomp**, which makes the recompilation of PSP software possible.

### FFmpeg

The game's ATRAC3plus music is decoded by **FFmpeg**'s ATRAC decoder, built as its own DLL.

### PSP2i Community

Thanks to the **Phantasy Star Portable 2 Infinity community** for research and documentation of the game and providing mods like the fan translated patch. Thanks to Blade for the logo

### This fork

* **[zmbkilla](https://github.com/zmbkilla)**: the PSP2i recompilation and psprecomp, which this fork is built on.
* **Rozalin**: [PSP2i Texture Restoration](https://psp2i.wiki/w/PSP2i_Texture_Restoration), the base HD texture pack. **M4he**: [PSP2i Texture Extension Pack](https://psp2i.wiki/w/PSP2i_Texture_Extension_Pack).
* **[rolandhazoto](https://gitlab.com/rolandhazoto/Plus1)**: InfinityPlus1, whose Multi Mode connection for more than Windows I use for local multiplayer.
* **[Peanuts Native](https://github.com/stiben7/peanuts-native)** (MIT): the update check in the Android launcher comes from it.
* **[kirigaia](https://github.com/Kiri235)**: the replacement-music patch that gave me the idea of recognising a track by its first frames, and how to read PSU's music files.
* **SeedVR2** (ByteDance Seed) for the upscales, and the **Michroma** font (SIL Open Font License).
* **SEGA** for Phantasy Star Portable 2 Infinity and its art.

## Licences

This project's own code (the port, its host code and build scripts) is under the
[MIT License](LICENSE). It covers this code only: not the game, whose files you
supply yourself and which are never in this repository.

The build contains or downloads the following. Each licence text is copied into `licenses/` next to the executable.

| Component | Licence | How it is used |
|---|---|---|
| [psprecomp](https://github.com/zmbkilla/psprecomp) | MIT | The recompiler and runtime, compiled in. Its [THIRD_PARTY.txt](https://github.com/zmbkilla/psprecomp/blob/main/THIRD_PARTY.txt) carries uOFW's MIT notice (the save-data cipher) and pspsdk's BSD notice (the savedata encryption steps, from Jim Paris and psp123's samples). |
| [InfinityPlus1](https://gitlab.com/rolandhazoto/Plus1) | MIT | Multi Mode's direct connection on Android, macOS and Linux (`port/host/adhoc_link*`, `port/net`), compiled in. Its notice is in `port/net/LICENSE-InfinityPlus1.txt`. |
| [SDL3](https://github.com/libsdl-org/SDL) | zlib | `SDL3.dll`: controllers and sound. |
| [FFmpeg](https://github.com/FFmpeg/FFmpeg/tree/n5.1.4) release n5.1.4, `libavcodec/atrac*` | LGPL 2.1 or later | `psp2i_atrac.dll`, loaded at run time. Built from FFmpeg's own files (the build refuses any file without FFmpeg's LGPL notice) and this project's small compat layer, which is also LGPL 2.1 or later; it is built from its own repository, `psp2i_atrac` (next to `port/`). The DLL's complete source ships next to it as `licenses/psp2i_atrac-source.zip` (builds on its own); you may replace the DLL with your own build. |
| [OpenH264](https://github.com/cisco/openh264) 2.6.0 | BSD-2-Clause (headers); Cisco's binary licence (DLL) | Movies. Only the headers are used at build time; the game downloads Cisco's DLL from Cisco on first start (`openh264=off` in `psp2i_display.ini` turns this off). |
| [bzip2](https://sourceware.org/bzip2/) 1.0.8 | BSD-style | Compiled in, to unpack Cisco's download. |
| [webview](https://github.com/webview/webview) 0.12.0 | MIT | "Open website": the page in the game window. |
| [WebView2 SDK](https://www.nuget.org/packages/Microsoft.Web.WebView2) header 1.0.2903.40 | BSD-3-Clause | The same; the page is drawn by Windows' own Edge WebView2, nothing extra is shipped. |
| [WAMR](https://github.com/wasm-micro-runtime/wasm-micro-runtime) WAMR-2.4.6 | Apache-2.0 WITH LLVM-exception | Runs `.wasm` plugins, compiled in from `port/third_party/wamr`. Files changed for PSP2i are listed in `port/third_party/wamr/README_PSP2I.txt`. |
| Gradle wrapper (`port/android/gradlew*`) | Apache-2.0 | Android builds only. |
| [stb_truetype, stb_image, stb_image_write](https://github.com/nothings/stb) | MIT or public domain | Android: fonts, HD text, PNG loading and texture dumps (`port/host/third_party`). |
| [xxHash](https://github.com/Cyan4973/xxHash) | BSD-2-Clause | Android: texture pack hashes (`port/host/third_party/xxhash.h`). |

### References

Facts only (numbers, layouts, formats), no code copied; each use is cited where it is used:

- [pspsdk](https://github.com/pspdev/pspsdk) (BSD-style): PSP call names, structures and error codes; its savedata samples for the save encryption steps (code derived, notice kept).
- [uOFW](https://github.com/uofw/uofw) (MIT): firmware behaviour (ATRAC, the save-data cipher).
- [pspautotests](https://github.com/hrydgard/pspautotests): behaviour recorded on real hardware, cited only.
- Public specifications: MIPS32, Khronos OpenGL / OpenGL ES, S3TC, RFC 1951 (DEFLATE), ISO/IEC 13818-1 and 14496-10 (MPEG / H.264), FIPS-197, NIST SP 800-38A, RFC 4493, FIPS 180-4.

## Experimental Apple Silicon macOS build

A native SDL3/OpenGL build with FFmpeg movie decoding is available. See
[the macOS build instructions](port/macos/README.md) for dependencies, game-file
setup, controls, limitations, and decoder validation. Run `./build_macos.sh`
to build, then `./Launch-PSP2i.command` to play.
