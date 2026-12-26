# Build Mode

![Banner (an illustration, not a screenshot): a boat, half built and half still a green outline, being painted with a spray can](marketing/build_mode_banner.png)

Build a new vehicle in the world, part by part, without a workbench. Single player, or together in a multiplayer
game (see Co-op). Game build 0x6b21ad68 (v1.15.33) only.

An SWML mod (Stormworks Mod Loader) for Stormworks.

## Install

Download `build_mode-<version>.zip` from the [releases](https://github.com/davidnendza/build-mode/releases). In the SWML
window click **Add Mods...** and pick the zip, then start the game through SWML. In a world, press **Insert**.

In co-op everyone who wants to build needs the same version. For a dedicated server see Co-op.

## How it works

- **Insert**: build mode on. A green ghost shows where the selected part would go: in front of you where you aim
  (at most 4 m, resting on the ground if you aim at or near it) for the first part, then against the face of your
  build you look at. Red means a cell is taken.
- In build mode: **left click** places, **right click** removes the part you look at, **mouse wheel / 1-9** pick a part
  from the hotbar along the bottom of the screen (part icons, the selected part's name above it), and the workbench keys below; **Esc** leaves build mode. While you build, those buttons and keys go to Build Mode only, so your held
  tool doesn't fire, the wheel doesn't change your inventory and Esc doesn't pause. You still walk and look around as
  normal. Insert also places while build mode is on (also with the parts panel open).
- **The workbench's keys**, in build mode:
  - **Middle click** (Ctrl + left click in the workbench; here Ctrl only crouches) on a part of your build takes another of that part in hand (on its hotbar slot if it has one).
    As in the workbench it comes unturned; the setting `pick_rotation=1` keeps the turn and flip of the one you clicked.
    Its paint and settings aren't copied. Microcontrollers come from the parts panel only.
    The setting `ctrl_pick=1` brings Ctrl + left click back.
  - **J / K / L** turn the next part a quarter turn (about the build's right, up and forward axes, the same way round as
    the workbench), **U / I / O** flip it along its own x / y / z.
  - **X**: eraser. The left button then removes, like the right button; X again, or choosing a part, goes back to placing.
  - **Ctrl+Z** undoes (like Delete), **Ctrl+Y** or **Ctrl+Shift+Z** does it again.
- **/** (the ? key, in build mode): a card with all keys, with the ones you set yourself. It opens by itself the first time you
  enter build mode (`show_keys=1` brings that back). The same key, a click or Esc closes it. The line under the hotbar only
  names the keys you need at that moment. The setting `help` picks another key. After you join a world, a line at the top says
  which key starts building (`join_message=0` turns it off).
- **Tab** (in build mode): opens the parts panel, laid out like the workbench inventory: all 702 parts the game's
  inventory offers, in its 16 drawers and order, with the game's own part pictures. The mouse comes free (the camera
  stays still). The list on the left jumps to a drawer, the wheel scrolls, the box at the top right searches (click it
  and type; every word must be in the part's name; Enter or Esc stops typing, its x clears it; while typing, keys
  go only to the box), the right side shows the part under the
  mouse (name, drawer, mass, DLC). Click a part to take it in hand (the panel closes, the next left click places it;
  the wheel or 1-9 go back to the hotbar). Drag a part onto a hotbar slot to keep it on that key, or point at a part
  and press 1-9. Click a hotbar slot to select it, drag one slot onto another to swap them. Tab or Esc closes the panel.
  The buttons at the top do the same as the tool keys shown on them: spray can, wiring, move, mirror, save / load, all keys.
  Each hotbar change is saved to the mod settings at once. In classic, parts you haven't researched are hidden and
  can't be placed, as in the workbench.
- **Microcontrollers**: a drawer at the end of the parts panel holds the ones you saved in the workbench
  (`%APPDATA%\Stormworks\data\microprocessors`; the list is read again each time the panel opens). Click one to take it in
  hand, then place, turn, flip and mirror it like any part. The outline shows its real size and a box in the wire
  colour on each input (large) and output (small). Wire it with **G**. In co-op it is sent to the host first, a
  moment after you take it in hand. Like in the game itself, everyone who sees the vehicle gets the microcontroller with it, scripts included.
  **Workshop Microcontrollers**, below them, are the ones you subscribe to in the Steam workshop.
  Not here: changing what is inside one, keeping one on a hotbar key, taking one off a build, and painting one. One the
  game couldn't use is grey, with the reason beside it.
- **The card at the right** of the panel shows what the workbench shows: price, tags, description, mass, inputs and
  outputs. If it is longer than the panel, the wheel over it scrolls.
- **Hold and drag** (like the workbench): for blocks, wedges and other parts the workbench can drag, hold the left
  button on your build, look to where the row or area should end and let go. The size shows under the crosshair and
  every piece is outlined first (green fits, red has no room). Wedges make a full slope. Looking past the build drags
  in the air; **Shift** switches to the other direction. Hold and drag the **right** button to remove a rectangle.
  Esc or the other button cancels. At most 64 cells long and 1024 pieces. These parts are placed when you let go.
- **N**: mirror. Each press goes to the next plane: left/right (red), up/down (green), front/back (blue), off.
  Placing, dragging and removing are then mirrored across it. **B** moves the plane through the block you look at.
  The paint and settings of a part you mirror aren't copied to the other one.
- **P**: spray can. Hold the **left button** and move over your build to paint; one stroke is one undo step.
  - The can is in your character's hand. Only you see it: other players see the item you have selected, and your items
    aren't touched. While you swim, climb or have a rope, hose or cable out it is a picture on the screen instead.
    `can_in_hand=0` in the settings always uses the picture; `can_hold` moves the hand (right, up, forward in metres).
  - The spray is soft: paint builds up while you hold the button (about a second for full colour), fades out to the edge
    and mixes with what is there, so blue over yellow turns green. A quick pass leaves a thin coat. The game keeps one
    colour per block face, so a fade goes in steps of one face (25 cm).
  - **J** switches between soft and solid (full colour at once, sharp edges). It is remembered (`soft_spray`).
  - **Right click** or **middle click** takes the colour you look at. **1-9** or the **wheel** pick a colour.
  - **X** changes the width: one face, 3 wide, 5 wide, whole block. With the mirror on, the other side is painted too.
  - **Tab** opens the colours: 48 fixed ones and the ones you saved in the game's workbench. Click one to put it on the
    lit key, point at one and press 1-9 for another key, or click the box and type it (six digits, RRGGBB).
  - Parts with a shape of their own (seats, engines) have few or no flat faces: there the part's main colour changes.
  - Known issue: on parts with a shape of their own (rudders, propellers, seats) fresh paint first shows as a coloured
    outline. The model itself takes the colour when the copies are renewed (see the next point).
  - Fresh paint shows at once, in the game's own light and shadow. If it looks wrong with a graphics mod, `lit_paint=0`
    draws it flat instead. The parts themselves take it when you put the can away or press Esc,
    else about 3 to 15 seconds after you stop (at the latest a minute after the first stroke). Painting costs no money. Parts Build Mode doesn't know can't be painted.
- **G**: wiring, for the logic connections you make in the workbench's logic view. Every node near you shows as a dot in the
  game's colours (red on/off, green number, yellow electric, purple composite, teal video, olive audio, tan ropes): a filled dot is
  an output, a ring is an input.
  - **Left click** a node, then the node to wire it to (or hold, look there and let go). Only nodes that fit stay visible.
    The same two again removes the wire. An input holds one wire: a new one takes the old one's place, and the box under
    the crosshair says so before you click. An output or an electric node holds as many as you like.
  - **Ropes** work the same way: rope anchors, hoses, electric cables, winches, pulleys, nets, sails, ammo belts and
    ducts. Only nodes the workbench would join stay visible. Most hold one rope; rope anchors, net and sail anchors hold
    several. Four net (or sail) anchors joined in a ring make a net (or sail). A rope starts taut, and is new each time
    the build is respawned.
  - **Shift** keeps the first node picked, to wire it to several. **Right click** or **Esc** lets go of it.
  - The **wheel** goes through nodes that sit in one spot. **X** shows one type at a time.
  - **G** again, a number key or **Tab** goes back to placing. Undo and redo work as for parts. Wires are free.
  - Wires show at once. The vehicle itself gets them when you put the tool away or press Esc, else a few seconds after
    you stop (at the latest a minute after the first).
- **H**: moves the whole build, for example to lift a vehicle that lies on the ground and put blocks under it. Three
  arrows show: green is straight up and down, red and blue go level along the build.
  - **Hold the left button** on an arrow and drag. An outline shows where the build would go, in whole blocks (25 cm); let
    go and it moves there. **Right click** or **Esc** while you hold it: it stays.
  - At most **4 blocks each way** from where the build was when you opened it. After End and Insert it counts from there.
  - It doesn't go into the ground, another vehicle or a person: a message says what is in the way.
  - **Right click** brings the arrows to where you look. **H** again, a number key or **Tab** goes back to placing.
    Undo and redo work as for parts. It only moves, it doesn't turn.
  - Taking out a part takes its wires too; undo brings both back.
  - Power shafts and fluid pipes connect by touching, so they have no dots. Microcontrollers and parts from mods can be wired too.
  - Two parts that aren't joined (one body can't reach the other) shouldn't be wired: the game ignores such a wire.
- **Parts from component mods** are in the parts panel, in the drawer their maker chose, when the mod is on in this world.
  Search for `mods` to see all of them, or for a mod's name. They cost, lock, paint, wire, mirror and undo like other parts.
  - In co-op the **host's** mods count (or the dedicated server's). The other players don't need to have them for building:
    the shapes come from the host. A mod only you have isn't offered on someone else's world.
  - A part on a hotbar key stays there when you go to a world without its mod: the key shows "mod" until it's back.
  - Some monitors have a hidden block a few cells away that takes up room in the game. Build Mode says so when it's in the way.
  - Some parts have no picture from the game, or only a dot: those show their size or first letters.
  - Not offered: parts their maker retired, and parts from mods with a moving half (they load, but as unknown parts).
  - A dedicated server needs the mods in its `server_config.xml`, one line each, and `component_mods` on:
    `<mods><path path="<your Steam folder>/steamapps/workshop/content/573090/<number of the mod>"/></mods>`
  - The setting `mod_parts=0` turns it off.
- **T**: part settings, what the workbench shows in its Properties panel: tyre grip, engine power, seat labels and
  modes, battery charge, gear ratios, instrument types and so on. Look at a part and press T.
  - **Click** a switch or the arrows of a menu, **drag** a slider, or click a number or a text to type it. Enter, Tab or a
    click elsewhere keeps what you typed, Esc leaves it as it was. The **wheel** scrolls.
  - The part gets it when you close the window (**T** or **Esc**), else a few seconds after you stop. Undo and redo work
    as for parts. Settings are free, and other players on the build can change them too.
  - Not here: what is inside a microcontroller, an instrument panel's colours, and the coal hopper's crabs switch.
    Those are still for the workbench. A part from a mod shows the settings the workbench has for it.
- **Y**: save or load a vehicle. The files are the game's own (`%APPDATA%\Stormworks\data\vehicles`), so the
  workbench's load window shows what you save here, and you can load here what you saved there.
  - **With a build open it saves.** Type a name (letters, digits, spaces and _) or click one in the list, then Enter.
    When the name is taken it asks first; the replaced file goes to `data\backup` in the mod's own folder
    (`%LOCALAPPDATA%\swml\mods\build_mode`; the last five of each name, 300 MB in all; copy them out before you remove the mod). A new file has no picture until you save it once at a workbench.
  - **Without a build it loads.** Type to search, click a vehicle, and its outline stands where you aim: J/K/L turn it, the
    wheel raises or lowers it, left click places it, right click or Esc puts it away. Red: something is in the way.
    Amber: a wall or a slope goes through it. It becomes a build you can edit; End releases it.
  - **My vehicles / Workshop**: the second list holds the vehicles you subscribe to in the Steam workshop, with their
    pictures. The search looks for the maker's name there, too. One you load becomes your own build, so you can save it
    under a name of its own. The other players don't need to subscribe to it. One that can't be loaded says why when you
    click it, and is grey from then on. A title takes a moment to come from Steam; until then the item's number is shown.
  - Where building costs money it costs its full price, and every part must be unlocked.
  - Vehicles with parts from component mods load and save too. When the world has the mod, its parts are parts like any
    other. When it hasn't, the vehicle still loads if the file carries its mod parts and "Component mods" is on in the
    world, but those parts stay as they are: they can't be painted, wired or copied, and only one cell of each is known.
  - Not for vehicles over 50,000 parts, or files that aren't written as the game does.
- **Delete**: takes back the last thing you did: a part, a whole drag, a spray stroke, a wire, a setting, or a removal (taking back the only part ends
  the build).
- **End**: turns the build into a normal vehicle (it drops from 2 cm up), ends the build and leaves build mode.
  Released builds show on the map like workbench vehicles.
- **Keyboard without Insert, Delete and End (60%):** set `place`, `undo` and `release` under `[keys]` in the mod's settings to
  three different keys you have, and restart the game. On a US keyboard `lbracket`, `rbracket` and `apostrophe` (the [ ] and '
  keys) are free. On other keyboards those names are other keys: take letters or F keys you don't use in the game (outside
  build mode it gets them too), but not J K L U I O X. Everyone sets their own; hints and messages then name your keys. This
  text uses the default names.
- **Delete on a vehicle** (outside build mode, looking at a placed vehicle): press Delete again within 3 s to remove it.
  The game doesn't record who spawned a vehicle, and the map's Cleanup button only exists for vehicles that came from a
  workbench, so this is how a fresh build goes away without "clean up all vehicles". There is no undo. It removes the
  whole vehicle (all its parts) and runs the same checks as editing one: not mission vehicles, vehicles the game marks
  as not editable, or vehicles with someone in a seat. In single player, or for the host, it works on any player
  vehicle, not just builds.
  - **When it is refused** (someone is sitting in it, it isn't fully loaded, it is a mission's), the message says why. Then
    **hold Delete for 2 s** on the same vehicle to remove it anyway: everyone aboard is let out where they are, vehicles
    joined to it come loose, and nothing is paid back. For the host, admins and the vehicle's owner (mission vehicles and
    ones marked as not editable: only the host and admins). Not for a build in progress.
- **Insert on a vehicle** (outside build mode, looking at a placed vehicle within reach): press Insert again within 3 s
  to edit it. The vehicle is replaced by a build of the same design at the same spot, and you are in build mode on it:
  add and remove parts as usual, End releases it (a vehicle that was static goes back static). It comes back **as
  built**: damage repaired, fuel, battery charge and stored items back to their spawn values. Every part keeps its own
  settings, paint, names and wiring; parts Build Mode doesn't know (from a mod this world doesn't have) stay as they were,
  but only their anchor cell counts as taken, so don't build into them; wires into a part you remove go with it. A vehicle that came from a workbench keeps that workbench on release, so the map's "take to workbench" popup
  (Return, Cleanup) works on it as before. Not yet tested: whether the "Return to Workbench" prompt you get while near the
  workbench comes back too. Not for mission vehicles, vehicles
  the game marks as not editable, or vehicles with someone in a seat or something attached. A vehicle that can't be
  edited doesn't ask: Insert just turns build mode on. A quick double tap doesn't count as the second press. To start a
  new build while standing on a vehicle, look away from it (at the sky or the ground) when you press Insert. If you
  save with a build still open, it stays in the save as a static copy; Insert on it later edits it again and End
  releases it as a normal vehicle (the mod remembers such copies in `data/copies.txt` in its own folder). Insert on a build
  someone else is working on joins it (see Co-op).

**Other vehicles:** a part can't go inside another vehicle: the ghost turns red and the cells inside are boxed red
(resting flush against it is fine; the room a seat or propeller keeps clear doesn't count). End won't release a build
that is partly inside another vehicle (it would clip into it and both would break): those cells are outlined red for
a few seconds; press End again within 3 s to release it anyway. The check reads the other vehicle's real collision
boxes, so a ship's empty deck space isn't "inside".

The build hangs in the air while you work on it (a static vehicle). You work on one build at a time: End releases it
before you can edit another vehicle. Each change is spawned from a fresh vehicle file
in your vehicles folder (bm_*.xml, deleted again right after the spawn). Keys, distances and the hotbar are in the mod
settings.

**Money** (classic and career; creative saves are not affected): placing a part costs its price and taking it out pays
it back, at once, from the balance all players share. The balance shows in a box like the workbench's, right of the
hotbar, with the price of the next click under it (red when you can't afford it), and a part's price shows in the parts panel. What the balance doesn't cover can't be placed; a drag is placed
whole or not at all. Undo pays back or charges again.
- End costs nothing for the parts. The game buys the ammo of the released vehicle, as at a workbench. Returning the
  vehicle to a workbench later pays its full price, as for any vehicle.
- Insert on a placed vehicle sells it and buys it again as designed: unused ammo is paid back (End buys it again), and
  parts it had lost cost their price. With a workbench link its fuel goes back to that base's stock, and End takes a
  full load from there. A vehicle without a workbench link gets its fuel for free on End.
- Delete on a placed vehicle pays what returning it to a workbench would.
- The game's own clean-up pays nothing. A build cleaned up while you work on it isn't lost: it comes back with your
  next change.
- A save made in the moment between a click and the part showing up can miss that part (or still have a removed one),
  with the money already changed. Paint the parts haven't taken yet is missing from a save too: put the can away and
  wait a moment before you save.

**Parts:** every part the workbench inventory offers (702 on v1.15.33: the game's rule leaves out retired parts, the
second halves of two-part parts and the microcontroller, which has a drawer of its own). The `hotbar` setting takes definition names (the file names
in rom/data/definitions, e.g. 01_block, 02_wedge, fluid_tank_large). Default hotbar: block, wedge, wedge 1x2, wedge
1x4, pyramid, inverse pyramid, pyramid 1x2, inverse pyramid 1x2, window 1x1. The table is made by
`tools/bake_parts.py` from the game's definitions. Each part is written with the settings saved parts of its type
carry when nearly all of them agree (so tanks take fluid, levers have their range); otherwise the game's default. Pivots, turret rings, hinges and linear
tracks come as their two halves, the second as its own body, the way the workbench saves them; that half is not
static, so it can swing on a static build. Parts you place against the moving half go on its body and move with it. A part you place starts with the settings the workbench gives a new one; T changes them.

The ghost shows the part's outline from its model (for detailed parts, its longest and sharpest edges); it is drawn
on top of everything. With `debug_markers=1`, white
outlines also show where the mod thinks your parts are (they should sit exactly on the real blocks) and a yellow box
marks your character position. They are off by default: x-ray outlines over a solid build make it look like faces are
missing.

The first part finds the ground with the game's own world ray (the same one the crosshair uses). If that code ever
doesn't match, the mod falls back to a flat ground 1.42 m below your eyes.

**Attach rule:** the ghost is green where the new part's faces connect to your build (the same test the workbench uses
to merge two bodies: both faces carry a surface and neither is a slope), amber where it only touches (against a
wedge's slope or a side with no surface) and red where a cell is taken. `attach_rule` = warn (amber still places, with
a note; default), strict (amber is refused) or off. The game itself keeps parts that only touch, so this is a
building aid.

**What a change costs:** parts you add appear in a small copy of their own beside the build, about a tenth of a second
after you stop clicking. Only those parts are spawned and sent to other players. The first time you take
a part out of a big build (500+ plain parts), it is split into up to about 13 copies, and from then on only the copy
that part was in is respawned. Parts that move, are wired up, or sit on or next to a moving half stay together in one
copy, and changing one of those respawns that one. A hull with closed rooms near the sea stays whole, because it would
show water inside (`split_hulls`). Near the sea, an open boat also goes back to one copy when you take out one of its parts after adding new ones, because those may have closed it. End always makes one vehicle. A smaller build, or a whole hull, is respawned
completely when you remove a part that is already in it, or add a part with a moving half or a connector, or
one that sits on a moving half. That waits
`respawn_delay_ms` (300) after your last change; while others are connected, `respawn_ms_per_part` (1) more per part, at
most `respawn_delay_max_ms` (4000). The old copy stays until the new one has loaded for you and every other player, so
it shouldn't flicker. Parts not in the world yet show a light blue outline, parts removed but still in the world a pink
one.

**Co-op:** in a multiplayer game, everyone who runs Build Mode builds in the same world, on their own builds or on the
same one (Insert on someone's build joins it; then both of you add, remove and release parts of it).
- Needs SWML with **Network Fixes** on the host and on every player who builds, with Network Fixes' `redundancy` on
  (its default), and the same Build Mode version everywhere. Players without Build Mode see the builds as normal
  vehicles.
- The host runs the builds: each change is a request to the host, which checks it, changes the build and sends the
  change to everyone. On a slow connection a click takes a moment to show. One request is on its way at a time; a
  click made meanwhile (at most one per button) is sent after the answer.
- Who may build is the host's `[coop] build` setting: `spawners` (default: whoever may spawn vehicles at a workbench,
  that is the server's vehicle spawning setting plus auth or admin), `everyone`, `admins` or `off`. The host's own
  player always may. Players must stand near what they change (25 m or the reach setting, plus the build's size).
- Who may save a vehicle as a file is the host's `[coop] save` setting: `owner` (default), `everyone` (whoever may build),
  `admins` or `off`. With `owner` only whoever spawned the vehicle at a workbench, or started or loaded it in build mode,
  can save it, and that goes for admins and the host's own player too; opening someone else's vehicle and releasing it
  doesn't make it yours. The host doesn't remember owners over a restart: vehicles that were in the world already can then
  be saved by the host's own player only, and on a dedicated server by nobody. This stops the save key. It can't stop someone with a changed
  mod: the game itself sends every vehicle to every player near it.
- Files stay on each player's own computer: a load sends the vehicle to the host, a save gets it from there. A big one
  takes a few seconds.
- In classic the host's unlocked parts count for everyone (a player's parts panel shows the host's).
- While others are connected a whole build respawns at most once a second (`[coop] respawn_min_ms`).
- If a player lags or reconnects, they catch up with the changes they missed (or get each build again).
- **Dedicated server** (new, little tested): put the same Build Mode version in the server's `swml/mods` folder (and
  Network Fixes, as above). The server then hosts the builds. Its settings are in its own
  `swml/config/build_mode.ini`; `[coop] build` there decides who may build. With `spawners` a player needs admin or
  auth on the server, and vehicle spawning must be on in its save. If you build alone on a server it still respawns
  like co-op: at most once a second, later for big builds.
  - Made for server build 0x6b21adec; on any other it stays off.
  - Its log is `Stormworks/swml/logs/server/mods/build_mode.log`. Its list of open builds is
    `data/copies_<number>.txt` in the mod's folder (`Stormworks/swml/runtime/mods/build_mode`).
  - If the server stops while a build is open, the build comes back hanging in the air: Insert on it, then End lets it
    fall.
- Once you joined someone's build you stay on it until someone presses End on it (that releases it for everyone) or
  you leave the game for more than 10 s.
- When something goes wrong, build_mode.log (in %LOCALAPPDATA%/swml/logs/mods) says what. Lines starting with `net:` are
  the co-op messages.

Part pictures are the ones the game renders for its own
inventory; if they can't be read, the panel shows each part's initials instead.

## Build it yourself

Set `SWML_SDK_DIR` to the `sdk` folder of [SWML](https://github.com/kiVts/swml) and run `build.bat` (Visual Studio 2022 build
tools, Python with cmake and ninja). `tools/package.py` makes the zip.

## License

MIT, see [LICENSE](LICENSE).
