#include "Scheduler.h"

#include "engine/scene/Components.h"
#include "engine/scene/Scene.h"
#include "engine/script/ScriptContext.h"

#include <algorithm>
#include <cstdio>
#include <exception>

namespace
{
const potato::detail::TimeState& times() { return potato::detail::timeState(); }

void logException(const std::exception_ptr& e)
{
    try {
        std::rethrow_exception(e);
    } catch (const std::exception& ex) {
        std::fprintf(stderr, "Coroutine stopped by an exception: %s\n", ex.what());
    } catch (...) {
        std::fprintf(stderr, "Coroutine stopped by an exception\n");
    }
}

// Keeps a tick's removals marked until the outermost tick ends
struct TickScope
{
    int& depth;
    explicit TickScope(int& d) : depth(d) { ++depth; }
    ~TickScope() { --depth; }
    TickScope(const TickScope&) = delete;
    TickScope& operator=(const TickScope&) = delete;
};
}  // namespace

// --- Tween ---

Tween& Tween::setEase(potato::Math::Ease ease)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr)
        t->ease = ease;
    return *this;
}

Tween& Tween::setDelay(float seconds)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr)
        t->delay = std::max(seconds, 0.0f);
    return *this;
}

Tween& Tween::setLoops(int count, LoopMode mode)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr) {
        t->loops = count == 0 ? 1 : count;
        t->loopMode = mode;
    }
    return *this;
}

Tween& Tween::setUnscaled(bool unscaled)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr)
        t->unscaled = unscaled;
    return *this;
}

Tween& Tween::onComplete(std::function<void(ScriptContext&)> fn)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr)
        t->complete = std::move(fn);
    return *this;
}

void Tween::kill(bool complete)
{
    if (auto* t = m_scheduler ? m_scheduler->findTween(m_id) : nullptr) {
        TickScope scope(m_scheduler->m_ticking);
        m_scheduler->finishTween(*t, complete);
    }
    if (m_scheduler && m_scheduler->m_ticking == 0)
        m_scheduler->sweep();
}

bool Tween::isActive() const
{
    return m_scheduler && m_scheduler->findTween(m_id) != nullptr;
}

// --- Scheduler ---

Scheduler::~Scheduler()
{
    for (Task& task : m_tasks)
        if (task.handle)
            task.handle.destroy();
}

std::uint32_t Scheduler::nextId()
{
    if (m_nextId == 0)
        m_nextId = 1;
    return m_nextId++;
}

bool Scheduler::ownerAlive(const Owner& owner) const
{
    return owner.entity == entt::null || m_scene.registry().valid(owner.entity);
}

bool Scheduler::ownerPaused(const Owner& owner) const
{
    return owner.entity != entt::null && m_scene.registry().all_of<Disabled>(owner.entity);
}

void Scheduler::sweep()
{
    for (Task& task : m_tasks) {
        if (task.dead && task.handle) {
            task.handle.destroy();
            task.handle = {};
        }
    }
    std::erase_if(m_tasks, [](const Task& t) { return t.dead; });
    std::erase_if(m_timers, [](const Timer& t) { return t.dead; });
    std::erase_if(m_tweens, [](const TweenState& t) { return t.dead; });
}

// --- Timers ---

TimerHandle Scheduler::invoke(entt::entity owner, float delay, Callback fn, float interval, std::uint32_t script,
                              bool unscaled)
{
    Timer timer;
    timer.id = nextId();
    timer.owner = {owner, script};
    timer.unscaled = unscaled;
    timer.due = (unscaled ? times().unscaledTime : times().time) + std::max(delay, 0.0f);
    timer.interval = interval > 0.0f ? interval : -1.0;
    timer.fn = std::move(fn);
    m_timers.push_back(std::move(timer));
    return {m_timers.back().id};
}

void Scheduler::cancel(TimerHandle handle)
{
    for (Timer& t : m_timers)
        if (t.id == handle.id)
            t.dead = true;
    if (m_ticking == 0)
        sweep();
}

void Scheduler::cancelTimers(entt::entity owner)
{
    for (Timer& t : m_timers)
        if (t.owner.entity == owner)
            t.dead = true;
    if (m_ticking == 0)
        sweep();
}

bool Scheduler::isPending(TimerHandle handle) const
{
    return handle.id != 0 &&
           std::any_of(m_timers.begin(), m_timers.end(), [&](const Timer& t) { return t.id == handle.id && !t.dead; });
}

