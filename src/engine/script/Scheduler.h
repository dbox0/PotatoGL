#pragma once

#include "engine/script/Coroutine.h"

#include <Potato/Math/Easing.h>

#include <entt/entity/entity.hpp>

#include <cstdint>
#include <deque>
#include <functional>

class Scene;
struct ScriptContext;

struct TimerHandle
{
    std::uint32_t id = 0;
    explicit operator bool() const { return id != 0; }
};

enum class LoopMode
{
    Restart,  // each loop starts over from the beginning
    Yoyo,     // every other loop plays backwards
};

class Scheduler;

// A running tween, returned by ctx.tweenPosition() etc. Settings chain and apply from the
// next frame on, when the tween starts:
//   ctx.tweenScale(glm::vec3(1.2f), 0.15f).setEase(Ease::OutBack).setLoops(2, LoopMode::Yoyo);
// A handle to a finished tween does nothing. co_await a tween to wait for its end.
class Tween
{
private:
    Scheduler* m_scheduler = nullptr;
    std::uint32_t m_id = 0;

public:
    Tween() = default;
    Tween(Scheduler* scheduler, std::uint32_t id) : m_scheduler(scheduler), m_id(id) {}

    Tween& setEase(potato::Math::Ease ease);
    Tween& setDelay(float seconds);
    // count < 0 loops forever; 1 (the default) plays once
    Tween& setLoops(int count, LoopMode mode = LoopMode::Restart);
    // Follows Time::unscaledDeltaTime(), so it keeps going while the game is paused
    Tween& setUnscaled(bool unscaled = true);
    Tween& onComplete(std::function<void(ScriptContext&)> fn);
    // complete: jumps to the end and calls onComplete; otherwise stops where it is
    void kill(bool complete = false);
    bool isActive() const;

    std::uint32_t id() const { return m_id; }
    Coroutine::Awaiter awaiter() const
    {
        CoroutineWait w;
        w.kind = CoroutineWait::Kind::Tween;
        w.id = m_id;
        return {std::move(w)};
    }
};

// Timers, coroutines and tweens for scripts, ticked by App. One lives in the scene
// registry's context; scripts use it through ScriptContext (ctx.invoke, ctx.startCoroutine,
// ctx.tweenPosition, ...).
//
// Each task belongs to an object (its owner) and dies with it, without running again.
// Tasks started with a script's method (ctx.invoke<&Bomb::explode>) also die when that script
// is removed. While the owner is Disabled its tasks wait (time keeps passing for them).
//
// Each frame, after the onUpdate hooks: timers that are due, then coroutines whose wait is
// over, then tweens. waitForFixedUpdate resumes after each fixed step's onFixedUpdate hooks.
// Everything follows scaled Time unless made unscaled; nothing runs in Edit mode or paused.
class Scheduler
{
public:
    using Callback = std::function<void(ScriptContext&)>;
    using Apply = std::function<void(ScriptContext&, float eased)>;

private:
    struct Owner
    {
        entt::entity entity = entt::null;  // null: global, lives until clear()
        std::uint32_t script = 0;          // script type hash; 0 = not bound to a script
    };

    struct Timer
    {
        std::uint32_t id = 0;
        Owner owner;
        double due = 0.0;
        double interval = -1.0;  // < 0: once
        bool unscaled = false;
        bool dead = false;
        Callback fn;
    };

    struct Task
    {
        std::uint32_t id = 0;
        Owner owner;
        Coroutine::Handle handle;
        bool dead = false;
    };

    struct TweenState
    {
        std::uint32_t id = 0;
        Owner owner;
        Apply apply;
        Callback complete;
        float duration = 0.0f;
        float delay = 0.0f;
        float elapsed = 0.0f;
        int loops = 1;
        int cycle = 0;
        potato::Math::Ease ease = potato::Math::Ease::OutQuad;
        LoopMode loopMode = LoopMode::Restart;
        bool unscaled = false;
        bool dead = false;
    };

    Scene& m_scene;
    std::uint32_t m_nextId = 1;
    // Deques: adding (from a callback mid-tick) never moves the others
    std::deque<Timer> m_timers;
    std::deque<Task> m_tasks;
    std::deque<TweenState> m_tweens;
    int m_ticking = 0;  // > 0 while a tick runs: removals only mark, the sweep frees

    std::uint32_t nextId();
    bool ownerAlive(const Owner& owner) const;
    bool ownerPaused(const Owner& owner) const;
    // Resumes until the next wait; false once it has finished (and logs an exception)
    bool resume(Task& task);
    bool waitOver(const CoroutineWait& wait, bool fixedTick) const;
    void sweep();
    TweenState* findTween(std::uint32_t id);
    const TweenState* findTween(std::uint32_t id) const;
    void finishTween(TweenState& tween, bool callComplete);
    void applyTween(TweenState& tween, float progress);

    friend class Tween;

public:
    explicit Scheduler(Scene& scene) : m_scene(scene) {}
    ~Scheduler();
    Scheduler(const Scheduler&) = delete;
    Scheduler& operator=(const Scheduler&) = delete;

    // --- Timers: fn runs once after delay seconds, then every interval if interval > 0 ---
    TimerHandle invoke(entt::entity owner, float delay, Callback fn, float interval = -1.0f,
                       std::uint32_t script = 0, bool unscaled = false);
    void cancel(TimerHandle timer);
    void cancelTimers(entt::entity owner);
    bool isPending(TimerHandle timer) const;

    // --- Coroutines: runs it now up to its first co_await ---
    CoroutineHandle start(entt::entity owner, Coroutine coroutine, std::uint32_t script = 0);
    void stop(CoroutineHandle coroutine);
    void stopCoroutines(entt::entity owner);
    bool isRunning(CoroutineHandle coroutine) const;

    // --- Tweens: apply(ctx, eased) gets 0..1 (beyond for Back and Elastic eases) each frame ---
    Tween tween(entt::entity owner, float duration, Apply apply);
    void killTweens(entt::entity owner, bool complete = false);

    // --- The engine ---
    void update();       // each frame, after onUpdate
    void fixedUpdate();  // each fixed step, after onFixedUpdate
    // A script was removed from e: its method-bound tasks end
    void onScriptRemoved(entt::entity e, std::uint32_t script);
    // Drops everything without running it (Play stopped, scene replaced)
    void clear();

    std::size_t timerCount() const;
    std::size_t coroutineCount() const;
    std::size_t tweenCount() const;
};
