// Headless checks of Scheduler: timers, coroutines and tweens, driven the way App drives
// them (engineTime::beginFrame, onUpdate hooks, Scheduler::update).
// Build with -DPOTATO_BUILD_TESTS=ON, run with ctest (or the SchedulerTests executable).
#include "engine/core/EngineTime.h"
#include "engine/reflect/ComponentRegistry.h"
#include "engine/scene/ComponentReflection.h"
#include "engine/scene/Scene.h"
#include "engine/script/ScriptRunner.h"

#include <Potato/Math.h>

#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <string>

static int failures = 0;
#define CHECK(cond, ...)                                                   \
    do {                                                                   \
        if (!(cond)) {                                                     \
            ++failures;                                                    \
            std::printf("FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);   \
            std::printf(__VA_ARGS__);                                      \
            std::printf("\n");                                             \
        }                                                                  \
    } while (0)

using potato::Math::Ease;

constexpr float Dt = 0.1f;

struct World
{
    Scene scene;
    ComponentRegistry components;
    ScriptRunner* scripts = nullptr;
    Scheduler* scheduler = nullptr;
    World()
    {
        registerSceneComponents(components);
        scheduler = &scene.registry().ctx().emplace<Scheduler>(scene);
        scripts = new ScriptRunner(scene, components);
        engineTime::resetForPlay();
    }
    ~World() { delete scripts; }
    void frame(float dt = Dt)
    {
        engineTime::beginFrame(dt, true);
        scripts->update(dt);
        scheduler->update();
        scene.flushDeferred();
    }
    void fixedStep()
    {
        engineTime::FixedStepScope step;
        scripts->fixedUpdate(potato::Time::fixedDeltaTime());
        scheduler->fixedUpdate();
    }
    ScriptContext ctx(entt::entity e) { return ScriptContext{scene, e}; }
};

static void timers()
{
    World w;
    const entt::entity e = w.scene.createGameObject("Timer");
    ScriptContext ctx = w.ctx(e);
    int once = 0, repeat = 0;
    ctx.invoke(0.25f, [&](ScriptContext& c) {
        CHECK(c.self == e, "callback gets its object");
        ++once;
    });
    const TimerHandle repeating = ctx.invokeRepeating(0.1f, 0.2f, [&](ScriptContext&) { ++repeat; });
    w.frame();  // t = 0.1
    CHECK(once == 0 && repeat == 1, "t=0.1: once %d repeat %d", once, repeat);
    w.frame();  // 0.2
    w.frame();  // 0.3
    CHECK(once == 1 && repeat == 2, "t=0.3: once %d repeat %d", once, repeat);
    w.frame();
    w.frame();  // 0.5
    CHECK(once == 1 && repeat == 3, "fires once only, repeats every 0.2: %d %d", once, repeat);
    w.scene.registry().emplace<Disabled>(e);
    w.frame();
    w.frame();
    CHECK(repeat == 3, "waits while Disabled");
    w.scene.registry().remove<Disabled>(e);
    w.frame();
    CHECK(repeat == 4, "catches up once when enabled again: %d", repeat);
    ctx.cancelInvoke(repeating);
    w.frame();
    w.frame();
    w.frame();
    CHECK(repeat == 4 && w.scheduler->timerCount() == 0, "cancelled");

    ctx.invoke(0.1f, [&](ScriptContext&) { ++once; });
    w.scene.destroyRecursive(e);
    w.frame();
    CHECK(once == 1 && w.scheduler->timerCount() == 0, "dies with its object");
}

static int steps = 0;

struct Blinker
{
    static constexpr bool in_place_delete = true;
    int blinks = 0;
    bool done = false;

    Coroutine blink(ScriptContext ctx, int times)
    {
        for (int i = 0; i < times; ++i) {
            ++blinks;
            co_await waitForSeconds(0.2f);
        }
        ctx.transform().setPos({1.0f, 0.0f, 0.0f});
        done = true;
    }

    void bang(ScriptContext&) { ++steps; }
};

static Coroutine counter(int& value, int frames)
{
    for (int i = 0; i < frames; ++i) {
        ++value;
        co_await nextFrame();
    }
}

static Coroutine parent(int& order)
{
    int inner = 0;
    co_await counter(inner, 3);  // nested: waits for it to finish
    order = inner;
}

static Coroutine thrower()
{
    co_await nextFrame();
    throw std::runtime_error("boom");
}

static void coroutines()
{
    World w;
    w.scripts->add<Blinker>("Blinker");
    const entt::entity e = w.scene.createGameObject("Blinker");
    w.scene.registry().emplace<Blinker>(e);
    ScriptContext ctx = w.ctx(e);

    const CoroutineHandle blink = ctx.startCoroutine<&Blinker::blink>(3);
    CHECK(w.scene.registry().get<Blinker>(e).blinks == 1, "runs to its first wait at once");
    CHECK(ctx.scheduler().isRunning(blink), "running");
    for (int i = 0; i < 2; ++i)
        w.frame();  // t = 0.2
    CHECK(w.scene.registry().get<Blinker>(e).blinks == 2, "resumed after 0.2 s: %d",
          w.scene.registry().get<Blinker>(e).blinks);
    for (int i = 0; i < 4; ++i)
        w.frame();  // t = 0.6
    const Blinker& b = w.scene.registry().get<Blinker>(e);
    CHECK(b.done && !ctx.scheduler().isRunning(blink), "finished");
    CHECK(w.scene.registry().get<Transform>(e).getPos().x == 1.0f, "ctx copy reaches the transform later");

    // nextFrame waits one frame, not zero
    int value = 0;
    ctx.startCoroutine(counter(value, 3));
    CHECK(value == 1, "first step now");
    w.frame();
    CHECK(value == 2, "one step per frame: %d", value);
    w.frame();
    w.frame();
    CHECK(value == 3 && w.scheduler->coroutineCount() == 0, "done after its last step");

    // Nested
    int order = 0;
    ctx.startCoroutine(parent(order));
    for (int i = 0; i < 4; ++i)
        w.frame();
    CHECK(order == 3, "parent waited for the nested coroutine: %d", order);

    // waitUntil, waitForFixedUpdate
    bool flag = false;
    int stage = 0;
    ctx.startCoroutine([](bool& f, int& s) -> Coroutine {
        co_await waitUntil([&f] { return f; });
        s = 1;
        co_await waitForFixedUpdate();
        s = 2;
    }(flag, stage));
    w.frame();
    CHECK(stage == 0, "waits for the condition");
    flag = true;
    w.frame();
    CHECK(stage == 1, "condition met");
    w.frame();
    CHECK(stage == 1, "fixed waits skip frame ticks");
    w.fixedStep();
    CHECK(stage == 2, "resumed in the fixed step");

    // Exceptions end the coroutine only
    const CoroutineHandle bad = ctx.startCoroutine(thrower());
    w.frame();
    CHECK(!ctx.scheduler().isRunning(bad), "an exception stops it");

    // Removing the script stops its method coroutines; free ones on the object keep going
    int free = 0;
    ctx.startCoroutine<&Blinker::blink>(100);
    ctx.startCoroutine(counter(free, 100));
    w.scene.registry().remove<Blinker>(e);
    w.frame();
    CHECK(w.scheduler->coroutineCount() == 1, "only the free one is left: %zu", w.scheduler->coroutineCount());
    ctx.stopAllCoroutines();
    CHECK(w.scheduler->coroutineCount() == 0, "stopAllCoroutines");

    // invoke<&Method>
    w.scene.registry().emplace<Blinker>(e);
    ctx.invoke<&Blinker::bang>(0.1f);
    w.frame();
    CHECK(steps == 1, "method timer fired");
    ctx.invoke<&Blinker::bang>(0.1f);
    w.scene.registry().remove<Blinker>(e);
    w.frame();
    CHECK(steps == 1 && w.scheduler->timerCount() == 0, "method timer cancelled with its script");

    // Destroying the object ends everything it owns
    ctx.startCoroutine(counter(free, 100));
    w.scene.destroyRecursive(e);
    w.frame();
    CHECK(w.scheduler->coroutineCount() == 0, "dies with its object");
}

static void tweens()
{
    World w;
    const entt::entity e = w.scene.createGameObject("Tweened");
    ScriptContext ctx = w.ctx(e);

    Tween move = ctx.tweenPosition({10.0f, 0.0f, 0.0f}, 1.0f).setEase(Ease::Linear);
    w.frame();
    CHECK(std::abs(w.scene.registry().get<Transform>(e).getPos().x - 1.0f) < 1e-4f, "10%% of the way: %f",
          w.scene.registry().get<Transform>(e).getPos().x);
    for (int i = 0; i < 9; ++i)
        w.frame();
    CHECK(w.scene.registry().get<Transform>(e).getPos().x == 10.0f, "ends exactly at the target");
    CHECK(!move.isActive(), "finished");

    // Yoyo loops end where they started; onComplete runs once
    float value = 0.0f;
    int completed = 0;
    ctx.tweenFloat(0.0f, 1.0f, 0.2f, [&](ScriptContext&, const float& v) { value = v; })
        .setEase(Ease::Linear)
        .setLoops(2, LoopMode::Yoyo)
        .onComplete([&](ScriptContext&) { ++completed; });
    w.frame();
    w.frame();  // end of the first loop
    w.frame();
    CHECK(std::abs(value - 0.5f) < 1e-4f, "going back: %f", value);
    w.frame();
    CHECK(value == 0.0f && completed == 1, "yoyo ends at the start: %f, %d", value, completed);

    // Delay, kill, coroutine waiting on a tween
    Tween delayed = ctx.tweenFloat(0.0f, 1.0f, 0.1f, [&](ScriptContext&, const float& v) { value = v; }).setDelay(0.2f);
    bool waited = false;
    ctx.startCoroutine([](Tween t, bool& out) -> Coroutine {
        co_await t;
        out = true;
    }(delayed, waited));
    w.frame();
    CHECK(value == 0.0f, "still in its delay");
    w.frame();
    w.frame();
    CHECK(value == 1.0f && !delayed.isActive(), "ran after the delay");
    w.frame();
    CHECK(waited, "coroutine resumed after the tween");

    Tween killed = ctx.tweenFloat(0.0f, 1.0f, 1.0f, [&](ScriptContext&, const float& v) { value = v; })
                       .setEase(Ease::Linear)
                       .onComplete([&](ScriptContext&) { ++completed; });
    w.frame();
    killed.kill();
    w.frame();
    CHECK(std::abs(value - 0.1f) < 1e-4f && completed == 1, "kill stops where it is");
    ctx.tweenFloat(0.0f, 1.0f, 1.0f, [&](ScriptContext&, const float& v) { value = v; })
        .onComplete([&](ScriptContext&) { ++completed; });
    ctx.killTweens(true);
    CHECK(value == 1.0f && completed == 2, "kill(true) jumps to the end");

    // Unscaled tweens ignore timeScale
    potato::Time::setTimeScale(0.0f);
    float scaled = 0.0f, unscaled = 0.0f;
    ctx.tweenFloat(0.0f, 1.0f, 1.0f, [&](ScriptContext&, const float& v) { scaled = v; }).setEase(Ease::Linear);
    ctx.tweenFloat(0.0f, 1.0f, 1.0f, [&](ScriptContext&, const float& v) { unscaled = v; })
        .setEase(Ease::Linear)
        .setUnscaled();
    w.frame();
    CHECK(scaled == 0.0f && std::abs(unscaled - 0.1f) < 1e-4f, "timeScale 0: %f %f", scaled, unscaled);
    potato::Time::setTimeScale(1.0f);
}

static void easing()
{
    using potato::Math::ease;
    for (int i = 0; i <= static_cast<int>(Ease::InOutBounce); ++i) {
        const Ease e = static_cast<Ease>(i);
        CHECK(std::abs(ease(e, 0.0f)) < 1e-4f && std::abs(ease(e, 1.0f) - 1.0f) < 1e-4f, "ease %d ends at 0 and 1", i);
    }
    CHECK(ease(Ease::OutBack, 0.8f) > 1.0f, "OutBack overshoots");
    CHECK(std::abs(ease(Ease::InOutQuad, 0.5f) - 0.5f) < 1e-4f, "InOut is symmetric");
}

int main()
{
    easing();
    timers();
    coroutines();
    tweens();
    if (failures == 0)
        std::printf("SchedulerTests: all passed\n");
    return failures == 0 ? 0 : 1;
}
