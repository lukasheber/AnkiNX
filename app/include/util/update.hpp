#pragma once

#include <cstdint>
#include <functional>
#include <string>

// Updates from the project's GitHub releases: a check when the app opens
// (Settings > About can turn it off). A newer version is downloaded in the
// background (unless Settings turns that off: then on request), next to the
// running .nro, which it replaces when the app exits. The download holds
// while the reviewer is open and resumes where it stopped (src/update.rs).
namespace update
{

struct Info
{
    bool checked = false; // a check has answered
    bool newer   = false; // the latest release is newer than this build
    std::string latest;   // "0.4.0"
    std::string url;      // the .nro asset (empty if the release has none)
    std::string digest;   // "sha256:..." (empty if GitHub gave none)
    std::string notes;    // release notes (Markdown)
    uint64_t size = 0;
};

// Where the running .nro is (argv[0] from hbmenu), for the download.
void setSelfPath(const std::string& path);

const Info& info();

// Whether a download can be installed here (on the Switch, path known).
bool canInstall();

// Settings > About: download and install updates without asking (on unless
// turned off).
bool automatic();
void setAutomatic(bool on);

// Once per run, if enabled: check in the background; a newer version is
// downloaded (automatic) or notified. `onResult` runs on the UI thread after
// a check.
void checkInBackground(std::function<void()> onResult = nullptr);

// Settings > About: check now (with a wait dialog), then offer it.
void checkNow(std::function<void()> onResult);

// Ask to download the newer version, download it with progress (or show the
// one already downloading), and say it will be installed on exit.
void offer();

// What Settings > About shows: up to date, available, downloading, or
// installed on exit.
std::string statusText();

// The reviewer is open (true) or closed: the download holds meanwhile, and
// says it is ready only afterwards.
void setStudying(bool studying);

// At exit, after the backend has shut down: replace the .nro with a
// finished download of a newer version, if there is one.
void applyPending();

} // namespace update
