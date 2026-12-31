# Mods

Folder mods for my Android build of PSP2i. Each folder here is one mod.

The Android app already carries all seven, so there is nothing to install: open the settings (the gear button, or hold **Select + Start**) and switch them on or off in the **Mods** tab, also while playing. Additional PA and Boost Photon Colors start switched on, the others start off.

They need this fork's Android build. Some of them switch on code in the app, so the folder alone does nothing on other builds or on a PSP.

## Adding another mod

* **Import mods** (from 0.6, Android): the first entry in the Mods tab. Pick a zip with one or more mods in it, or a mod's folder. New mods start switched off. A mod you already have is replaced, and the old one is kept in the `mods_replaced` folder. This is new, and I have not tried it on a device yet.
* **By hand**: copy the mod's folder into the `mods` folder inside the game's data folder (the folder that holds `psp2i.ini`) and start the game again.

## Additional PA for melee and range

`Additional-PA-for-melee-and-range/` (`extra_photon_arts=on` in `mod.ini`)

Melee weapons and guns get two more Photon Art slots, **R+△** and **R+□**, the way technique weapons have R techniques.

* **Setting them**: use a Photon Art disk as usual. The game's own slot window now opens for melee weapons and guns too, offering △, □, R+△ and R+□. Pick R+△ or R+□ to put the art there. Plain □ is shown but refused, because □ is the normal attack on melee weapons (on guns the art is on □, so plain △ is refused).
* **Using them**: hold **R1** and press △ or □. Damage, animation, glow and particles are the R art's own.
* **Guard**: **R2** is guard (on weapons the game lets guard). Technique weapons can now guard on R2 even with R techniques set (the game only lets a rod guard while its R slots are empty).
* **Palette**: melee weapons and guns get the rod's R tab. While R1 is held, the palette shows the R arts' names and icons (empty slots show the empty icon), and the button flash shows on the button you pressed.
* The R arts are stored in unused bytes of the weapon's own record, so they stay with the weapon.

How it works (for other modders) is written at the top of `port/host/extra_pa.c`. The edits it needs in the generated code are `port/patches/extra_pa_gen.patch`.

## Boost Photon Colors

`Boost-Photon-Colors/` (`boost.txt`, and `photon_arts=element` in `mod.ini`)

* Brighter element colours on weapon swings and slash arcs. Light's sparkle is drawn as light instead of the dark patch the game makes, and the ice trail is a lighter blue.
* Photon Arts take the colour of the weapon's element instead of their level tier. A weapon with no element uses its green swing-trail colour.

`boost.txt` lists the effect textures by hash: `<hash> <gain> [RRGGBB]` raises a texture's tint, and `<hash> tint RRGGBB RRGGBB` swaps one tint for another.

## Unlock Costumes

`Unlock-Costumes/` (`cheats.ini`)

* The clothing shops and the CAST parts shops sell everything they ever sell, whatever the story progress. You still pay for each item.
* Costumes the shops never sell (mission rewards, drops, downloads) are not added. The other shops keep their story stock.

It changes the game's checks only, not your save. It is off until you switch it on, and it needs version 0.5 or newer.

## Unlock Room Items

`Unlock-Room-Items/` (`cheats.ini`)

* Interior Designs sells every decoration, remodeling ticket and MySynth device it ever sells, whatever the story progress. You still pay for each item.
* Redecorate on the MySynth menu opens before the Little Wing registration in the story. You still need a remodeling ticket, and it stays closed in multiplayer.
* Items the shop never sells (mission rewards, downloads) are not added.

It works on its own or together with Unlock Costumes. It changes the game's checks only, not your save. It is off until you switch it on, and it needs version 0.5 or newer.

## Unlock Open Missions

`Unlock-Open-Missions/`: open, extra, trade, challenge and battle missions can be chosen whatever the story progress. Off until you switch it on.

## Unlock Story Missions

`Unlock-Story-Missions/`: every story chapter can be chosen, whatever the story progress. Off until you switch it on.

## Developer Test Missions

`Developer-Test-Missions/`: opens the developers' leftover test missions. They are unfinished, so keep a copy of your save. Off until you switch it on.
