# Milestone 8 roadmap: Animation Studio

Milestone 8 adds visual authoring of spritesheets, frame animations, rigs and keyframe clips to the [DevKit](Architecture.md). It is an authoring milestone. The runtime keeps its formats and playback, apart from the individual grid pivots of Part I.

This page is a summary with the status of each part. The [complete specification](Milestone8-Specification.md) has the detailed requirements and decides where the two differ.

| Part | Scope | Status |
| --- | --- | --- |
| I | Animation Foundations and Spritesheet Editor | Complete ([guide](Spritesheets.md)) |
| II | Traditional Sprite Animation Editor | Complete ([guide](Animations.md)) |
| III | Rig Editor | Complete ([guide](Rigs.md)) |
| IV | Keyframe Animation Editor | Planned |
| V | Integration and Advanced Workflows | Planned |

## Part I — Animation Foundations and Spritesheet Editor

- Shared animation authoring foundations.
- Visual spritesheet editing.
- Multiple texture pages.
- Grid-based and manually defined sprites.
- Sprite rectangles, names and pivots.
- Individual grid sprite pivot overrides.

## Part II — Traditional Sprite Animation Editor

- Reusable timeline infrastructure.
- Visual exposure and frame sequence editing.
- FPS and frame holds.
- Playback, scrubbing and preview ranges.
- Onion skinning.
- Animation event authoring.

Agreed terms and behaviour for Part II:

- A sprite is an image, a source rectangle and a pivot. An exposure is one drawing that is shown for a number of timeline frames, its hold. A timeline frame is the unit of authored time. The JSON array `frames` holds the exposures, and the format stays the same.
- The ordered exposures determine the length of a clip. There is no separate length.
- A change of FPS never moves exposures or events.
- The timeline, playback controls and event lane are shared with Part IV. Exposures and keyframes remain separate models.
- Playback uses the runtime's clock, player and event traversal. Speed, range and looping of the preview never change the resource.
- Onion skins show neighbouring exposures, not neighbouring timeline frames.
- Events keep their timeline frame when exposures change. Rippling is optional. An event that would lose its frame needs an explicit decision.
- The editor reports events in the preview and never runs their scripts or sounds.
- Clip names are protected and renamed like sprite names, in actors, rooms, interfaces, inventory items and cursors.

## Part III — Rig Editor

- Hierarchical node authoring.
- Rest pose editing.
- Artwork assignment and visual transforms.
- Reparenting that preserves local transforms only.
- Integrated hierarchy and draw-order management.
- No separate draw-order view.

Agreed terms and behaviour for Part III:

- The rest pose is what the game draws while no clip plays. The runtime's pose evaluation supplies every place on the canvas.
- Nodes keep their order in the file. Bring Forward and Send Backward change as few draw orders as possible.
- Hiding and locking belong to the open tab. The `visible` value of a node belongs to the game.
- A clip belongs to a rig only through the actors that play it. Shared clips are copied for the edited rig, and clips without an actor need a decision.
- A rename or deletion, with its clips, copies and actors, is one undo step.

## Part IV — Keyframe Animation Editor

- Compatible preview rig selection.
- Property tracks and keyframes.
- Continuous and discrete property editing.
- Runtime interpolation modes.
- Explicit keyframing and optional Auto Key.
- Temporary pose editing.
- Onion skinning and animation events.
- No automatic closing-pose or loop generation.
- Inspection of the pose at the very end of a clip. The shared playhead still stops at the last timeline frame, which is right for exposures only.

## Part V — Integration and Advanced Workflows

- Combined clip previews.
- Cross-resource reference management.
- Complete actor and animation editor integration.
- End-to-end authoring, build, playtest and export verification.
- Final documentation and regression testing.

## Agreed decisions

- Grid sprites have individual pivots without conversion to manual sprites.
- Rig reparenting preserves local transforms only.
- Hierarchy and draw order share one workspace.
- Designers author looping. The editor adds no closing pose.

## Outside Milestone 8

- Automatic atlas generation or packing.
- Automatic image splitting and trimming.
- Automatic sprite detection from transparency.
- Painting tools.
- Mesh deformation, inverse kinematics and node constraints.
- Animation state machines, blending and crossfading.
- Bezier curves.
- External format importers.
- Audio waveform tracks.
- Designer-facing runtime seeking.
- Visual cutscene sequencing.
