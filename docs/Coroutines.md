# Timers, coroutines and tweens

All three run on the `Scheduler`, which scripts use through `ScriptContext`.

Each one belongs to the object of the script that started it:

- While the object is `Disabled`, its tasks wait. Their time keeps passing.
- When the object is destroyed, its tasks end without running again.

Everything follows scaled time (`Time::time()`) unless you make it unscaled. Nothing runs
in Edit mode or while paused. Stopping Play drops every task.

The order within a frame:

1. `onUpdate` hooks
2. timers that are due
3. coroutines whose wait is over
4. tweens
5. `onLateUpdate` hooks

## Timers

```cpp
ctx.invoke(2.0f, [](ScriptContext& c) { c.destroy(); });           // once, after 2 s
TimerHandle t = ctx.invokeRepeating(1.0f, 0.5f, [](ScriptContext& c) {
    c.gameObject().getComponent<Turret>()->fire();                // after 1 s, then every 0.5 s
});
ctx.cancelInvoke(t);
ctx.cancelInvokes();  // all of this object's timers
```

A timer can also call a method of a script on the object:
`ctx.invoke<&Bomb::explode>(2.0f)` calls `void Bomb::explode(ScriptContext&)`. Removing
the `Bomb` cancels the timer.

The lambda gets a fresh `ctx` for the object each time it runs. Use that `ctx`; don't
capture `this` or the hook's `ctx`. If a frame takes longer than the interval, the timer
still fires only once in that frame.

## Coroutines

A function that returns `Coroutine` can wait with `co_await`:

```cpp
struct Door
{
    static constexpr bool in_place_delete = true;  // needed by coroutine methods, see below
    float openHeight = 3.0f;

    Coroutine open(ScriptContext ctx, float delay)  // ctx by value!
    {
        co_await waitForSeconds(delay);
        co_await ctx.tweenPosition(ctx.transform().getPos() + glm::vec3(0, openHeight, 0), 1.0f);
        co_await waitUntil([ctx]() mutable { return !ctx.find("Player"); });
        ctx.destroy();
    }

    void onStart(ScriptContext& ctx) { ctx.startCoroutine<&Door::open>(2.0f); }
};
```

| Wait | Resumes |
| --- | --- |
| `co_await nextFrame()` | Next frame (Unity's `yield return null`) |
| `co_await waitForSeconds(s)` | After `s` seconds of scaled time |
| `co_await waitForSecondsRealtime(s)` | After `s` unscaled seconds; keeps counting while `timeScale` is 0 |
| `co_await waitForFixedUpdate()` | After the next fixed step's `onFixedUpdate` hooks |
| `co_await waitUntil(fn)`, `co_await waitWhile(fn)` | When `fn()` turns true, or false. Checked once per frame |
| `co_await tween` | When the tween finishes or is killed |
| `co_await otherCoroutine(...)` | Starts the other coroutine, then waits for it to end |
| `co_await handle` | When a running coroutine (a `CoroutineHandle`) ends |

`startCoroutine` runs the coroutine immediately, up to its first `co_await`.
`stopCoroutine(handle)` and `stopAllCoroutines()` end coroutines early. Inside a
coroutine, `co_return` ends it. An exception that escapes a coroutine ends only that
coroutine, and is logged.

There are two ways to start a coroutine:

- **A free function or lambda**: `ctx.startCoroutine(blink(ctx, 3))`. It belongs to the
  object.
- **A script method**: `ctx.startCoroutine<&Door::open>(args...)`. Removing the script
  stops it.

A coroutine method keeps `this` across waits. EnTT normally moves components when other
objects of the same type are removed. Declaring `static constexpr bool in_place_delete =
true;` makes the script's storage stable. The engine refuses to compile a method
coroutine without it.

Rules:

- **Take `ScriptContext` by value.** The hook's `ctx` is gone after the first wait. The
  engine refuses to compile a method coroutine that takes `ScriptContext&`. A copied
  `ctx` looks up the Transform on every call, so it stays valid across waits.
- **Don't hold pointers across a wait.** A `Transform*` or `Health*` from before a wait
  may have moved. Get it again after the wait.
- Lambda coroutines must not capture anything; pass values as parameters instead. A
  lambda's captures die with the lambda.

## Tweens

```cpp
ctx.tweenPosition({0, 2, 0}, 0.5f).setEase(Ease::OutBack);
ctx.tweenScale(glm::vec3(1.2f), 0.1f).setLoops(2, LoopMode::Yoyo);       // a pop
ctx.tweenRotation(glm::angleAxis(Math::Pi, glm::vec3(0, 1, 0)), 1.0f).setLoops(-1);
ctx.tweenFloat(1.0f, 0.0f, 0.3f, [](ScriptContext& c, const float& a) {
    c.getComponent<UIImage>()->color.a = a;
}).setUnscaled().onComplete([](ScriptContext& c) { c.destroy(); });
```

- `tweenPosition`, `tweenScale` and `tweenRotation` animate the local Transform. They
  start from wherever it is when the tween starts.
- `tweenValue<T>(from, to, duration, set)` animates any value `lerp` works on.
  `tweenFloat` is the `float` version.

| Setting | Default | |
| --- | --- | --- |
| `setEase(Ease)` | `OutQuad` | Any curve from easings.net: `Linear`, `InOutSine`, `OutBack`, `OutElastic`, `OutBounce`, ... |
| `setDelay(s)` | `0` | Waits before starting |
| `setLoops(n, mode)` | `1` | `-1` loops forever. `LoopMode::Restart` or `LoopMode::Yoyo` (every other loop plays backwards) |
| `setUnscaled()` | off | Follows unscaled time, so it keeps running in a pause menu |
| `onComplete(fn)` | none | Runs when the tween ends normally, not when it is killed |

`tween.kill()` stops a tween where it is. `kill(true)` jumps to the end and calls
`onComplete`. `ctx.killTweens()` kills all of the object's tweens. `isActive()` tells
whether a tween is still running.

A Yoyo tween with an even number of loops ends where it started.

`Math::ease(Ease, t)` (in `Potato/Math/Easing.h`) gives the curves for your own code.
