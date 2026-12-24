#include "util/settings.hpp"

#include <algorithm>
#include <borealis.hpp>
#include <cstdio>
#include <fstream>
#include <iterator>

#include "anki/api.hpp"

namespace settings
{
namespace
{

std::string path() { return anki::dataDir() + "/settings.json"; }

anki::json& values()
{
    static anki::json loaded = [] {
        // (the new one, if the console went off while it was taking its place)
        for (const std::string& name : { path(), path() + ".new" })
        {
            std::ifstream file(name);
            anki::json v = anki::json::parse(file, nullptr, false);
            if (v.is_object())
                return v;
        }
        return anki::json::object();
    }();
    return loaded;
}

// The settings that go with a collection (its decks, its account): each
// profile has its own. The first profile's are with the others, where they
// all were before there were profiles; the rest are in "profiles", by id.
const char* const PER_PROFILE[] = { "sync_server",         "zoom",                  "forest_excluded", "forest_start",
                                    "forest_keep_earlier", "forest_keep_suspended", "kana_card_types", "shared_presets" };
std::string profile;

bool perProfile(const std::string& key)
{
    return !profile.empty() && std::find(std::begin(PER_PROFILE), std::end(PER_PROFILE), key) != std::end(PER_PROFILE);
}

// Where `key` is read from.
const anki::json& in(const std::string& key)
{
    static const anki::json none = anki::json::object();
    if (!perProfile(key))
        return values();
    auto all = values().find("profiles");
    if (all == values().end() || !all->is_object())
        return none;
    auto mine = all->find(profile);
    return mine != all->end() && mine->is_object() ? *mine : none;
}

// The value of `key`, or `fallback` when there is none or it isn't of that kind
// (a file changed by hand, or by another version): read with json::value, it
// would close the app as it opens, each time.
template <class T> T read(const std::string& key, T fallback)
{
    const anki::json& from = in(key);
    auto found             = from.find(key);
    if (found == from.end())
        return fallback;
    try
    {
        return found->get<T>();
    }
    catch (const anki::json::exception&)
    {
        return fallback;
    }
}

// Where `key` is written.
anki::json& slot(const std::string& key)
{
    if (!perProfile(key))
        return values()[key];
    anki::json& all = values()["profiles"];
    if (!all.is_object())
        all = anki::json::object();
    anki::json& mine = all[profile];
    if (!mine.is_object())
        mine = anki::json::object();
    return mine[key];
}

// Written beside the file, then put in its place: the console can go off at
// any moment, and a file cut short would lose every setting.
void save()
{
    std::string fresh = path() + ".new";
    std::ofstream file(fresh, std::ios::trunc);
    file << values().dump(2);
    file.close();
    if (!file || std::rename(fresh.c_str(), path().c_str()) != 0)
        brls::Logger::error("settings: cannot write {}", path());
}

} // namespace

void setProfile(const std::string& id) { profile = id; }

void forgetProfile(const std::string& id)
{
    auto all = values().find("profiles");
    if (id.empty() || all == values().end() || !all->is_object() || !all->erase(id))
        return;
    save();
}

bool autoSync() { return read("auto_sync", true); }

void setAutoSync(bool enabled)
{
    values()["auto_sync"] = enabled;
    save();
}

bool cardScripts() { return read("card_scripts", true); }

float tvCardScale() { return read("tv_card_scale", 1.25f); }

void setCardScripts(bool enabled)
{
    values()["card_scripts"] = enabled;
    save();
}

std::string theme()
{
    std::string value = read("theme", std::string("system"));
    return value == "light" || value == "dark" ? value : "system";
}

namespace
{
// The console's own theme (read before applyTheme sets borealis'), and the
// one the app opened with.
brls::ThemeVariant consoleTheme;
brls::ThemeVariant themeAtStart;

brls::ThemeVariant chosenVariant()
{
    std::string value = theme();
    return value == "light" ? brls::ThemeVariant::LIGHT : value == "dark" ? brls::ThemeVariant::DARK : consoleTheme;
}
} // namespace

void setTheme(const std::string& value)
{
    values()["theme"] = value;
    save();
}

// (by the theme it gives: Dark on a dark console changes nothing)
bool themeChangePending()
{
    return chosenVariant() != themeAtStart;
}

void applyTheme()
{
    consoleTheme = brls::Application::getPlatform()->getThemeVariant();
    themeAtStart = chosenVariant();
    brls::Application::getPlatform()->setThemeVariant(themeAtStart);
}

std::string forest()
{
    return read("forest", std::string());
}

void setForest(const std::string& scenery)
{
    values()["forest"] = scenery;
    save();
}

std::vector<int64_t> forestExcluded()
{
    std::vector<int64_t> out;
    const anki::json& value = in("forest_excluded").value("forest_excluded", anki::json::array());
    if (value.is_array())
        for (const auto& id : value)
            if (id.is_number_integer())
                out.push_back(id.get<int64_t>());
    return out;
}

void setForestExcluded(const std::vector<int64_t>& decks)
{
    slot("forest_excluded") = decks;
    save();
}

// Card types typed in hiragana: "<note type id>:<card type ord>".
namespace
{
std::string kanaKey(int64_t notetype, int ord) { return std::to_string(notetype) + ":" + std::to_string(ord); }
} // namespace

bool kanaCardType(int64_t notetype, int ord)
{
    const anki::json& value = in("kana_card_types").value("kana_card_types", anki::json::array());
    if (!value.is_array())
        return false;
    std::string key = kanaKey(notetype, ord);
    for (const auto& entry : value)
        if (entry.is_string() && entry.get<std::string>() == key)
            return true;
    return false;
}

void setKanaCardType(int64_t notetype, int ord, bool on)
{
    anki::json value = in("kana_card_types").value("kana_card_types", anki::json::array());
    if (!value.is_array())
        value = anki::json::array();
    std::string key = kanaKey(notetype, ord);
    anki::json kept = anki::json::array();
    for (const auto& entry : value)
        if (entry.is_string() && entry.get<std::string>() != key)
            kept.push_back(entry);
    if (on)
        kept.push_back(key);
    slot("kana_card_types") = kept;
    save();
}

std::string forestStart()
{
    return read("forest_start", std::string());
}

bool forestKeepEarlier() { return read("forest_keep_earlier", false); }

bool forestKeepSuspended() { return read("forest_keep_suspended", true); }

std::string forestCity()
{
    return read("forest_city", std::string());
}

std::string forestNature()
{
    std::string level = read("forest_nature", std::string());
    return level == "wild" || level == "merciless" ? level : "peaceful";
}

anki::json forestNatureCustom()
{
    anki::json value = values().value("forest_nature_custom", anki::json());
    return value.is_object() ? value : anki::json::object();
}

anki::json get(const std::string& key) { return in(key).contains(key) ? in(key)[key] : anki::json(); }

void set(const std::string& key, anki::json value)
{
    slot(key) = std::move(value);
    save();
}

} // namespace settings
