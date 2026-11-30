#pragma once

#include <Potato/Core/Time.h>

#include <concepts>
#include <coroutine>
#include <cstdint>
#include <exception>
#include <functional>
#include <utility>

// Unity-style coroutines on C++20 coroutines. A function returning Coroutine can co_await:
//   co_await waitForSeconds(0.5f);          scaled time (Time::time())
//   co_await waitForSecondsRealtime(0.5f);  unscaled time, keeps going while timeScale is 0
//   co_await nextFrame();                   the next frame (Unity's yield return null)
//   co_await waitForFixedUpdate();          after the next fixed step's onFixedUpdate hooks
//   co_await waitUntil([&] { return done; });
//   co_await waitWhile([&] { return busy; });
//   co_await someTween;                     until the tween finishes or is killed
//   co_await otherCoroutine(ctx);           runs it to the end first (a nested coroutine)
//   co_await ctx.startCoroutine(...);       until that coroutine ends (a CoroutineHandle)
// Start one with ctx.startCoroutine(); see engine/script/Scheduler.h and docs/Scripting.md.

struct CoroutineWait
{
    enum class Kind : std::uint8_t
    {
        NextFrame,
        FixedUpdate,
        Seconds,
        SecondsRealtime,
        Until,
        While,
        Tween,
        Coroutine,
    };
    Kind kind = Kind::NextFrame;
    double until = 0.0;        // Seconds: Time::time(); SecondsRealtime: unscaled; FixedUpdate: the fixed time awaited at
    std::uint64_t frame = 0;   // NextFrame: the frame awaited in
    std::uint32_t id = 0;      // Tween, Coroutine
    std::function<bool()> predicate;
};

// What startCoroutine returns: stop it, check it, or co_await it
struct CoroutineHandle
{
    std::uint32_t id = 0;
    explicit operator bool() const { return id != 0; }
};

class Coroutine
{
public:
    struct promise_type;
    using Handle = std::coroutine_handle<promise_type>;

    // Suspends with a wait the scheduler checks every tick
    struct Awaiter
    {
        CoroutineWait wait;
        bool await_ready() const noexcept { return false; }
        void await_suspend(Handle h) noexcept { h.promise().wait = std::move(wait); }
        void await_resume() const noexcept {}
    };

    struct promise_type
    {
        CoroutineWait wait;
        std::exception_ptr exception;
        // Set by the scheduler when it starts the coroutine, for nested ones
        std::function<CoroutineHandle(Coroutine)> startChild;

        Coroutine get_return_object() { return Coroutine(Handle::from_promise(*this)); }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_void() noexcept {}
        void unhandled_exception() noexcept { exception = std::current_exception(); }

        // co_await childCoroutine(): starts it now, then waits for it to end
        Awaiter await_transform(Coroutine child)
        {
            const CoroutineHandle started = startChild ? startChild(std::move(child)) : CoroutineHandle{};
            CoroutineWait w;
            w.kind = CoroutineWait::Kind::Coroutine;
            w.id = started.id;
            return Awaiter{std::move(w)};
        }
        Awaiter await_transform(CoroutineHandle running)
        {
            CoroutineWait w;
            w.kind = CoroutineWait::Kind::Coroutine;
            w.id = running.id;
            return Awaiter{std::move(w)};
        }
        Awaiter await_transform(Awaiter awaiter) { return awaiter; }
        // Anything that knows how to be waited for, like a Tween
        template<typename T>
            requires requires(const T& t) { { t.awaiter() } -> std::same_as<Awaiter>; }
        Awaiter await_transform(const T& waitable)
        {
            return waitable.awaiter();
        }
    };

private:
    Handle m_handle;

public:
    Coroutine() = default;
    explicit Coroutine(Handle h) : m_handle(h) {}
    Coroutine(Coroutine&& o) noexcept : m_handle(std::exchange(o.m_handle, {})) {}
    Coroutine& operator=(Coroutine&& o) noexcept
    {
        if (this != &o) {
            if (m_handle)
                m_handle.destroy();
            m_handle = std::exchange(o.m_handle, {});
        }
        return *this;
    }
    Coroutine(const Coroutine&) = delete;
    Coroutine& operator=(const Coroutine&) = delete;
    ~Coroutine()
    {
        if (m_handle)
            m_handle.destroy();
    }

    explicit operator bool() const { return static_cast<bool>(m_handle); }
    // The scheduler takes ownership
    Handle release() { return std::exchange(m_handle, {}); }
};

inline Coroutine::Awaiter nextFrame()
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::NextFrame;
    w.frame = potato::Time::frameCount();
    return {std::move(w)};
}

inline Coroutine::Awaiter waitForSeconds(float seconds)
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::Seconds;
    w.until = potato::detail::timeState().time + static_cast<double>(seconds);
    return {std::move(w)};
}

inline Coroutine::Awaiter waitForSecondsRealtime(float seconds)
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::SecondsRealtime;
    w.until = potato::detail::timeState().unscaledTime + static_cast<double>(seconds);
    return {std::move(w)};
}

inline Coroutine::Awaiter waitForFixedUpdate()
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::FixedUpdate;
    w.until = potato::detail::timeState().fixedTime;
    return {std::move(w)};
}

inline Coroutine::Awaiter waitUntil(std::function<bool()> condition)
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::Until;
    w.predicate = std::move(condition);
    return {std::move(w)};
}

inline Coroutine::Awaiter waitWhile(std::function<bool()> condition)
{
    CoroutineWait w;
    w.kind = CoroutineWait::Kind::While;
    w.predicate = std::move(condition);
    return {std::move(w)};
}
