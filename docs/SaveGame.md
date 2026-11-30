# Saving

Two stores, both in the user's data folder (`userDataDir()`):

- **`Prefs`**: small values like volume, best score or the last slot, similar to Unity's
  PlayerPrefs. One JSON file, `prefs.json`.
- **`SaveGames`**: save slots. Each slot holds the whole scene, written by the scene
  serializer, plus a few strings of your own. One file per slot: `saves/<slot>.save`.

The folder comes from `SDL_GetPrefPath("Potato", <ProjectConfig::name>)`:

| OS | Folder |
| --- | --- |
| Linux | `~/.local/share/Potato/<name>/` |
| Windows | `%APPDATA%\Potato\<name>\` |
| macOS | `~/Library/Application Support/Potato/<name>/` |

Both stores also work in Play mode in the editor and write the same files. Stop restores
the scene but leaves the files alone.

## Prefs

```cpp
Prefs::setInt("bestScore", score);
Prefs::setFloat("volume", 0.8f);
Prefs::setBool("invertY", true);
Prefs::setString("lastSlot", "slot1");

const float volume = Prefs::getFloat("volume", 1.0f);  // 1.0 if never set
```

- If a key is missing, or holds another kind of value, a get returns the fallback.
  Ints and floats read as each other.
- `hasKey`, `deleteKey` and `deleteAll` also exist.
- The file is read on first use. It is written when the game quits, and by
  `Prefs::save()`. Call `save()` after changes that must survive a crash, such as a
  settings menu's Apply.
- `save()` only writes when something changed. Every write goes to a `.tmp` file first,
  then replaces the old file. A crash mid-write leaves the old file intact.

## Save slots

```cpp
struct QuickSave
{
    std::string slot = "quick";

    void onUpdate(ScriptContext& ctx)
    {
        if (ctx.action("QuickSave").wasPressedThisFrame())
            ctx.saves().save(slot, {{"level", "Caves"}});
        if (ctx.action("QuickLoad").wasPressedThisFrame() && ctx.saves().exists(slot))
            ctx.saves().load(slot);  // the scene is replaced at the end of this frame
    }
    static void fields(ComponentInfo& info) { info.field<&QuickSave::slot>("slot"); }
};
REGISTER_SCRIPT(QuickSave);
```

| Call | Does |
| --- | --- |
| `save(slot, meta = {}, &error)` | Writes the scene now. `meta` is a `SaveMeta` (string to string) for a load menu |
| `load(slot, &error)` | Reads and checks the slot now, then queues it. Returns false, and queues nothing, if the slot is missing or broken |
| `exists(slot)`, `remove(slot)` | Whether the slot has a file; deletes it |
| `info(slot)` | `SaveInfo`: `slot`, `scene` (path when saved), `time` (Unix seconds), `meta` |
| `list()` | Every readable slot, newest first |
| `hasPendingLoad()`, `cancelPendingLoad()` | The queued load |

Slot names are 1 to 64 letters, digits, `-` or `_`. Other names fail, so a name can't
point outside the saves folder.

### When a load happens

`load()` doesn't replace the scene immediately, because the calling script is mid-hook.
App applies the load at the end of the frame, after LateUpdate and the event flush. Then
it clears the event queue and resets physics. The scene renders from the save the same
frame.

### What a save keeps

A save keeps everything a scene file holds:

- every saved component field, which is every field the inspector shows, script fields
  included
- the hierarchy
- the object uuids, so entity references between objects still work after a load

A save does **not** keep:

- private script members that aren't registered in `fields()`
- Rigidbody velocities and sleep state
- animation times and Animator state
- queued events and `ctx.defer` work

Loading rebuilds the scene from the save. Every script gets `onDestroy`, then `onCreate`
and `onStart` again with its saved fields. If `onStart` resets a value that must persist,
register that value as a field, or read it back in `onStart`.

`scene.path()` doesn't change on a load. The path at save time is in `info(slot).scene`.

### File format

```json
{ "version": 1, "time": 1764500000, "scene": "assets/Scenes/Main.scene",
  "meta": { "level": "Caves" },
  "state": { "version": 2, "entities": [ ... ] } }
```

`state` is a scene file (see [Scripting.md](Scripting.md)). The engine refuses saves with
a newer `version` than it knows.
