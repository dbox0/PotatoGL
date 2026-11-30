#include "App.h"

#include "engine/anim/AnimationSystem.h"
#include "engine/app/Settings.h"
#include "engine/core/EngineTime.h"
#include "engine/core/EventBus.h"
#include "engine/core/Input.h"
#include "engine/core/Paths.h"
#include "engine/core/Prefs.h"
#include "engine/input/InputActions.h"
#include "engine/physics/Physics.h"
#include "engine/scene/ComponentReflection.h"
#include "engine/scene/Prefab.h"
#include "engine/scene/SaveGame.h"
#include "engine/scene/SceneSerializer.h"
#include "engine/ui/UiComponents.h"
#include "engine/ui/UiLayout.h"
#include "engine/ui/UiReflection.h"

#include <glad/gl.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <utility>

#ifndef NDEBUG
static void GLAD_API_PTR glDebugCallback(GLenum, GLenum type, GLuint, GLenum severity,
                                         GLsizei, const GLchar* message, const void*)
{
    if (severity == GL_DEBUG_SEVERITY_NOTIFICATION)
        return;
    std::fprintf(stderr, "[GL %s] %s\n", type == GL_DEBUG_TYPE_ERROR ? "ERROR" : "debug", message);
}
#endif

App::~App()
{
    std::string prefsError;
    if (!Prefs::save(&prefsError))
        std::fprintf(stderr, "Prefs not saved: %s\n", prefsError.c_str());
    if (m_game && m_renderer)
        m_game->shutdown(gameContext());
    m_game.reset();
    m_scripts.reset();
    if (m_overlay)
        m_overlay->shutdown();  // GL objects must die before the context
    m_assets.releaseTextures();
    m_ui.reset();
    m_renderer.reset();
    if (m_context)
        SDL_GL_DestroyContext(m_context);
    if (m_window)
        SDL_DestroyWindow(m_window);
    SDL_Quit();
}

bool App::init(const ProjectConfig& project)
{
    // A packaged game: everything comes from data.pak, whatever the project folder says
    if (std::string packError; !mountPackNextToExecutable(&packError) && packError.rfind("no ", 0) != 0)
        std::fprintf(stderr, "data.pak not loaded: %s\n", packError.c_str());
    setProjectDir(project.projectDir);
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        std::fprintf(stderr, "Failed to init SDL: %s\n", SDL_GetError());
        return false;
    }
    if (char* pref = SDL_GetPrefPath("Potato", project.name.c_str())) {
        setUserDataDir(pref);
        SDL_free(pref);
    }

    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_FRAMEBUFFER_SRGB_CAPABLE, 1);
#ifndef NDEBUG
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_FLAGS, SDL_GL_CONTEXT_DEBUG_FLAG);
#endif

    m_window = SDL_CreateWindow(project.name.c_str(), project.width, project.height,
                                SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY);
    if (!m_window) {
        std::fprintf(stderr, "Failed to create window: %s\n", SDL_GetError());
        return false;
    }
    m_context = SDL_GL_CreateContext(m_window);
    if (!m_context) {
        std::fprintf(stderr, "Failed to create GL 4.3 context: %s\n", SDL_GetError());
        return false;
    }
    SDL_GL_MakeCurrent(m_window, m_context);
    SDL_GL_SetSwapInterval(1);

    if (!gladLoadGL(reinterpret_cast<GLADloadfunc>(SDL_GL_GetProcAddress))) {
        std::fprintf(stderr, "Failed to load OpenGL\n");
        return false;
    }
    std::printf("GL %s | %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

#ifndef NDEBUG
    glEnable(GL_DEBUG_OUTPUT);
    glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
    glDebugMessageCallback(glDebugCallback, nullptr);
#endif

    m_renderer = Renderer::create();
    if (!m_renderer)
        return false;
    m_assets.setRenderer(m_renderer.get());
    m_ui = UIRenderer::create();
    if (!m_ui)
        return false;
    m_ui->setAssets(&m_assets);
    if (m_overlay && !m_overlay->init(m_window, m_context)) {
        std::fprintf(stderr, "Failed to init overlay\n");
        return false;
    }

    int fbWidth, fbHeight;
    SDL_GetWindowSizeInPixels(m_window, &fbWidth, &fbHeight);
    onResize(fbWidth, fbHeight);

    m_playMode = m_overlay ? PlayMode::Edit : PlayMode::Play;
    m_lastPlayMode = m_playMode;
    if (m_overlay)
        m_controller.setLookButtons(SDL_BUTTON_RMASK);  // left click belongs to picking and gizmos
    m_scene.registry().ctx().emplace<Input>();
    m_scene.registry().ctx().emplace<PhysicsWorld>();
    m_uiBars.attach(m_scene, m_scene.registry().ctx().emplace<EventBus>());
    registerSceneComponents(m_components);
    registerUiComponents(m_components);
    m_scene.registry().ctx().emplace<SaveGames>(m_scene, m_components);
    m_scene.registry().ctx().emplace<Scheduler>(m_scene);
    // The player's settings; the editor keeps its own until a script applies some
    Settings& settings = m_scene.registry().ctx().emplace<Settings>(m_window, m_renderer.get(), project.width,
                                                                     project.height, !m_overlay);
    settings.load();
    if (!m_overlay)
        settings.apply(settings.current());
    if (m_game && !m_game->init(gameContext()))
        return false;
    m_scripts = std::make_unique<ScriptRunner>(m_scene, m_components);
    m_scriptReload = std::make_unique<ScriptHotReload>(m_scene, m_components, *m_scripts,
                                                       m_overlay ? project.scriptLibrary : std::string());
    std::string scriptError;
    if (!m_scriptReload->loadInitial(&scriptError))  // registers every script
        std::printf("%s\n", scriptError.c_str());
    loadStartupScene(project.startupScene);

    m_camera.getTransform().setPos({0.0f, 12.0f, 22.0f});
    m_camera.getTransform().lookAt({0.0f, 0.0f, 0.0f});
    m_controller.syncFrom(m_camera);
    return true;
}

