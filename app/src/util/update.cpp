#include "util/update.hpp"

#include <borealis.hpp>
#include <cstdio>
#include <fstream>
#include <memory>
#include <sys/stat.h>
#include <vector>

#ifdef __SWITCH__
#include <switch.h>
#endif

#include "anki/api.hpp"
#include "app.hpp"
#include "util/settings.hpp"
#include "util/sync_flow.hpp"

using namespace brls::literals;

namespace update
{
namespace
{

Info current;
std::string selfPath; // "sdmc:/switch/AnkiNX.nro"
bool checkedThisRun = false;

// This run's download: running (polled), ready (the pending update is the
// latest version), and whether a dialog shows it (then it says when it ends).
bool running = false;
bool ready   = false;
uint64_t received = 0, total = 0;
bool dialogShown = false;
int studying     = 0; // reviewers open
bool readyUnsaid = false;

std::string pendingPath() { return selfPath + ".new"; }
std::string versionPath() { return pendingPath() + ".version"; }

// The version of the pending update (written by the backend once the whole
// file was there and checked), empty if none.
std::string pendingVersion()
{
    std::ifstream file(versionPath());
    std::string version;
    std::getline(file, version);
    struct stat st;
    return stat(pendingPath().c_str(), &st) == 0 ? version : std::string();
}

// "0.13.0" > "0.12.9": numeric, per component (as the backend's is_newer).
bool isNewer(const std::string& version, const std::string& than)
{
    auto parse = [](const std::string& v) {
        std::vector<unsigned long> parts;
        size_t i = v.rfind('v', 0) == 0 ? 1 : 0;
        while (parts.size() < 3 && i <= v.size())
        {
            size_t end = v.find_first_of(".-+", i);
            std::string part = v.substr(i, end == std::string::npos ? std::string::npos : end - i);
            parts.push_back(std::strtoul(part.c_str(), nullptr, 10));
            if (end == std::string::npos)
                break;
            i = end + 1;
        }
        return parts;
    };
    return parse(version) > parse(than);
}

// The backend's paths have no device prefix ("/switch/...").
std::string withoutDevice(const std::string& path)
{
    size_t colon = path.find(":/");
    return colon == std::string::npos ? path : path.substr(colon + 1);
}

void store(const anki::json& result)
{
    current.checked = true;
    current.newer   = result.value("newer", false);
    current.latest  = result.value("latest", "");
    current.url     = result["url"].is_string() ? result["url"].get<std::string>() : "";
    current.digest  = result["digest"].is_string() ? result["digest"].get<std::string>() : "";
    current.notes   = result.value("notes", "");
    current.size    = result["size"].is_number() ? result["size"].get<uint64_t>() : 0;
    ready           = current.newer && pendingVersion() == current.latest;
}

std::string megabytes(uint64_t bytes) { return std::to_string((bytes + 512 * 1024) / (1024 * 1024)); }

anki::json status()
{
    try
    {
        return anki::call("update_status");
    }
    catch (const anki::Error& e)
    {
        return { { "done", true }, { "error", e.what() } };
    }
}

// Ready: said now, or after studying (never over a card).
void sayReady()
{
    if (studying > 0)
    {
        readyUnsaid = true;
        return;
    }
    readyUnsaid = false;
    app::notify(brls::getStr("ankinx/update/ready", current.latest));
}

// Follow the download until it ends (status needs no lock in the backend).
void poll()
{
    brls::delay(1000, [] {
        anki::json s = status();
        received = s.value("received", (uint64_t)0);
        total    = s.value("total", (uint64_t)0);
        if (!s.value("done", false))
            return poll();
        if (!running)
            return; // its dialog saw it first, and said so
        running           = false;
        std::string error = s["error"].is_string() ? s["error"].get<std::string>() : "";
        if (!error.empty())
        {
            // (tried again at the next launch, from where it stopped)
            brls::Logger::warning("update: download stopped: {}", error);
            return;
        }
        ready = true;
        if (!dialogShown)
            sayReady();
    });
}

// Start downloading the latest version (or go on with the one running).
bool startDownload(std::string* error)
{
    try
    {
        anki::call("download_update", { { "url", current.url },
                                        { "path", withoutDevice(pendingPath()) },
                                        { "version", current.latest },
                                        { "size", current.size },
                                        { "digest", current.digest } });
    }
    catch (const anki::Error& e)
    {
        if (error)
            *error = e.what();
        return false;
    }
    if (!running)
    {
        running  = true;
        received = 0;
        total    = current.size;
        poll();
    }
    return true;
}

bool downloadable() { return current.newer && canInstall() && !current.url.empty(); }

// The progress dialog over the download; it says how it ended.
void watch(brls::Dialog* dialog, brls::Label* label, std::shared_ptr<bool> open)
{
    brls::delay(400, [dialog, label, open] {
        if (!*open)
            return;
        anki::json s = status();
        if (!s.value("done", false))
        {
            uint64_t got     = s.value("received", (uint64_t)0);
            uint64_t all     = s.value("total", (uint64_t)0);
            std::string text = brls::getStr("ankinx/update/downloading", current.latest);
            if (all > 0)
                text += "\n\n" + std::to_string(got * 100 / all) + "%  (" + megabytes(got) + " / " + megabytes(all) +
                        " MB)";
            label->setText(text);
            return watch(dialog, label, open);
        }
        *open             = false;
        dialogShown       = false;
        std::string error = s["error"].is_string() ? s["error"].get<std::string>() : "";
        running           = false;
        ready             = error.empty();
        dialog->close([error] {
            sync_flow::showMessage(error.empty() ? brls::getStr("ankinx/update/downloaded", current.latest)
                                                 : "ankinx/update/failed"_i18n + "\n\n" + error);
        });
    });
}

void showDownload()
{
    brls::Label* label = nullptr;
    auto* dialog       = sync_flow::waitDialog(brls::getStr("ankinx/update/downloading", current.latest), &label);
    dialog->open();
    dialogShown = true;
    watch(dialog, label, std::make_shared<bool>(true));
}

void download()
{
    std::string error;
    if (!startDownload(&error))
    {
        sync_flow::showMessage("ankinx/update/failed"_i18n + "\n\n" + error);
        return;
    }
    showDownload();
}

} // namespace

void setSelfPath(const std::string& path) { selfPath = path; }

const Info& info() { return current; }

bool canInstall()
{
#ifdef __SWITCH__
    return selfPath.size() > 4 && selfPath.compare(selfPath.size() - 4, 4, ".nro") == 0;
#else
    return false;
#endif
}

bool automatic() { return settings::get("auto_update") != false; }

void setAutomatic(bool on)
{
    settings::set("auto_update", on);
    if (on && downloadable() && !ready)
        startDownload(nullptr);
}

void checkInBackground(std::function<void()> onResult)
{
    if (checkedThisRun || settings::get("check_updates") == false)
        return;
    checkedThisRun = true;
    brls::async([onResult] {
        anki::json result;
        try
        {
            result = anki::call("check_update");
        }
        catch (const anki::Error&)
        {
            return; // offline: try again next time the app opens
        }
        brls::sync([result, onResult] {
            store(result);
            if (current.newer && !ready)
            {
                if (automatic() && downloadable())
                    startDownload(nullptr);
                else
                    app::notify(brls::getStr("ankinx/update/available", current.latest));
            }
            if (onResult)
                onResult();
        });
    });
}

void checkNow(std::function<void()> onResult)
{
    sync_flow::blocking(
        "ankinx/update/checking"_i18n, [] { return anki::call("check_update"); },
        [onResult](const anki::json* result, const anki::Error* error) {
            if (error)
            {
                sync_flow::showMessage("ankinx/update/check_failed"_i18n + "\n\n" + error->what());
                return;
            }
            store(*result);
            if (onResult)
                onResult();
            if (current.newer)
                offer();
            else
                sync_flow::showMessage(brls::getStr("ankinx/update/up_to_date", ANKINX_VERSION));
        });
}

void offer()
{
    if (!current.newer)
        return;
    if (ready)
    {
        sync_flow::showMessage(brls::getStr("ankinx/update/downloaded", current.latest));
        return;
    }
    if (running)
    {
        showDownload();
        return;
    }
    if (!downloadable())
    {
        // The desktop preview, or a release without the .nro.
        sync_flow::showMessage(brls::getStr("ankinx/update/manual", current.latest) +
                               "\n\ngithub.com/lukasheber/AnkiNX");
        return;
    }
    std::string text = brls::getStr("ankinx/update/confirm", current.latest, megabytes(current.size));
    auto* dialog     = new brls::Dialog(text);
    dialog->addButton("hints/cancel"_i18n, [] {});
    dialog->addButton("ankinx/update/download"_i18n, [] { brls::sync([] { download(); }); });
    dialog->open();
}

std::string statusText()
{
    if (!current.checked)
        return std::string();
    if (!current.newer)
        return "ankinx/update/latest"_i18n;
    if (ready)
        return brls::getStr("ankinx/update/ready_short", current.latest);
    if (running)
        return brls::getStr("ankinx/update/downloading_short", current.latest,
                            std::to_string(total > 0 ? received * 100 / total : 0));
    return brls::getStr("ankinx/update/available_short", current.latest);
}

void setStudying(bool on)
{
    studying += on ? 1 : -1;
    if (studying < 0)
        studying = 0;
    try
    {
        anki::call("update_pause", { { "paused", studying > 0 } });
    }
    catch (const anki::Error&)
    {
    }
    if (studying == 0 && readyUnsaid)
        sayReady();
}

void applyPending()
{
    if (!canInstall())
        return;
    std::string fresh   = pendingPath();
    std::string version = pendingVersion();
    struct stat st;
    if (stat(fresh.c_str(), &st) != 0)
        return;
    std::remove(versionPath().c_str());
    // Only a checked download of a newer version (not one left from before
    // this build was installed by hand, nor one of unknown version).
    if (version.empty() || !isNewer(version, ANKINX_VERSION))
    {
        std::remove(fresh.c_str());
        return;
    }
#ifdef __SWITCH__
    // The running .nro stays open while its romfs is mounted.
    romfsExit();
#endif
    // Keep the old .nro until the new one is in place.
    std::string old = selfPath + ".old";
    std::remove(old.c_str());
    if (std::rename(selfPath.c_str(), old.c_str()) != 0)
        return;
    if (std::rename(fresh.c_str(), selfPath.c_str()) != 0)
    {
        std::rename(old.c_str(), selfPath.c_str());
        return;
    }
    std::remove(old.c_str());
}

} // namespace update
