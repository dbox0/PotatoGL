# Animation

A skinned model plays animation through an `Animator` on the same object as its
`SkinnedMeshRenderer`. The Animator either plays one clip, or runs an **Animator
Controller**: a state machine asset like Unity's.

| | Single clip | Controller |
| --- | --- | --- |
| Set | `Animator::clip` | `Animator::controller` (an `.animgraph`) |
| Use for | Props, looping background motion | Characters: idle / walk / run / jump ... |
| Scripts | `playing`, `speed`, `time` | Parameters, `play()`, `crossFade()`, state queries |

## Animator Controllers

An `.animgraph` file holds:

- **Parameters**: `Float`, `Int`, `Bool` and `Trigger` (a bool that resets when a
  transition uses it). Scripts set them, transitions read them.
- **Layers**: each one is a state machine. The base layer animates the whole body. Layers
  below it in the list play over it:
  - **Override** replaces the joints in its mask, by the layer's weight.
  - **Additive** adds how its clips differ from their first frame.
  - A layer in a state with no clip shows nothing. An upper body layer can wait in an
    `Empty` state, then blend into a wave and back out.
- **States**: each plays one clip or a **blend tree**:
  - **1D**: children sit on a line by threshold. The two around the parameter's value blend.
    Typical use is Idle 0, Walk 1.5, Run 4.5 on `Speed`.
  - **2D Directional**: children are directions and speeds, such as strafing locomotion.
  - **2D Freeform**: children can be anywhere in the plane.
  - Children play in step (normalized time), so feet stay in phase while blending.
- **Transitions** run from a state, or from *Any State*, to another state:
  - **Conditions**: every one must hold.
  - **Exit time**: the normalized time of the state being left. Below 1 on a looping state,
    it counts in every loop.
  - **Duration**: the cross-fade, in seconds.
  - **Offset**: where the next state starts.
  - **Interruption**: which transitions may cut this one short.

  Transitions are checked in order. Any State transitions come first.

Example: `assets/Characters/RobotExpressive.animgraph`. It has these states:

- A Locomotion blend tree on `Speed`.
- `Jump` on a trigger.
- `Dance` on a bool.
- A masked `Upper Body` layer that plays `Wave` over whatever the legs do.

`CharacterAnimation` (`samples/Sandbox/src/scripts`) drives it with the arrow keys:

| Key | Does |
| --- | --- |
| Arrow keys | Walk |
| Shift + arrows | Run |
| Space | Jump |
| E | Wave |
| Q | Toggle dancing |

### Editing: the Animator window

Open the window in any of these ways:

- Double-click an `.animgraph` in the Project view.
- Use *Open Animator* on an Animator component.
- Use *Window > Animator*.

Make a new controller with *Create > Animator Controller*. Set its **Model** in the toolbar:
the clip lists and joint masks come from that model.

- **Graph**:
  - Right-click the background to create states (empty, from a clip, blend tree).
  - Right-click a state for *Make Transition*, *Set as Layer Default*, *Duplicate* and *Delete*.
  - Drop `.anim` files onto the graph to make states.
  - Drag states to move them. Middle-drag or Alt+drag pans. The wheel zooms.
  - **F** frames everything. **Del** deletes the selection.
- **Left side**: parameters (add, rename, delete) and layers (weight, blending, mask).
  - In the mask editor, *Upper Body* picks everything above the hips on humanoid rigs.
  - Right-click a joint to check or uncheck its whole subtree.
- **Right side**: the selected state or transition. Blend trees show their children and
  where the parameters put them now.
- **Undo**: Ctrl+Z and Ctrl+Y work in the window's own history.

Edits apply at once. Animators using the controller follow live, in Play mode too. The
file is written when you let go of the edit.

**Live view**: the window follows the selected object if it plays this controller, or else
the first one that does. It shows that Animator's current states (blue outline, progress
bar) and transitions. The parameter fields then edit the Animator's own values, so you can
drive it by hand while the game runs.

### Previewing in the Animation Viewer

The Animation Viewer's *Clips* panel lists the **Controllers** made for the model's
skeleton:

- Pick one to play it on the viewer's actor instead of a single clip. *New* makes one next
  to the model.
- The Animator window docks into the viewer and works the same way: change parameters and
  watch the character respond.
- In the toolbar of the Animator window, *Preview in Viewer* opens the viewer with the
  controller.
- On a state, *Open in Animation Viewer* jumps to its clip.