void App::loadStartupScene(const std::string& scene)
{
    if (scene.empty())
        return;
    const std::string path = resourcePath(scene);
    std::string error;
    if (!loadSceneFile(m_scene, m_components, path, &error)) {
        std::printf("No scene loaded (%s), building the default one\n", error.c_str());
        if (m_game)
            m_game->buildDefaultScene(gameContext());
        m_scene.setPath(path);
    }
    refreshPrefabInstances(m_scene, m_components);
}

// Fixed steps run at Time::fixedDeltaTime() (60 Hz by default) regardless of frame rate.
// dt is Time::deltaTime(), already clamped, so a long stall can't trigger a burst of steps.
void App::updateGameplay(float dt)
{
    const GameContext context = gameContext();
    Scheduler& scheduler = m_scene.registry().ctx().get<Scheduler>();
    m_scripts->update(dt);
    scheduler.update();
    m_scene.flushDeferred();
    if (m_game)
        m_game->update(context, dt);

    const float step = potato::Time::fixedDeltaTime();
    m_fixedAccumulator = std::min(m_fixedAccumulator + dt, potato::Time::maximumDeltaTime());
    while (m_fixedAccumulator >= step) {
        engineTime::FixedStepScope fixedStep;
        if (m_game)
            m_game->fixedUpdate(context, step);
        m_scripts->fixedUpdate(step);
        scheduler.fixedUpdate();
        m_scene.flushDeferred();
        m_scene.updateWorldTransforms();
        PhysicsWorld& physics = m_scene.registry().ctx().get<PhysicsWorld>();
        physics.step(m_scene, step);
        m_scripts->triggers(physics.triggerEvents());
        m_scripts->collisions(physics.collisionEvents());
        m_scene.destroyDead();
        m_fixedAccumulator -= step;
    }
}

void App::lateUpdateGameplay(float dt)
{
    m_scripts->lateUpdate(dt);
    if (m_game)
        m_game->lateUpdate(gameContext(), dt);
}

Scene& App::activeScene()
{
    Scene* scene = m_overlay && m_overlay->visible() ? m_overlay->activeScene() : nullptr;
    return scene ? *scene : m_scene;
}

