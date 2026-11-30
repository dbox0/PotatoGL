#pragma once

#include <string>
#include <string_view>

// Small values that outlive the game, like Unity's PlayerPrefs: volume, best score, the
// last save slot. Stored as JSON in userDataDir()/prefs.json, read on first use and written
// by save() and when the game quits. Whole game states belong in SaveGames.
//
//   Prefs::setInt("bestScore", score);
//   const float volume = Prefs::getFloat("volume", 0.8f);
//
// A get of a missing key, or of a key holding another kind of value, returns the
// fallback. Ints and floats read as each other. Keys are case sensitive.
class Prefs
{
public:
    static void setInt(std::string_view key, int value);
    static void setFloat(std::string_view key, float value);
    static void setBool(std::string_view key, bool value);
    static void setString(std::string_view key, std::string_view value);

    static int getInt(std::string_view key, int fallback = 0);
    static float getFloat(std::string_view key, float fallback = 0.0f);
    static bool getBool(std::string_view key, bool fallback = false);
    static std::string getString(std::string_view key, std::string_view fallback = {});

    static bool hasKey(std::string_view key);
    static void deleteKey(std::string_view key);
    static void deleteAll();

    // Writes the file if anything changed since the last save or load. False if the write
    // failed; the values stay and the next save tries again.
    static bool save(std::string* error = nullptr);
    // Drops unsaved changes; the next call reads the file again (from the current userDataDir)
    static void reload();
    static std::string path();
};