// --- Coroutines ---

CoroutineHandle Scheduler::start(entt::entity owner, Coroutine coroutine, std::uint32_t script)
{
    if (!coroutine)
        return {};
    Task task;
    task.id = nextId();
    task.owner = {owner, script};
    task.handle = coroutine.release();
    // Nested coroutines belong to the same object and script
    task.handle.promise().startChild = [this, owner, script](Coroutine child) {
        return start(owner, std::move(child), script);
    };
    m_tasks.push_back(std::move(task));
    Task& added = m_tasks.back();
    const CoroutineHandle handle{added.id};
    {
        TickScope scope(m_ticking);
        if (!resume(added))
            added.dead = true;
    }
    if (m_ticking == 0)
        sweep();
    return handle;
}

bool Scheduler::resume(Task& task)
{
    const Coroutine::Handle h = task.handle;
    h.resume();
    if (!h.done())
        return true;
    if (h.promise().exception)
        logException(h.promise().exception);
    return false;
}

void Scheduler::stop(CoroutineHandle handle)
{
    for (Task& t : m_tasks)
        if (t.id == handle.id)
            t.dead = true;
    if (m_ticking == 0)
        sweep();
}

void Scheduler::stopCoroutines(entt::entity owner)
{
    for (Task& t : m_tasks)
        if (t.owner.entity == owner)
            t.dead = true;
    if (m_ticking == 0)
        sweep();
}

bool Scheduler::isRunning(CoroutineHandle handle) const
{
    return handle.id != 0 &&
           std::any_of(m_tasks.begin(), m_tasks.end(), [&](const Task& t) { return t.id == handle.id && !t.dead; });
}

bool Scheduler::waitOver(const CoroutineWait& wait, bool fixedTick) const
{
    using Kind = CoroutineWait::Kind;
    if (fixedTick)
        return wait.kind == Kind::FixedUpdate && times().fixedTime > wait.until;
    switch (wait.kind) {
    case Kind::NextFrame: return times().frameCount > wait.frame;
    case Kind::FixedUpdate: return false;
    case Kind::Seconds: return times().time >= wait.until;
    case Kind::SecondsRealtime: return times().unscaledTime >= wait.until;
    case Kind::Until: return !wait.predicate || wait.predicate();
    case Kind::While: return !wait.predicate || !wait.predicate();
    case Kind::Tween: return findTween(wait.id) == nullptr;
    case Kind::Coroutine: return !isRunning({wait.id});
    }
    return true;
}

// --- Tweens ---

Tween Scheduler::tween(entt::entity owner, float duration, Apply apply)
{
    TweenState t;
    t.id = nextId();
    t.owner = {owner, 0};
    t.duration = std::max(duration, 0.0f);
    t.apply = std::move(apply);
    m_tweens.push_back(std::move(t));
    return Tween(this, m_tweens.back().id);
}

Scheduler::TweenState* Scheduler::findTween(std::uint32_t id)
{
    for (TweenState& t : m_tweens)
        if (t.id == id && !t.dead)
            return &t;
    return nullptr;
}

const Scheduler::TweenState* Scheduler::findTween(std::uint32_t id) const
{
    for (const TweenState& t : m_tweens)
        if (t.id == id && !t.dead)
            return &t;
    return nullptr;
}

void Scheduler::applyTween(TweenState& t, float progress)
{
    if (t.loopMode == LoopMode::Yoyo && t.cycle % 2 == 1)
        progress = 1.0f - progress;
    ScriptContext ctx{m_scene, t.owner.entity};
    if (t.apply)
        t.apply(ctx, potato::Math::ease(t.ease, progress));
}

void Scheduler::finishTween(TweenState& t, bool callComplete)
{
    if (t.dead)
        return;
    t.dead = true;
    if (!callComplete || !ownerAlive(t.owner))
        return;
    applyTween(t, 1.0f);
    if (t.complete) {
        ScriptContext ctx{m_scene, t.owner.entity};
        t.complete(ctx);
    }
}

void Scheduler::killTweens(entt::entity owner, bool complete)
{
    {
        TickScope scope(m_ticking);
        for (TweenState& t : m_tweens)
            if (t.owner.entity == owner)
                finishTween(t, complete);
    }
    if (m_ticking == 0)
        sweep();
}

