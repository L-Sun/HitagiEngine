# Motion playback and action boundaries

`asset.base` provides immutable `MotionDefinition` resources and per-actor
`MotionPlayer` state. The optional `asset.plugins` Motion plugin publishes a
player's pose into `AnimationPose`. Neither layer knows about attacks, damage,
AI, input, cameras or physics.

## Ownership and layers

| Layer | Responsibility |
| --- | --- |
| Engine / asset.base | Named clip states, permitted transitions, interruption-safe pose blending, root deltas, timed marker occurrences, pure preview sampling |
| Engine / asset.plugins | Optional ECS pose publication; Rig plugin can solve constraints after publication |
| Editor framework | `SliceAnimationClip`, `CookEditorMotion`, HTGC validation and serialization |
| Game | Shared simulation clock, conditional action selection, movement/collision, marker meaning, sockets, hit resolution and presentation |
| Game tools | Author clips and markers, inspect/rebuild assets, run remote input and native capture |

A definition owns shared clips, named states and transition edges. Empty edge
sources match any current state; an exact source takes precedence. A state's
`next` is an authored completion edge; its `blend` is the completion fade duration.
Looping states cannot have a completion edge. Requested transitions return false
when no edge exists. Re-requesting the current state leaves playback unchanged;
`restart=true` requires an authored edge and starts a new playback generation.

## Clock and events

The host calls `Advance(maximum_seconds)`, consumes `elapsed`, root movement and
markers, then advances the remaining time. Advancement stops at the next marker
or clip boundary. Entry/cancellation events can consume zero seconds. Hosts must
process zero-length boundaries, rather than discarding them as stalled time.
`TimeToBoundary()` lets a multi-actor simulation advance all actors to the same
boundary before resolving an impact. The game defines simultaneous-hit ordering.

Point markers produce Point occurrences. Duration markers produce Begin and End;
an interrupted active interval produces Cancel. Each occurrence carries state,
name, playback generation, loop cycle and marker index; repeated semantic names
remain distinguishable. The outgoing clip contributes its pose during a fade,
but only the current state produces events. Pause preserves time, blend and pending
markers; `Advance` then consumes the requested host time with no movement/events.
Reset clears pending events and restarts the initial state with a new generation.

A normal transition advances both source and destination clip samples during its
smoothstep crossfade. Interrupting a crossfade snapshots its current composite
pose so the next transition starts continuously. This guarantees pose continuity,
not velocity continuity; authored entry/exit poses and timings still matter.

`RequestFromPose` starts a transition from a host-evaluated pose, including rig
constraints. This frozen source is useful when leaving grounded locomotion or
rebounding from contact: the outgoing strike does not keep advancing through
the other actor during the blend. The host still owns the action and contact rules.

## Root movement and pose ownership

Root extraction is opt-in per state via a logical track target. It must identify
a layout root with rigid transforms (no animated scale). The designated root is
restored to its layout rest pose in the sampled skeleton; its displacement is
returned separately and applied exactly once by the host controller. Looping root
movement accumulates continuously. Incoming-state root movement owns the path
during a transition: root deltas are not crossfaded. Author compatible locomotion
entries and exits; controller steering, collision and motion warping are host
policies, not hidden changes to the clip path.

`SampleMotionPose` and `SampleMotionRoot` seek without a player, World, cursor or
event side effects. They support fixed future ghosts and editor previews without
advancing live characters or applying damage.

A player uses one validated `JointLayout`. All clip targets must exist in that
layout. An ECS `AnimationPose` output must share the same layout object, not merely
have the same joint count. Remove legacy `AnimationTarget` writers on bones before
binding a pose producer. Run the optional stages in this order:

```text
host advances players and consumes events/root movement
sample_motion_poses
solve_rigs (if installed; host explicitly orders this after sampling)
apply_animation_poses
local/world transforms
skinning and render extraction
```

The host can also keep players outside ECS and publish sampled poses itself when
a simulation needs an explicit shared combat clock or predictive rollouts.
Drawing reads immutable skin snapshots; it never advances playback. See
[rig composition](rig.md).

## Authoring and cooking

`SliceAnimationClip` creates a named clip from an authored time range, retaining
sparse channels and interpolation while sampling exact boundary keys.
`CookEditorMotion` writes an HTGC v9 Motion artifact. Shared clips are stored once;
state references, transitions and markers are validated on construction and load.
Scene cooking rejects runtime MotionPlayer/AnimationPose/RigInstance components
rather than silently dropping their behavior. Rebuild all cooked files after the
format version changes; there is no legacy-reader fallback.

This API is a named-state action player. It does not implement a general animation
graph editor, arbitrary blend trees, runtime retargeting, additive layers or an
asset-independent character locomotion controller.

Tests cover boundaries, loops, repeated marker identities, interrupted intervals,
source-progressing crossfades, root accumulation, pause, pure seeking, ECS pose
publication, binary corruption and slicing.
