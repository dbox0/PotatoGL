#pragma once

#include "editor/EditHistory.h"

#include "engine/anim/AnimGraph.h"

#include <glm/glm.hpp>

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class AssetCache;
class ComponentRegistry;
class Scene;
struct Animator;
struct ImDrawList;
struct SkeletonData;

// Unity-style Animator window for one Animator Controller (.animgraph): the parameters and
// layers on the left, the selected layer's state machine in the middle, the selected state
// or transition on the right.
//
// Graph: right click the background to create states (empty, from a clip, blend tree),
// right click a state for Make Transition / Set as Layer Default / Delete; drop .anim files
// to make states. Drag states to move them, middle drag (or Alt + drag) pans, the wheel
// zooms, F frames everything, Del deletes the selection. Ctrl+Z / Ctrl+Y undo in its own
// history.
//
// Every change goes to the AssetCache at once, so Animators using the controller follow
// live (in Play mode and Preview too); the file is written when the edit is let go.
//
// Live: given an Animator playing this controller (the selected object's, or the Animation
// Viewer's actor), the window shows its current states and transitions, and the
// parameter fields edit its values instead of the defaults.
class AnimatorPanel
{
public:
    struct Requests
    {
        // Preview the controller in the Animation Viewer (on its model), or open a clip there
        std::optional<std::string> previewInViewer;
        std::optional<std::pair<std::string, std::string>> openClip;  // model, clip
        std::string ping;  // show this asset in the Project view
        std::vector<std::string> errors;
    };

private:
    std::string m_ref;  // the open .animgraph; empty: none
    AnimGraph m_graph;
    AnimGraph m_committed;       // as the file has it
    std::string m_appliedText;   // m_graph as last handed to the AssetCache
    bool m_pendingCommit = false;
    std::string m_editName;      // names the next history step
    EditHistory m_history;
    AssetCache* m_assets = nullptr;              // valid during draw()
    const ComponentRegistry* m_components = nullptr;  // valid during draw()
    Scene* m_scene = nullptr;                    // valid during draw()

    // From the graph's model
    std::string m_skeletonModel;
    std::shared_ptr<const SkeletonData> m_skeleton;
    std::vector<std::string> m_clips;  // the model's own, then .anim files for its skeleton
    bool m_clipsDirty = true;

    bool m_open = false;
    bool m_focusRequested = false;
    bool m_focused = false;
    int m_layer = 0;

    enum class Selected
    {
        None,
        State,
        Transition,
        Entry,
        AnyState,
    };
    Selected m_selected = Selected::None;
    int m_selection = -1;  // state or transition index

    // Graph view
    glm::vec2 m_scroll{300.0f, 150.0f};  // graph origin in view pixels before zoom
    float m_zoom = 1.0f;
    glm::vec2 m_viewPos{0.0f};
    glm::vec2 m_viewSize{0.0f};
    bool m_frameRequested = false;
    int m_dragNode = -3;  // state index, -1 Entry, -2 Any State, -3 none
    glm::vec2 m_dragOffset{0.0f};
    bool m_panning = false;
    int m_linkFrom = -3;  // making a transition from: state index or -2 Any State; -3 none
    glm::vec2 m_contextPos{0.0f};  // graph position of the background context menu
    int m_contextNode = -3;
    char m_clipFilter[64] = {};

    // Live
    Animator* m_live = nullptr;
    std::string m_liveName;

    Requests m_requests;

    void reloadClips();
    AnimLayer* layer();
    void select(Selected kind, int index);
    void edit(std::string name) { m_editName = std::move(name); }
    void endFrame();
    void writeFile();
    void apply();

    glm::vec2 toView(glm::vec2 graph) const { return m_viewPos + (graph + m_scroll) * m_zoom; }
    glm::vec2 toGraph(glm::vec2 view) const { return (view - m_viewPos) / m_zoom - m_scroll; }
    glm::vec2 nodeSize() const;
    glm::vec2 nodePosition(int node) const;  // centre, graph space
    int nodeAt(glm::vec2 view) const;
    int transitionAt(glm::vec2 view) const;
    void frameAll();

    void drawToolbar();
    void drawParameters();
    void drawLayers();
    void drawMaskPopup(AnimLayer& layer);
    void drawGraph();
    void drawGraphContextMenu();
    void drawInspector();
    void drawStateInspector(AnimState& state, int index);
    void drawBlendTree(AnimState& state);
    void drawTransitionInspector(AnimTransition& transition);
    void drawConditions(AnimTransition& transition);
    bool clipCombo(const char* label, std::string& clip);
    bool paramCombo(const char* label, std::string& param, bool floatsOnly);
    void deleteSelection();
    int addState(const std::string& name, glm::vec2 position);
    void handleShortcuts();

public:
    AnimatorPanel();
    ~AnimatorPanel();
    AnimatorPanel(const AnimatorPanel&) = delete;
    AnimatorPanel& operator=(const AnimatorPanel&) = delete;

    // Loads ref (an .animgraph) and shows the window; false (with error) if it can't be read
    bool open(AssetCache& assets, const std::string& ref, std::string* error = nullptr);
    void close();
    const std::string& ref() const { return m_ref; }
    bool& visible() { return m_open; }
    void focus() { m_open = m_focusRequested = true; }
    bool focused() const { return m_focused; }

    // window: the ImGui window name ("Animator", or another id for the Animation Viewer's dock).
    // live: an Animator playing this controller, or nullptr; liveName says whose.
    void draw(const char* window, AssetCache& assets, const ComponentRegistry& components, Scene& scene,
              Animator* live, const std::string& liveName);
    Requests takeRequests() { return std::exchange(m_requests, {}); }

    // Assets moved or deleted in the Project view
    void onAssetMoved(const std::string& from, const std::string& to);
    void onAssetDeleted(const std::string& ref);
    void refreshClips() { m_clipsDirty = true; }

    // A new controller for model (may be empty) in dir; returns its ref
    static std::optional<std::string> createAsset(const std::string& dirRef, const std::string& model,
                                                  std::string* error);
};