// --- Ticks ---

void Scheduler::update()
{
    {
        TickScope scope(m_ticking);

        // Timers; ones added while firing wait for the next frame
        for (std::size_t i = 0, n = m_timers.size(); i < n; ++i) {
            Timer& t = m_timers[i];
            if (t.dead)
                continue;
            if (!ownerAlive(t.owner)) {
                t.dead = true;
                continue;
            }
            const double now = t.unscaled ? times().unscaledTime : times().time;
            if (ownerPaused(t.owner) || now < t.due)
                continue;
            if (t.interval < 0.0) {
                t.dead = true;
            } else {
                t.due += t.interval;
                if (t.due <= now)
                    t.due = now + t.interval;
            }
            ScriptContext ctx{m_scene, t.owner.entity};
            if (t.fn)
                t.fn(ctx);
        }

        // Coroutines; ones started meanwhile already ran to their first wait
        for (std::size_t i = 0, n = m_tasks.size(); i < n; ++i) {
            Task& task = m_tasks[i];
            if (task.dead)
                continue;
            if (!ownerAlive(task.owner)) {
                task.dead = true;
                continue;
            }
            if (ownerPaused(task.owner) || !waitOver(task.handle.promise().wait, false))
                continue;
            if (!resume(task))
                task.dead = true;
        }

        // Tweens
        for (std::size_t i = 0, n = m_tweens.size(); i < n; ++i) {
            TweenState& t = m_tweens[i];
            if (t.dead)
                continue;
            if (!ownerAlive(t.owner)) {
                t.dead = true;
                continue;
            }
            if (ownerPaused(t.owner))
                continue;
            float dt = t.unscaled ? potato::Time::unscaledDeltaTime() : times().deltaTime;
            if (t.delay > 0.0f) {
                t.delay -= dt;
                if (t.delay > 0.0f)
                    continue;
                dt = -t.delay;
                t.delay = 0.0f;
            }
            if (t.duration <= 0.0f) {
                finishTween(t, true);
                continue;
            }
            t.elapsed += dt;
            bool finished = false;
            while (t.elapsed >= t.duration) {
                if (t.loops >= 0 && t.cycle + 1 >= t.loops) {
                    finished = true;
                    break;
                }
                t.elapsed -= t.duration;
                ++t.cycle;
            }
            if (finished)
                finishTween(t, true);
            else
                applyTween(t, t.elapsed / t.duration);
        }
    }
    if (m_ticking == 0)
        sweep();
}

void Scheduler::fixedUpdate()
{
    {
        TickScope scope(m_ticking);
        for (std::size_t i = 0, n = m_tasks.size(); i < n; ++i) {
            Task& task = m_tasks[i];
            if (task.dead)
                continue;
            if (!ownerAlive(task.owner)) {
                task.dead = true;
                continue;
            }
            if (ownerPaused(task.owner) || !waitOver(task.handle.promise().wait, true))
                continue;
            if (!resume(task))
                task.dead = true;
        }
    }
    if (m_ticking == 0)
        sweep();
}

void Scheduler::onScriptRemoved(entt::entity e, std::uint32_t script)
{
    for (Timer& t : m_timers)
        if (t.owner.entity == e && t.owner.script == script)
            t.dead = true;
    for (Task& t : m_tasks)
        if (t.owner.entity == e && t.owner.script == script)
            t.dead = true;
    // Swept at the next tick: the script's own coroutine may be the one running
}

void Scheduler::clear()
{
    for (Task& t : m_tasks)
        t.dead = true;
    for (Timer& t : m_timers)
        t.dead = true;
    for (TweenState& t : m_tweens)
        t.dead = true;
    if (m_ticking == 0)
        sweep();
}

std::size_t Scheduler::timerCount() const
{
    return static_cast<std::size_t>(std::count_if(m_timers.begin(), m_timers.end(), [](const Timer& t) { return !t.dead; }));
}

std::size_t Scheduler::coroutineCount() const
{
    return static_cast<std::size_t>(std::count_if(m_tasks.begin(), m_tasks.end(), [](const Task& t) { return !t.dead; }));
}

std::size_t Scheduler::tweenCount() const
{
    return static_cast<std::size_t>(std::count_if(m_tweens.begin(), m_tweens.end(), [](const TweenState& t) { return !t.dead; }));
}
