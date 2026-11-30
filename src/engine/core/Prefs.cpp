#include "Prefs.h"

#include "engine/core/Paths.h"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cmath>
#include <cstdio>

using json = nlohmann::ordered_json;

namespace
{
struct PrefsState
{
    json values = json::object();
    bool loaded = false;
    bool dirty = false;
};

PrefsState& state()
{
    static PrefsState s;
    return s;
}

json& values()
{
    PrefsState& s = state();
    if (!s.loaded) {
        s.loaded = true;
        s.dirty = false;
        s.values = json::object();
        std::string text;
        if (readFile(Prefs::path(), text)) {
            json parsed = json::parse(text, nullptr, false);
            if (parsed.is_object())
                s.values = std::move(parsed);
            else
                std::fprintf(stderr, "Prefs: %s isn't a JSON object, starting empty\n", Prefs::path().c_str());
        }
    }
    return s.values;
}

void set(std::string_view key, json value)
{
    json& v = values()[std::string(key)];
    if (v != value) {
        v = std::move(value);
        state().dirty = true;
    }
}

// Shortest decimal that round-trips the float, so 0.8f is written as 0.8
double shortest(float f)
{
    if (!std::isfinite(f))
        return 0.0;
    char buffer[32];
    const auto end = std::to_chars(buffer, buffer + sizeof(buffer), f).ptr;
    double d = 0.0;
    std::from_chars(buffer, end, d);
    return d;
}

const json* find(std::string_view key)
{
    const json& v = values();
    const auto it = v.find(std::string(key));
    return it == v.end() ? nullptr : &*it;
}
}  // namespace

void Prefs::setInt(std::string_view key, int value)               { set(key, value); }
void Prefs::setFloat(std::string_view key, float value)           { set(key, shortest(value)); }
void Prefs::setBool(std::string_view key, bool value)             { set(key, value); }
void Prefs::setString(std::string_view key, std::string_view value) { set(key, std::string(value)); }

int Prefs::getInt(std::string_view key, int fallback)
{
    const json* v = find(key);
    if (v && v->is_number_integer())
        return v->get<int>();
    if (v && v->is_number_float())
        return static_cast<int>(v->get<double>());
    return fallback;
}

float Prefs::getFloat(std::string_view key, float fallback)
{
    const json* v = find(key);
    return v && v->is_number() ? v->get<float>() : fallback;
}

bool Prefs::getBool(std::string_view key, bool fallback)
{
    const json* v = find(key);
    return v && v->is_boolean() ? v->get<bool>() : fallback;
}

std::string Prefs::getString(std::string_view key, std::string_view fallback)
{
    const json* v = find(key);
    return v && v->is_string() ? v->get<std::string>() : std::string(fallback);
}

bool Prefs::hasKey(std::string_view key)
{
    return find(key) != nullptr;
}

void Prefs::deleteKey(std::string_view key)
{
    if (values().erase(std::string(key)) > 0)
        state().dirty = true;
}

void Prefs::deleteAll()
{
    if (!values().empty()) {
        values() = json::object();
        state().dirty = true;
    }
}

bool Prefs::save(std::string* error)
{
    PrefsState& s = state();
    if (!s.loaded || !s.dirty)
        return true;
    if (!writeFileAtomic(path(), s.values.dump(2) + "\n", error))
        return false;
    s.dirty = false;
    return true;
}

void Prefs::reload()
{
    PrefsState& s = state();
    s.loaded = false;
    s.dirty = false;
    s.values = json::object();
}

std::string Prefs::path()
{
    return userDataDir() + "prefs.json";
}