// Rebuilds every instance each frame until the Renderer gets handle-based instances
void App::syncRenderInstances(Scene& scene)
{
    entt::registry& registry = scene.registry();
    const auto* selected = std::as_const(registry).storage<Selected>();
    const bool anySelected = selected && !selected->empty();

    m_renderer->clearInstances();
    for (auto [entity, world, mesh] : registry.view<WorldTransform, MeshRenderer>().each()) {
        if (mesh.model == InvalidModel) {
            if (mesh.mesh.empty())
                continue;
            mesh.model = m_assets.model(mesh.mesh);
            if (mesh.model == InvalidModel)
                continue;
        }
        if (mesh.materialId == InvalidMaterial && !mesh.material.empty())
            mesh.materialId = m_assets.material(mesh.material);
        bool highlight = false;
        if (anySelected) {
            for (entt::entity e = entity; e != entt::null && !highlight; e = registry.get<Relationship>(e).parent)
                highlight = selected->contains(e);
        }
        m_renderer->addInstance(mesh.model, world.matrix, entt::to_integral(entity), highlight, mesh.materialId);
    }
    for (auto [entity, world, sprite] : registry.view<WorldTransform, SpriteRenderer>().each()) {
        if (sprite.texture == InvalidTexture) {
            if (sprite.sprite.empty())
                continue;
            sprite.texture = m_assets.texture2D(sprite.sprite);
            if (sprite.texture == InvalidTexture)
                continue;
        }
        const AssetCache::SpriteInfo* info = m_assets.spriteInfo(sprite.texture);
        if (!info)
            continue;
        Renderer::SpriteDraw draw;
        draw.texture = sprite.texture;
        draw.world = world.matrix;
        draw.size = sprite.size.x > 0.0f && sprite.size.y > 0.0f
                        ? sprite.size
                        : glm::vec2(static_cast<float>(info->width), static_cast<float>(info->height)) /
                              info->meta.pixelsPerUnit;
        draw.uv = glm::vec4(sprite.flipX ? 1.0f : 0.0f, sprite.flipY ? 1.0f : 0.0f, sprite.flipX ? 0.0f : 1.0f,
                            sprite.flipY ? 0.0f : 1.0f);
        sprite.drawnSize = draw.size;
        draw.color = sprite.color;
        draw.sortOrder = sprite.sortOrder;
        draw.lit = sprite.lit;
        draw.receiveShadows = sprite.receiveShadows;
        draw.entityId = entt::to_integral(entity);
        m_renderer->addSprite(draw);
    }
    // updateAnimators resolved their models and skins; a model without a skin draws as a static one
    for (auto [entity, world, skinned] : registry.view<WorldTransform, SkinnedMeshRenderer>().each()) {
        if (skinned.model == InvalidModel)
            continue;
        bool highlight = false;
        if (anySelected) {
            for (entt::entity e = entity; e != entt::null && !highlight; e = registry.get<Relationship>(e).parent)
                highlight = selected->contains(e);
        }
        if (skinned.skin != InvalidSkin)
            m_renderer->addSkinnedInstance(skinned.skin, world.matrix, entt::to_integral(entity), highlight,
                                           skinned.materialId);
        else
            m_renderer->addInstance(skinned.model, world.matrix, entt::to_integral(entity), highlight,
                                    skinned.materialId);
    }
}

// Edit mode only animates with Preview on; entering Play starts every Animator over.
// An overlay's scene (the Animation Viewer's) always previews: Animators it sets times on
// itself are marked driven, so only the ones playing a controller advance.
// In Play mode the game camera culls and picks the level of detail.
void App::updateAnimators(Scene& scene, float dt)
{
    if (m_playMode != PlayMode::Edit && m_lastPlayMode == PlayMode::Edit)
        resetAnimation(m_scene);
    m_lastPlayMode = m_playMode;
    AnimationTick tick = AnimationTick::Play;
    if (m_playMode == PlayMode::Edit)
        tick = m_animationPreview ? AnimationTick::Preview : AnimationTick::Rest;
    else if (m_playMode == PlayMode::Paused)
        tick = AnimationTick::Hold;
    if (&scene != &m_scene)
        tick = AnimationTick::Preview;
    std::optional<AnimationView> view;
    if (tick == AnimationTick::Play) {
        glm::vec2 size;
        const float aspect = gameViewSize(size) ? size.x / size.y
                                                : static_cast<float>(m_fbWidth) / static_cast<float>(m_fbHeight);
        if (const std::optional<ViewMatrices> camera = scene.gameCameraView(aspect))
            view = AnimationView{camera->viewProj(), camera->proj[1][1]};
    }
    GpuScope scope(m_renderer->profiler(), "Animation");
    updateAnimation(scene, m_assets, *m_renderer, dt, tick, view ? &*view : nullptr);
}

