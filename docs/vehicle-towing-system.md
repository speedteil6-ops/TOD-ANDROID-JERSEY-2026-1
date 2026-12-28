# Universal vehicle towing and trailer coupling

Status: gameplay feature specification. No vehicle physics or towing implementation is claimed by this document yet.

## Goal

Add a reusable towing system so a player can couple a compatible trailer to any supported tractor truck, including vehicles used in story scenes. A trailer must behave as a separate articulated vehicle while attached; it must not be rigidly parented to the tractor or merely rendered behind it.

The same system must support player-driven coupling and uncoupling in free gameplay, pre-coupled tractor/trailer combinations placed by mission scripts, cutscene-controlled combinations with authored transforms and timing, and multiple tractor and trailer models without model-specific hard-coded code.

## Evidence and scope

The original game contains truck-transport missions and trailer-riding scenes. A walkthrough of Mission 6 describes Ram boarding the last truck's trailer, and Mission 5 involves recovering large trucks. Community vehicle catalogues also list the International Harvester Transtar as a tractor/trailer truck. These references justify investigating trailer support, but do not reveal the original physics implementation or prove that every truck has a compatible hitch point.

Sources:
- https://www.gamerstemple.com/games8/001030/001030g127.asp
- https://www.gamerstemple.com/games8/001030/001030g120.asp
- https://igcd.net/vehicle.php?id=17446
- https://www.youtube.com/watch?v=S4T-JEXYskY

## Runtime data model

Keep towing independent from rendering and model decoding.

### Vehicle definition

Each supported vehicle definition should provide a stable vehicle ID and model resource reference, vehicle class and dimensions, local-space rear hitch anchor, optional front hitch anchor for double-trailer configurations, allowed hitch classes and maximum supported trailer mass, and suspension/axle metadata when available.

### Trailer definition

Each trailer definition should provide a stable trailer ID and model resource reference, local-space hitch anchor, axle locations, wheel radius and approximate mass, local collision bounds, allowed tractor/hitch classes, and optional articulation limits and jack-knife protection.

Use a shared HitchClass/compatibility policy rather than checking model names. Default hitch anchors must be explicitly configurable. A bounding-box-derived fallback is only a provisional placement aid; it must never be treated as verified physical metadata.

## Coupling interaction

1. Player reverses a tractor toward a compatible trailer.
2. When hitch anchors are within a small configurable distance and relative speed is low, show a contextual Attach trailer prompt.
3. On confirmation, validate compatibility, anchor distance, orientation and occupancy (neither endpoint may already be connected).
4. Create an articulated hitch constraint and transfer trailer ownership to the active vehicle simulation.
5. Provide an Uncouple trailer action when stationary and safe.

For mission/cutscene placement, scripts may request an explicit pre-coupled pair. The same validation and constraint setup must be used; only the player interaction is bypassed.

## Articulated movement requirements

- Tractor and trailer retain separate world transforms and collision bodies.
- Hitch anchors remain constrained within a configured tolerance.
- Relative yaw is free within a configurable articulation range.
- Pitch/roll limits prevent unrealistic folding or inversion.
- Trailer wheels/axles follow the road and contribute appropriate drag and load; they must not be locked to the tractor's steering angle.
- Reverse motion must be stable and must detect excessive articulation (jack-knifing) without NaNs or unbounded impulses.
- Detaching removes the constraint cleanly and leaves the trailer at its current world transform.
- Reset, vehicle destruction, mission restart, pause/resume and scene changes must not leave stale constraints or references.

Do not fake this with a fixed transform offset. A fixed offset can be used only for a static cutscene prop before the physics implementation exists.

## Cutscene integration

A cutscene can spawn a tractor and trailer as separate entities, initialize a pre-coupled pair through the towing API, animate the tractor through the normal vehicle simulation or a scripted path, optionally override the pair with authored transforms for pre-rendered or tightly choreographed sequences, and release script control and hand both entities to gameplay at scene end.

The scene system must not directly manipulate raw renderer objects as a substitute for vehicle state.

## Android performance and lifecycle

- Keep CPU-side vehicle definitions separate from GLES resources.
- Physics update must run at a fixed timestep independent of rendering FPS.
- Interpolate transforms for rendering.
- Avoid allocating memory in the per-frame constraint update.
- Ensure all constraints are destroyed before their vehicle entities.
- Keep GLES object creation/destruction on the render thread.

## Test plan before enabling gameplay

Host-side tests:
- compatibility accepts supported tractor/trailer pairs and rejects invalid classes;
- attach succeeds only within configured distance and speed thresholds;
- double attachment and duplicate endpoint use are rejected;
- anchor constraint remains bounded over simulated turns;
- yaw/pitch/roll limits are respected;
- reverse movement and jack-knife handling remain finite;
- detach preserves the trailer world transform;
- destroying either entity clears the constraint;
- mission restart and repeated attach/detach do not leak constraints.

Device acceptance:
- couple/uncouple repeatedly on the Galaxy A53;
- drive forward, reverse, turn sharply and traverse slopes;
- pause/resume and rotate the Android surface while coupled;
- verify no crash, unbounded memory growth or GLES errors;
- verify a mission/cutscene can begin with a pre-coupled pair and transition cleanly into player control.

## Implementation order

1. Inventory original truck, trailer, hitch, wheel and attachment assets from the user's archive. Do not invent model names or assume every trailer is a separate model.
2. Introduce vehicle/trailer metadata and a pure host-testable coupling model.
3. Integrate with a real vehicle movement/physics subsystem.
4. Add player interaction and HUD prompt.
5. Add mission/cutscene spawn and pre-coupling hooks.
6. Validate all behavior on the target Android device.

## Current repository limitation

The current Android branch has a model preview renderer and resource readers, but no complete drivable vehicle simulation, collision world, suspension model, or physics constraint solver. Therefore steps 1-2 can be prepared independently; steps 3-6 must wait for the vehicle simulation foundation. Do not add a fake working coupling button to the current Ram model-preview screen.
