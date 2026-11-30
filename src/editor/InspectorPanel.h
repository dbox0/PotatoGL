#pragma once

#include "engine/assets/AssetTypes.h"
#include "engine/reflect/ComponentRegistry.h"

#include <entt/entity/entity.hpp>

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

class AssetCache;
class EditHistory;
class Scene;
class ThumbnailCache;

// Shows the selected objects' components, or the selected Project asset when no object is
// selected. With several objects selected it shows the components they all have whose
// fields all match, and edits, adds and removes apply to every one of them. Materials are edited here and saved as soon as a widget is let go.
class InspectorPanel
{
public:
    // Asked for by buttons in the inspector; the editor carries them out
    struct Requests
    {
        std::string ping;         // show this asset in the Project view
        std::string openScene;
        std::string openPrefab;
        std::string instantiate;  // model or prefab
        bool editCanvas = false;  // show the Canvas editor
        std::string openAnimator;  // an .animgraph for the Animator window
        std::string openInputActions;  // an .inputactions for the Input Actions window
        struct Viewer
        {
            std::string model;
            std::string material;
            std::string clip;
        };
        std::optional<Viewer> openAnimationViewer;
        bool refreshProject = false;  // files were written; rescan the Project view
        std::vector<entt::entity> bakeProbes;  // Reflection Probes to bake
        std::vector<std::string> errors;
    };

private:
    // Applied after drawing so no widget is holding a pointer into a removed component
    const ComponentInfo* m_pendingAdd = nullptr;
    const ComponentInfo* m_pendingRemove = nullptr;
    // Value when the active widget was grabbed; the edit is recorded when it's let go
    std::optional<FieldValue> m_editStart;
    EditHistory* m_history = nullptr;  // valid during draw()
    AssetCache* m_assets = nullptr;    // valid during draw()
    const ComponentRegistry* m_components = nullptr;  // valid during draw()
    Scene* m_scene = nullptr;                         // valid during draw()
    std::vector<entt::entity> m_targets;              // selected objects, active last; valid during draw()
    // For the component being drawn: clips embedded in its model, joints of its skeleton
    std::vector<std::string> m_embeddedClips;
    std::vector<std::string> m_jointNames;

    char m_pickerFilter[128] = {};
    char m_addFilter[128] = {};
    char m_mixedName[256] = {};  // the header's name box while objects with different names are selected
    bool m_mixedNameEditing = false;
    bool m_tagsAndLayersOpen = false;
    char m_newTag[128] = {};
    std::vector<std::string> m_pickerItems;
    std::string m_unsavedMaterial;  // edited, saved once no widget is active
    std::string m_textRef;          // file whose text preview is cached
    std::string m_text;
    Requests m_requests;

    bool drawField(const FieldInfo& field, void* data);
    bool sharedByAll(const ComponentInfo& info) const;
    bool fieldsMatch(const ComponentInfo& info) const;
    // Copies field's value from the active object's component to the other targets'
    void propagate(const ComponentInfo& info, const FieldInfo& field, const FieldValue& value);
    // Already applied: field went from before to after on every target
    void pushFieldEdit(const ComponentInfo& info, const FieldInfo& field, const FieldValue& before,
                       const FieldValue& after);
    bool entitySlot(const char* label, entt::entity& value);
    // One field of the active object's component, with undo; the other targets follow
    void drawFieldRow(const ComponentInfo& info, const FieldInfo& field, void* data);
    // Sets value on every target, each with its own undo value
    void setOnAll(const ComponentInfo& info, const FieldInfo& field, const FieldValue& value);
    void drawHeader(const ComponentRegistry& components);
    void drawTagsAndLayers();
    void drawComponent(const ComponentInfo& info, Scene& scene, entt::entity e);
    void drawAnchorPresets(const ComponentInfo& info, Scene& scene, entt::entity e);
    void drawAddMenu(const char* button, bool scripts, const ComponentRegistry& components);
    void drawAsset(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails);
    void drawMaterial(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails);
    void drawModel(const std::string& ref, AssetCache& assets, ThumbnailCache& thumbnails);
    void saveMaterial(AssetCache& assets);

public:
    // Object field and material map widget: shows the asset's name, takes drops from the
    // Project view, and has a picker listing every asset of kind (and extra). True when value changed.
    bool assetSlot(const char* label, AssetKind kind, std::string& value, const std::vector<std::string>& extra = {});

    // selection: the selected objects, the active one last.
    // asset: the Project view's selection, shown when no object is selected.
    void draw(Scene& scene, const ComponentRegistry& components, const std::vector<entt::entity>& selection,
              EditHistory& history, AssetCache& assets, ThumbnailCache& thumbnails, const std::string& asset);
    Requests takeRequests();
    void openTagsAndLayers() { m_tagsAndLayersOpen = true; }
};