// Sprites and their sizes and borders, which follow hot reloads of the image and its .meta
void App::resolveUiImages(Scene& scene)
{
    scene.registry().view<UIImage>().each([&](UIImage& image) {
        if (image.texture == InvalidTexture && !image.sprite.empty())
            image.texture = m_assets.texture2D(image.sprite);
        const AssetCache::SpriteInfo* info = m_assets.spriteInfo(image.texture);
        image.textureSize = info ? glm::vec2(static_cast<float>(info->width), static_cast<float>(info->height))
                                 : glm::vec2(0.0f);
        image.border = info ? info->meta.border : glm::vec4(0.0f);
    });
}

// Lights point down their local -Z, like cameras
void App::syncRenderLights(const Scene& scene)
{
    const entt::registry& registry = scene.registry();
    m_renderer->clearLights();

    auto suns = registry.view<WorldTransform, DirectionalLight>();
    if (const auto it = suns.begin(); it != suns.end()) {
        const auto& [world, light] = suns.get<WorldTransform, DirectionalLight>(*it);
        m_renderer->setDirectionalLight(glm::vec3(world.matrix[2]), light.color, light.intensity);
    }
    registry.view<WorldTransform, PointLight>().each([&](const WorldTransform& world, const PointLight& light) {
        m_renderer->addPointLight(glm::vec3(world.matrix[3]), light.color, light.intensity, light.range);
    });
    registry.view<WorldTransform, SpotLight>().each([&](const WorldTransform& world, const SpotLight& light) {
        m_renderer->addSpotLight(glm::vec3(world.matrix[3]), -glm::vec3(world.matrix[2]), light.color,
                                 light.intensity, light.range, light.innerDeg, light.outerDeg);
    });
}

// The first enabled Skybox, or the defaults; after syncRenderLights (the sun lights the sky)
void App::syncSkybox(const Scene& scene)
{
    auto skies = scene.registry().view<const Skybox>(entt::exclude<Disabled>);
    const Skybox defaults;
    const Skybox& sky = skies.begin() != skies.end() ? skies.get<const Skybox>(*skies.begin()) : defaults;

    Renderer::Skybox out;
    out.type = sky.type;
    out.zenith = sky.zenithColor;
    out.horizon = sky.horizonColor;
    out.ground = sky.groundColor;
    out.color = sky.color;
    out.tint = sky.tint;
    out.intensity = sky.intensity;
    out.rotationDeg = sky.rotation;
    out.sunSize = sky.sunSize;
    out.reflectionIntensity = sky.reflectionIntensity;
    out.time = static_cast<float>(potato::Time::realtimeSinceStartup());
    const AssetCache::Environment* environment = nullptr;
    if ((sky.type == Renderer::SkyType::Cubemap || sky.type == Renderer::SkyType::Custom) && !sky.texture.empty()) {
        environment = &m_assets.environment(sky.texture);
        out.cubemap = environment->cubemap;
        out.cubemapVersion = environment->version;
    }
    if (sky.type == Renderer::SkyType::Custom && !sky.shader.empty())
        out.shader = resourcePath(sky.shader);

    glm::vec3 ambientSky = sky.ambientSky, ambientGround = sky.ambientGround;
    if (sky.ambientFromSky) {
        const glm::vec3 tint = sky.tint * sky.intensity;
        if (sky.type == Renderer::SkyType::Cubemap && environment && environment->cubemap != 0) {
            ambientSky = environment->skyAmbient * tint;
            ambientGround = environment->groundAmbient * tint;
        } else if (sky.type == Renderer::SkyType::Color) {
            ambientSky = ambientGround = sky.color * sky.intensity;
        } else {
            // The procedural gradient's cosine-weighted average leans towards the zenith
            ambientSky = glm::mix(sky.horizonColor, sky.zenithColor, 0.6f) * tint;
            ambientGround = sky.groundColor * tint;
        }
    }
    m_renderer->setAmbient(ambientSky * sky.ambientIntensity, ambientGround * sky.ambientIntensity);
    m_renderer->setSkybox(std::move(out));
}

