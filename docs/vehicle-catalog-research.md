# Total Overdose vehicle and aircraft catalog research

Status: research inventory only. This is not a claim that every listed vehicle is
drivable, present as a separate model, or unused/cut. Visual variants must be
verified against the original archive and, where possible, the original game.

## Evidence classes

Keep these categories separate in all future reports:

1. **Archive-confirmed** — a named model/descriptor is found in the user's
   original NAZ/MAIN files and its payload can be decoded.
2. **In-game confirmed** — a vehicle is visibly present in gameplay or a mission.
3. **Loading-art / promotional reference** — visible in a loading image, title
   screen, manual, trailer or promo image. This proves an image reference, not
   necessarily an in-game asset.
4. **Community catalogue** — listed by a community vehicle database, but not
   independently validated against the archive.
5. **Possible variant / cut content** — a proposed body, weapon mount or
   configuration that still needs direct evidence.

A single vehicle name may have evidence in more than one category. Do not merge
separate body configurations merely because they share a real-world chassis.

## Military vehicles and variants to investigate

The user specifically reports seeing military trucks in loading images with
mounted machine guns but **without a cargo platform**, as well as open-bed
versions without canvas cover or side panels. Treat these as separate visual
targets during archive inspection:

- Military truck, cab/chassis with a mounted gun and no visible cargo bed.
- Military truck with an open weapon platform, no canvas cover and no side
  panels.
- Military truck with an open cargo bed but no weapon mount.
- Military truck with canvas cover and/or side panels.
- Military truck without a cover and without a weapon mount.
- Turret-truck seen in military missions; determine whether its turret is a
  separate attachable model or part of a complete vehicle mesh.

Do not assume these are all separate vehicle models. They may be separate
meshes, optional attachments, texture variants, LODs, or simply different
vehicles photographed from different angles. A loading image alone cannot
resolve this.

## Community catalogue entries to cross-check

The IGCD Total Overdose catalogue lists these entries:

- AM General M-35 — Military Truck (listed twice).
- Chevrolet CUCV M-1009 — 4x4.
- International Harvester Transtar — Harvester Truck.
- Kenworth K-100 E — Morales Truck.
- Kenworth W-924 — Big Truck.
- Ford B-Series — Bus.
- McDonnell Douglas AV-8B Harrier II.

It also lists civilian/special vehicles such as the Chevrolet Advance-Design
3800 Crane Truck, Chevrolet Blazer, Chevrolet C-10, Chevrolet El Camino,
Chevrolet K-10, Clark forklift, Dodge D-300 pickups, Ford 8N tractor, GMC
Vandura variants, Piaggio Ape Burrito Kart, Pontiac Firebird Trans Am
Conquistador and Yamaha DT 200.

The IGCD list is a community identification index, not an authoritative
developer asset manifest. Its duplicate AM General M-35 entries may indicate
multiple appearances or variants; it does not by itself prove distinct
bodywork or weapon configurations.

## Aircraft

- McDonnell Douglas AV-8B Harrier II appears in the community catalogue.
- Its presence in that catalogue does not establish that it is player-flyable,
  that a complete aircraft model is present in the user's archive, or that it
  appears in the final game rather than a scene or image.

Search the archive for aircraft model descriptors, textures, fragments,
animation/camera references and scene placements before assigning a role.

## Loading-screen investigation

MobyGames' screenshot gallery describes the game's loading screens as showing
various game characters. The user reports that some loading images also depict
military trucks with mounted machine guns and configurations unlike the
covered/side-boarded cargo truck.

Required next steps:

1. Obtain or inspect the exact loading images (PC and PS2 galleries may differ).
2. Crop each vehicle and record visible chassis, cab, bed, side panels, canvas,
   turret ring, gun mount, wheels and markings.
3. Compare the images with the community vehicle entries and in-game mission
   footage.
4. Search the user's original archive for likely vehicle model names and
   enumerate all model, fragment and texture descriptors.
5. Compare decoded meshes and material/texture dependencies. Check whether
   weapon mounts and cargo-bed parts are independent meshes.
6. Only label a vehicle "cut" if there is evidence beyond its absence from
   ordinary gameplay (for example, an unused archive asset, prototype footage,
   or a well-supported developer/community finding).

## Sources

- IGCD vehicle catalogue:
  https://www.igcd.net/game.php?id=19842036
- MobyGames screenshot gallery (PC and PlayStation 2):
  https://www.mobygames.com/game/21695/total-overdose-a-gunslingers-tale-in-mexico/screenshots/
- MobyGames loading-screen screenshot description:
  https://www.mobygames.com/game/21695/total-overdose-a-gunslingers-tale-in-mexico/screenshots/ps2/190083/
- Gameplay walkthrough describing military trucks and turret-trucks in
  The General mission:
  https://www.youtube.com/watch?v=OyrJDP9tzko
- Walkthrough for Highway Attack, describing military units and a military
  jeep:
  https://www.gry-online.pl/poradniki/total-overdose-a-gunslingers-tale-in-mexico/14-highway-attack/z4397a

## Project integration plan

Do not change the renderer or vehicle gameplay code based on image references
alone. Once archive inventory is available, add a read-only vehicle asset
catalogue first. Then implement vehicle assembly/configuration only if the
asset structure demonstrates reusable chassis, body, turret or attachment
parts. Keep the stable Ram preview build as a separate regression baseline.


## Universal trailer coupling feature

The requested gameplay feature—coupling a trailer to supported tractor trucks in free gameplay and starting cutscenes with a pre-coupled trailer—is specified in [vehicle towing system](vehicle-towing-system.md). The specification is intentionally separate from the asset catalogue: archive inspection must identify actual trailer meshes and hitch anchors before runtime physics is implemented.