## Clip events

Events are markers on an `.anim` clip's timeline, edited in the Animation Viewer:

- Add one with *Add at Playhead*, or right-click the timeline and pick *Add Event Here*.
- Drag a flag to move it.
- Click a flag to rename it or set its value.
- **Del** deletes the selected flag.

Clips embedded in models are read-only. *Duplicate* one into an `.anim` to add events.

In Play mode, a playing clip that passes an event queues an `AnimationEvent` on the
scene's EventBus:

```cpp
struct AnimationEvent { entt::entity entity; std::uint32_t name; float value; };

void Robot::onStart(ScriptContext& ctx) { ctx.on<AnimationEvent, &Robot::onAnimationEvent>(); }

void Robot::onAnimationEvent(ScriptContext& ctx, const AnimationEvent& e)
{
    if (e.entity == ctx.self && e.name == NamedEvent::hash("Footstep"))
        playFootstep(e.value);
}
```

During a transition, both states send their events. A blend tree sends only those of the
child that counts most, so a footstep doesn't arrive once per child.

## Scripting

```cpp
Animator& anim = ctx.get<Animator>();
anim.setFloat("Speed", speed);         // setInt, setBool
anim.setTrigger("Jump");               // resetTrigger
anim.play("Idle");                     // jump to a state now (layer, normalized time optional)
anim.crossFade("Attack", 0.15f);       // blend to it over 0.15 s
if (anim.isInState("Attack") && anim.normalizedTime() > 0.5f) { ... }
anim.isInTransition();
anim.currentState();                   // name, "" before the controller loads
anim.setLayerWeight(1, 0.5f);
anim.speed = 1.2f;                     // whole Animator
```

Names are hashed on each call, which costs a few nanoseconds. A script may set parameters
before the controller has loaded, in `onStart` for example. They are kept and applied once
it has.

Frame order is Unity's:

1. `onUpdate`.
2. Animation.
3. `onLateUpdate`, which sees this frame's poses and states.

Changes made in `onUpdate` show in the same frame.

## Root motion

`Animator::rootMotion` takes one of these values:

| Value | Does |
| --- | --- |
| Off | Clips move the character however they were authored. |
| Apply | The root joint's horizontal movement is taken out of the pose, and the Transform moves by it, in Play mode only. |
| Manual | The movement is taken out of the pose the same way. The Transform doesn't move: `deltaPosition` gives the step in the Transform's parent space, for a script to apply. |

The root joint is the humanoid hips, or else the shallowest joint the clips move. Name
another one with the controller file's `rootMotionJoint`. Only translation is extracted;
rotation stays in the pose. Use root motion with clips that move forward; in-place clips
(like the robot's) need a script to move the character.

## IK goals

On humanoid rigs (the same detection as the Poser's IK), scripts can pin hands and feet
after the animation, with two-bone IK:

```cpp
anim.setIkGoal(IkGoal::LeftFoot, groundPoint, 1.0f);  // world space, weight 0..1
anim.setIkHint(IkGoal::LeftFoot, kneeTarget, 1.0f);   // optional: where the knee points
```

Goals stay until changed. A weight of 0 turns one off.

## Performance (targets: ThinkPad T440p, Intel HD 4600)

Skinning runs on the GPU in one compute dispatch, and controllers add no GPU work. The CPU
side is kept small:

- **Compile once**: a controller compiles once per skeleton and is shared. Each Animator
  holds only its parameters, its layer states and a few poses, sized when it binds, so a
  frame allocates nothing.
- **Bounded sampling**:
  - Each layer samples at most two states.
  - An interrupted transition freezes its pose instead of keeping a third.
  - Blend trees sample only children with weight.
- **Shared bindings**: clip-to-skeleton bindings (and additive reference poses) are shared
  through the AssetCache.
- **Culling**: `culling = Cull Update`, the default, stops computing poses of characters
  out of the game camera's view. Their state machines keep running, so events and root
  motion still happen.
- **Level of detail**: characters that look small update every 2nd or 4th frame, staggered,
  and catch up with the saved time. Thresholds are in the Debug panel's *Animation*
  section, which also counts posed, culled and skipped Animators.

Measured on the robot (57 joints), a walk/run blend with a masked upper-body layer takes
about 2 µs per character for tick, evaluation and model-space pose, on a desktop CPU.
Expect two to three times that on the T440p's i7-4700MQ.