// Probes without a loadable cubemap (not baked yet) leave the sky's reflection in place
void App::syncReflectionProbes(const Scene& scene)
{
    m_renderer->clearReflectionProbes();
    auto probes = scene.registry().view<const WorldTransform, const ReflectionProbe>(entt::exclude<Disabled>);
    for (auto [entity, world, probe] : probes.each()) {
        if (probe.texture.empty())
            continue;
        const AssetCache::Environment& environment = m_assets.environment(probe.texture);
        if (environment.cubemap == 0)
            continue;
        Renderer::ReflectionProbe out;
        out.cubemap = environment.cubemap;
        out.version = environment.version;
        out.position = glm::vec3(world.matrix[3]);
        const glm::vec3 center = out.position + probe.boxOffset;
        const glm::vec3 half = glm::abs(probe.boxSize) * 0.5f;
        out.boxMin = center - half;
        out.boxMax = center + half;
        out.blendDistance = probe.blendDistance;
        out.intensity = probe.intensity;
        out.importance = probe.importance;
        out.boxProjection = probe.boxProjection;
        m_renderer->addReflectionProbe(out);
    }
}

// Without a game camera the editor camera stands in
void App::renderToWindow()
{
    const float aspect = static_cast<float>(m_fbWidth) / static_cast<float>(m_fbHeight);
    std::optional<ViewMatrices> view = m_scene.gameCameraView(aspect);
    if (!view) {
        m_camera.setAspect(aspect);
        view = ViewMatrices{m_camera.getView(), m_camera.getProjection()};
    }
    m_renderer->render(*view, nullptr, m_fbWidth, m_fbHeight);

    GpuScope scope(m_renderer->profiler(), "UI");
    const glm::vec2 size(static_cast<float>(m_fbWidth), static_cast<float>(m_fbHeight));
    uiLayoutSystem(m_scene, size);
    m_ui->begin(size);
    m_ui->drawCanvases(m_scene);
    m_ui->end(nullptr, m_fbWidth, m_fbHeight);
}

// Mouse in game pixels: the Game view's image in the editor, else the window
void App::updateInput()
{
    float mouseX = 0.0f, mouseY = 0.0f;
    SDL_GetMouseState(&mouseX, &mouseY);
    const float density = SDL_GetWindowPixelDensity(m_window);
    glm::vec2 position = glm::vec2(mouseX, mouseY) * density;
    bool mouse = true;
    if (m_overlay && m_overlay->visible()) {
        float x, y, w, h;
        mouse = m_overlay->gameViewRect(x, y, w, h);
        if (mouse) {
            position = (glm::vec2(mouseX, mouseY) - glm::vec2(x, y)) * density;
            mouse = m_overlay->gameViewHovered() && mouseX >= x && mouseY >= y && mouseX < x + w && mouseY < y + h;
        }
    }
    m_scene.registry().ctx().get<Input>().update(!m_overlay || m_overlay->gameInput(), mouse, position);
}

// The size the game is shown at, in pixels: the Game view's image in the editor, else the window
bool App::gameViewSize(glm::vec2& size) const
{
    if (m_overlay && m_overlay->visible()) {
        float x, y, w, h;
        if (!m_overlay->gameViewRect(x, y, w, h))
            return false;
        size = glm::floor(glm::vec2(w, h) * SDL_GetWindowPixelDensity(m_window));
    } else {
        size = glm::vec2(static_cast<float>(m_fbWidth), static_cast<float>(m_fbHeight));
    }
    return size.x > 0.0f && size.y > 0.0f;
}

void App::onResize(int width, int height)
{
    if (width <= 0 || height <= 0)
        return;
    m_fbWidth = width;
    m_fbHeight = height;
}

void App::handleEvent(const SDL_Event& event)
{
    if (m_overlay)
        m_overlay->processEvent(event);
    m_scene.registry().ctx().get<Input>().handleEvent(event);
    const bool clickOnUi =
        event.type == SDL_EVENT_MOUSE_BUTTON_DOWN && m_overlay && !m_overlay->editorCameraInput();
    if (!clickOnUi)
        m_controller.handleEvent(event, m_window);

    if (event.type == SDL_EVENT_QUIT) {
        if (!m_overlay || m_overlay->confirmQuit())
            m_running = false;
    } else if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_ESCAPE && !m_overlay) {
        m_running = false;  // the editor uses Escape to cancel things
    }
    else if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED)
        onResize(event.window.data1, event.window.data2);
}

void App::run()
{
    m_running = true;
    Uint64 lastTicks = SDL_GetTicksNS();
    const Settings& settings = m_scene.registry().ctx().get<Settings>();
    while (m_running) {
        // GameSettings::maxFrameRate: wait out the rest of the frame before starting the next
        if (const int maxFps = settings.current().maxFrameRate; maxFps > 0) {
            const Uint64 frame = SDL_NS_PER_SECOND / static_cast<Uint64>(maxFps);
            const Uint64 spent = SDL_GetTicksNS() - lastTicks;
            if (spent < frame)
                SDL_DelayPrecise(frame - spent);
        }
        const Uint64 now = SDL_GetTicksNS();
        const float dt = static_cast<float>(now - lastTicks) * 1e-9f;
        lastTicks = now;
        GpuProfiler& profiler = m_renderer->profiler();
        profiler.beginFrame();
        m_ui->beginFrame();

        SDL_Event event;
        while (SDL_PollEvent(&event))
            handleEvent(event);

        if (m_overlay) {
            m_overlay->update(overlayContext());
            if (m_overlay->quitRequested())
                m_running = false;
        }
        if (m_playMode != PlayMode::Edit && m_timePlayMode == PlayMode::Edit) {
            engineTime::resetForPlay();
            m_scene.registry().ctx().get<Scheduler>().clear();
            m_scene.registry().ctx().get<PhysicsWorld>().reset();
        }
        m_timePlayMode = m_playMode;
        engineTime::beginFrame(dt, m_playMode == PlayMode::Play);
        // Gameplay and its animation follow Time (scaled, clamped); the editor uses real time
        const float gameDt = m_playMode == PlayMode::Edit ? dt : potato::Time::deltaTime();

        // With the editor, WASD only flies while looking (Unity style); otherwise W/E/R pick gizmos
        m_controller.setKeyboardEnabled(!m_overlay || m_controller.isLooking());
        updateInput();
        m_controller.update(dt, m_camera);
        m_renderer->pollShaderChanges();
        if (m_renderer->shaderAutoReload()) {
            m_ui->pollShaderChanges();
            m_assets.pollTextureChanges();
        }

        // UI input first, so gameplay sees pointerOverUi for this frame's clicks
        Input& input = m_scene.registry().ctx().get<Input>();
        updatePlayerInputs(m_scene.registry(), input);
        uiSliderVisualSystem(m_scene);
        input.pointerOverUi = false;
        if (glm::vec2 size; m_playMode == PlayMode::Play && gameViewSize(size)) {
            uiLayoutSystem(m_scene, size);
            uiInputSystem(m_scene, input, dt);
        }
        // Like Unity: Update, then animation, then LateUpdate, which sees this frame's poses
        if (m_playMode == PlayMode::Play)
            updateGameplay(gameDt);
        Scene& scene = activeScene();
        updateAnimators(scene, gameDt);
        if (m_playMode == PlayMode::Play)
            lateUpdateGameplay(gameDt);
        m_scene.registry().ctx().get<EventBus>().flush();
        // A save loaded by a script replaces the scene here, with no hook running
        if (m_playMode != PlayMode::Edit) {
            std::string loadError;
            SaveGames& saves = m_scene.registry().ctx().get<SaveGames>();
            if (saves.hasPendingLoad() && !saves.applyPendingLoad(&loadError))
                std::fprintf(stderr, "Load failed: %s\n", loadError.c_str());
        }
        if (m_playMode != PlayMode::Paused)
            m_uiBars.update(m_scene, dt, m_playMode == PlayMode::Play);

        scene.updateWorldTransforms();
        // Colliders follow the scene between steps, so queries and the debug view see them.
        // Rendering then shows interpolated Rigidbodies (WorldTransform only).
        if (PhysicsWorld* physics = scene.registry().ctx().find<PhysicsWorld>()) {
            const bool simulating = m_playMode == PlayMode::Play;
            physics->syncFrame(scene, simulating);
            if (simulating)
                physics->interpolate(scene, m_fixedAccumulator / potato::Time::fixedDeltaTime());
        }
        resolveUiImages(m_scene);
        {
            GpuScope scope(profiler, "Sync instances");
            syncRenderInstances(scene);
            syncRenderLights(scene);
            syncSkybox(scene);
            syncReflectionProbes(scene);
        }
        // Skinning runs once here, not per view
        m_renderer->beginFrame();
        if (m_overlay && m_overlay->visible()) {
            m_overlay->renderViews(overlayContext());
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            glViewport(0, 0, m_fbWidth, m_fbHeight);
            glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
            glClear(GL_COLOR_BUFFER_BIT);
        } else {
            GpuScope scope(profiler, "Game (fullscreen)");
            renderToWindow();
        }
        if (m_overlay) {
            GpuScope scope(profiler, "Editor UI");
            m_overlay->render();
        }
        profiler.endFrame();
        SDL_GL_SwapWindow(m_window);
    }
}
