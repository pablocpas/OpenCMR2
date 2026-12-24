// System services on SDL3: see port/sys.h.

#include "platform/platform.h"
#include "platform/testing.h"
#include "port/sys.h"
#include "port/gfx.h"
#include "port/input.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include <atomic>
#include <filesystem>
#include <mutex>
#ifdef __ANDROID__
#include <jni.h>
#endif
#include <map>
#include <sstream>
#include <set>
#include <string>
#include <vector>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#include "opencmr2_icon.h"
#endif

namespace {

SDL_Window *s_window;
std::string s_dataDir;     // game data, read only (ends with '/')
std::string s_userDir;     // saves, settings, logs (ends with '/')
std::string s_commandLine;
std::map<std::string, std::string> s_settings;  // "section.key" -> value
FILE *s_logFile;
const PlatformTestClock *s_testClock;
const PlatformTestDialogs *s_testDialogs;
bool s_setupCanceled;
std::string s_lastMissingFile;  // game path of the last file that could not be read

FILE *OpenHostFile(const char *path, const char *mode)
{
#ifdef _WIN32
    // SDL paths and folder dialog results are UTF-8. The Windows narrow CRT
    // uses the system code page, so open them through its Unicode interface.
    wchar_t *widePath = (wchar_t *)SDL_iconv_string("WCHAR_T", "UTF-8", path, strlen(path) + 1);
    wchar_t *wideMode = (wchar_t *)SDL_iconv_string("WCHAR_T", "UTF-8", mode, strlen(mode) + 1);
    FILE *file = widePath && wideMode ? _wfopen(widePath, wideMode) : NULL;
    SDL_free(widePath);
    SDL_free(wideMode);
    return file;
#else
    return fopen(path, mode);
#endif
}

// Hands what was written to the disk, not only to the system's cache.
bool SyncToDisk(FILE *file)
{
#ifdef _WIN32
    return fflush(file) == 0 && _commit(_fileno(file)) == 0;
#else
    return fflush(file) == 0 && fsync(fileno(file)) == 0;
#endif
}

} // namespace

// Writes the whole file to a temporary next to it, syncs it to the disk and
// renames it over the file, so a crash, a power cut or a full disk leaves the
// previous copy instead of a truncated one.
bool Platform_SaveFile(const char *path, const void *data, size_t size)
{
    const std::string temporary = std::string(path) + ".tmp";
    FILE *file = OpenHostFile(temporary.c_str(), "wb");
    if (file == NULL)
        return SDL_SetError("%s", strerror(errno));
    bool written = fwrite(data, 1, size, file) == size && SyncToDisk(file);
    const int error = errno;
    if (fclose(file) != 0 || !written) {
        SDL_RemovePath(temporary.c_str());
        return SDL_SetError("%s", strerror(written ? errno : error));
    }
    if (!SDL_RenamePath(temporary.c_str(), path)) {
        std::string message = SDL_GetError();
        SDL_RemovePath(temporary.c_str());
        return SDL_SetError("%s", message.c_str());
    }
    return true;
}

namespace {

// ---- paths -----------------------------------------------------------------

std::string Lower(const std::string &s)
{
    std::string out = s;
    for (char &c : out)
        c = (char)SDL_tolower((unsigned char)c);
    return out;
}

// Splits a game path into its components: drive letters, "." and empty
// components dropped, ".." applied.
std::vector<std::string> SplitGamePath(const char *path)
{
    std::vector<std::string> parts;
    const char *p = path;

    if (p[0] && p[1] == ':')
        p += 2;
    std::string part;
    for (;; p++) {
        if (*p == '\\' || *p == '/' || *p == 0) {
            if (part == "..") {
                if (!parts.empty())
                    parts.pop_back();
            } else if (!part.empty() && part != ".") {
                parts.push_back(part);
            }
            part.clear();
            if (*p == 0)
                break;
        } else {
            part += *p;
        }
    }
    return parts;
}

// Directory listings, lower-case name -> name on disk.
std::map<std::string, std::map<std::string, std::string>> s_dirCache;

SDL_EnumerationResult SDLCALL CollectDirectoryEntry(void *userdata, const char *, const char *name)
{
    auto &entries = *(std::map<std::string, std::string> *)userdata;
    entries.emplace(Lower(name), name);
    return SDL_ENUM_CONTINUE;
}

const std::map<std::string, std::string> &ListDir(const std::string &dir)
{
    auto it = s_dirCache.find(dir);
    if (it != s_dirCache.end())
        return it->second;

    std::map<std::string, std::string> &entries = s_dirCache[dir];
    // Enumerate direct children only. A glob with no pattern can recurse
    // through the entire tree on some SDL backends, especially drive roots.
    SDL_EnumerateDirectory(dir.c_str(), CollectDirectoryEntry, &entries);
    return entries;
}

// Finds parts under root without regard to case; returns the host path or "".
std::string FindUnder(const std::string &root, const std::vector<std::string> &parts)
{
    std::string path = root;
    for (size_t i = 0; i < parts.size(); i++) {
        const auto &entries = ListDir(path);
        auto it = entries.find(Lower(parts[i]));
        if (it == entries.end())
            return std::string();
        path += it->second;
        if (i + 1 < parts.size())
            path += '/';
    }
    return path;
}

// Host path for writing under the user directory; creates the directories,
// reusing existing ones whatever their case.
std::string PathForWriting(const std::vector<std::string> &parts)
{
    std::string path = s_userDir;
    for (size_t i = 0; i < parts.size(); i++) {
        const auto &entries = ListDir(path);
        auto it = entries.find(Lower(parts[i]));
        std::string name = it != entries.end() ? it->second : parts[i];
        bool isDir = i + 1 < parts.size();
        if (it == entries.end()) {
            if (isDir)
                SDL_CreateDirectory((path + name).c_str());
            s_dirCache[path].emplace(Lower(name), name);
        }
        path += name;
        if (isDir)
            path += '/';
    }
    return path;
}

std::string ResolveForReading(const char *gamePath)
{
    std::vector<std::string> parts = SplitGamePath(gamePath);
    if (parts.empty())
        return std::string();
    std::string found = FindUnder(s_userDir, parts);
    if (found.empty())
        found = FindUnder(s_dataDir, parts);
    return found;
}

bool MatchPattern(const std::string &name, const std::string &pattern)
{
    // One '*' at most, compared without regard to case ("*.sav").
    std::string n = Lower(name), p = Lower(pattern);
    size_t star = p.find('*');
    if (star == std::string::npos)
        return n == p;
    std::string head = p.substr(0, star), tail = p.substr(star + 1);
    return n.size() >= head.size() + tail.size() && n.compare(0, head.size(), head) == 0 &&
           n.compare(n.size() - tail.size(), tail.size(), tail) == 0;
}

// ---- settings ----------------------------------------------------------------

void LoadSettings(const std::string &file)
{
    char *contents = (char *)SDL_LoadFile(file.c_str(), NULL);
    if (contents == NULL)
        return;
    std::istringstream input(contents);
    SDL_free(contents);
    std::string line;
    std::string section;
    while (std::getline(input, line)) {
        std::string s = line;
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r' || s.back() == ' '))
            s.pop_back();
        size_t start = s.find_first_not_of(" \t");
        if (start == std::string::npos || s[start] == ';' || s[start] == '#')
            continue;
        s = s.substr(start);
        if (s[0] == '[') {
            section = Lower(s.substr(1, s.find(']') - 1));
            continue;
        }
        size_t eq = s.find('=');
        if (eq == std::string::npos)
            continue;
        std::string key = s.substr(0, eq), value = s.substr(eq + 1);
        while (!key.empty() && key.back() == ' ')
            key.pop_back();
        value.erase(0, value.find_first_not_of(' '));
        s_settings[section + "." + Lower(key)] = value;
    }
}

// Sets "key = value" in [section] of the settings file: the first such line
// is replaced in place and repeats (in any [section] block) are dropped.
// Unrelated settings and comments are kept; SDL's UTF-8 paths work on Windows too.
bool SaveSetting(const std::string &file, const std::string &section, const std::string &key,
                 const std::string &value)
{
    if (value.find_first_of("\r\n") != std::string::npos)
        return SDL_SetError("The value contains a line break");
    char *contents = (char *)SDL_LoadFile(file.c_str(), NULL);
    if (!contents)
        return false;
    std::istringstream input(contents);
    SDL_free(contents);
    const std::string setting = key + " = " + value;
    std::vector<std::string> lines;
    std::string line, current;
    size_t headerEnd = std::string::npos;
    bool written = false;
    while (std::getline(input, line)) {
        if (!line.empty() && line.back() == '\r')
            line.pop_back();
        size_t start = line.find_first_not_of(" \t");
        std::string text = start == std::string::npos ? "" : line.substr(start);
        if (!text.empty() && text[0] == '[') {
            current = Lower(text.substr(1, text.find(']') - 1));
            lines.push_back(line);
            if (current == section && headerEnd == std::string::npos)
                headerEnd = lines.size();
            continue;
        }
        size_t eq = text.find('=');
        if (current == section && eq != std::string::npos) {
            std::string name = text.substr(0, eq);
            size_t end = name.find_last_not_of(" \t");
            if (end != std::string::npos && Lower(name.substr(0, end + 1)) == key) {
                if (!written)
                    lines.push_back(setting);
                written = true;
                continue;
            }
        }
        lines.push_back(line);
    }
    if (!written && headerEnd != std::string::npos)
        lines.insert(lines.begin() + headerEnd, setting);
    else if (!written)
        lines.insert(lines.end(), {"", "[" + section + "]", setting});
    std::string output;
    for (const std::string &l : lines)
        output += l + '\n';
    if (!Platform_SaveFile(file.c_str(), output.data(), output.size()))
        return false;
    s_settings[section + "." + key] = value;
    return true;
}

bool SaveDataSetting(const std::string &file, const std::string &dir)
{
    if (dir.find_first_of("\r\n") != std::string::npos)
        return SDL_SetError("The folder name contains a line break");
    return SaveSetting(file, "paths", "data", dir);
}

const char s_defaultSettings[] =
    "; OpenCMR2 settings\n"
    "\n"
    "[paths]\n"
    "; Directory of the original game data (Game, FrontEnd, sounds, ...).\n"
    "; data = /path/to/cmr2\n"
    "\n"
    "[install]\n"
    "; English, American, French, German, Italian, Spanish or Polish.\n"
    "language = English\n"
    "; EUROPE, AMERICA, POLAND or JAPAN.\n"
    "sku = EUROPE\n"
    "\n"
    "[video]\n"
    "; 1 = fullscreen (on the desktop resolution), 0 = window. Alt+Enter\n"
    "; switches between them in game and saves the choice here.\n"
    "fullscreen = 1\n"
    "; Field of view, 30 to 150 (70 = original).\n"
    "; fov = 70\n"
    "; 1 = keep running when the window loses the focus or is minimised.\n"
    "; run_in_background = 0\n"
    "; Size of the in-race HUD in percent of the original's at the screen's\n"
    "; height; 0 = the original's layout in pixels.\n"
    "; hud_scale = 100\n"
    "; Widest shape the HUD spreads over, centred on wider screens: an aspect\n"
    "; ratio (16:9, 21:9) or full.\n"
    "; hud_aspect = 16:9\n"
    "; Size of the menus in percent of the original's at the screen's height;\n"
    "; 0 = the original's layout in pixels.\n"
    "; menu_scale = 100\n"
    "; 1 = text drawn from outlines, sharp at any size; 0 = the original's bitmaps.\n"
    "; outline_fonts = 1\n"
    "; 1 = stretch the movies over the whole window, 0 = keep their proportions.\n"
    "; stretch_movies = 0\n"
    "; 1 = wait for the display's refresh, 0 = draw frames as soon as they are ready.\n"
    "; vsync = 1\n"
    "; Frame rate limit in frames per second, independent of vsync (0 = unlimited).\n"
    "; max_fps = 0\n"
    "; Renderer: sdl_gpu (Vulkan, Direct3D 12, Metal), opengl (OpenGL 3.3, for\n"
    "; older GPUs), or auto = SDL_GPU when the GPU has a driver for it.\n"
    "; graphics_api = auto\n"
    "; Window size in multiples of the game's resolution, when leaving fullscreen.\n"
    "; window_scale = 1\n"
    "; 1 = smooth the picture when it is scaled to the window, 0 = sharp pixels.\n"
    "; smooth_scaling = 1\n"
    "; Anisotropic texture filtering, 2 to 16 (1 = off, as in the original).\n"
    "; anisotropy = 1\n"
    "; 1 = every car with the player's model and textures (at high car detail),\n"
    "; 0 = the original's lower detail for the other cars.\n"
    "; car_detail = 1\n"
    "\n"
    "[gameplay]\n"
    "; Show and speak pace notes this many route nodes earlier (0 to 6).\n"
    "; pacenote_lead = 0\n"
    "\n"
    "[input]\n"
    "; Milliseconds before a key held in the menus repeats, and between repeats.\n"
    "; key_repeat_delay = 750\n"
    "; key_repeat_interval = 100\n"
    "; The bindings of keys and controllers are in controls.ini.\n"
    "\n"
    "[net]\n"
    "; Network play (see docs/NETWORK.md). UDP port games are hosted on.\n"
    "; port = 28620\n"
    "; More hosts to look for games at, for internet play: names or addresses,\n"
    "; with :port when not the default (peers = 203.0.113.7, friend.example.org).\n"
    "; peers =\n"
    "; Also look at the Tailscale machines that are online (auto, 1 or 0).\n"
    "; tailscale = auto\n"
    "; Look on the local network.\n"
    "; broadcast = 1\n";

std::string MissingGameData(const std::string &dir)
{
    std::string missing;
    // These archives are common to the PC editions; folder names alone also
    // match empty directories and unextracted installer media.
    for (const char *file : {"Game/Bigfiles/common.bfl", "FrontEnd/common.bfl", "Sounds/surface.bfl"}) {
        std::string path = FindUnder(dir, SplitGamePath(file));
        SDL_PathInfo info{};
        if (path.empty() || !SDL_GetPathInfo(path.c_str(), &info) ||
            info.type != SDL_PATHTYPE_FILE || info.size == 0)
            missing += std::string("\n- ") + file;
    }
    // The text, speech and loading screens are in these folders, which some
    // copies of an installation leave out; the game cannot start without them.
    for (const char *folder : {"CountrySpecific", "SetupRep"}) {
        std::string path = FindUnder(dir, {folder});
        SDL_PathInfo info{};
        if (path.empty() || !SDL_GetPathInfo(path.c_str(), &info) ||
            info.type != SDL_PATHTYPE_DIRECTORY || ListDir(path + "/").empty())
            missing += std::string("\n- ") + folder + "/";
    }
    return missing;
}

std::string WithSlash(std::string dir)
{
    if (!dir.empty() && dir.back() != '/')
        dir += '/';
    return dir;
}

std::vector<std::string> FindNearbyGameData(const std::string &selected)
{
    namespace fs = std::filesystem;
    std::error_code error;
    fs::path start = fs::absolute(fs::u8path(selected), error).lexically_normal();
    if (error)
        return {};
    // Resolve links when encountered, keeping ordinary paths inexpensive and
    // preserving their spelling (e.g. macOS's /var alias for /private/var).
    if (fs::is_symlink(start, error)) {
        start = fs::weakly_canonical(start, error);
        if (error)
            return {};
    }
    // Selecting GAME, FRONTEND, or a track deep inside the installation should
    // work too. Prefer the selected folder or its closest valid ancestor.
    for (fs::path parent = start; !parent.empty(); parent = parent.parent_path()) {
        std::string dir = WithSlash(parent.u8string());
        if (MissingGameData(dir).empty())
            return {dir};
        if (parent == parent.parent_path())
            break;
    }

    // A download/collection folder often wraps the installation in a few
    // extra directories. Search locally, with a bound on depth and work; do
    // not descend into a found installation or repeatedly follow symlinks.
    std::vector<std::pair<fs::path, int>> pending{{start, 0}};
    std::set<fs::path> visited{start};
    std::vector<std::string> found;
    for (size_t index = 0; index < pending.size() && index < 512; ++index) {
        const auto current = pending[index];
        std::string dir = WithSlash(current.first.u8string());
        if (index != 0 && MissingGameData(dir).empty()) {
            found.push_back(dir);
            continue;
        }
        if (current.second == 3)
            continue;
        for (const auto &entry : ListDir(dir)) {
            if (pending.size() >= 512)
                break;
            if (entry.second.empty() || entry.second[0] == '.')
                continue;
            std::string child = dir + entry.second;
            SDL_PathInfo info{};
            if (!SDL_GetPathInfo(child.c_str(), &info) || info.type != SDL_PATHTYPE_DIRECTORY)
                continue;
            fs::path childPath = fs::u8path(child).lexically_normal();
            if (fs::is_symlink(childPath, error)) {
                childPath = fs::weakly_canonical(childPath, error);
                if (error)
                    continue;
            }
            if (visited.insert(childPath).second)
                pending.emplace_back(childPath, current.second + 1);
        }
    }
    return found;
}

bool AskForGameFolder(const std::string &message, bool warning = false)
{
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Exit"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Select folder"}
    };
    SDL_MessageBoxData box{};
    box.flags = warning ? SDL_MESSAGEBOX_WARNING : SDL_MESSAGEBOX_INFORMATION;
    box.title = "OpenCMR2 - Game setup";
    box.message = message.c_str();
    box.numbuttons = 2;
    box.buttons = buttons;
    int choice = 0;
    bool shown = s_testDialogs ? s_testDialogs->messageBox(&box, &choice) : SDL_ShowMessageBox(&box, &choice);
    if (shown && choice != 1)
        s_setupCanceled = true;
    return shown && choice == 1;
}

struct FolderSelection {
    std::atomic<bool> done{false};
    std::string path, error;
};

void SDLCALL FolderSelected(void *userdata, const char *const *files, int)
{
    auto &selection = *(FolderSelection *)userdata;
    if (!files) {
        selection.error = SDL_GetError();
        if (selection.error.empty())
            selection.error = "The folder selector is unavailable.";
    } else if (*files)
        selection.path = *files; // SDL frees the list after this callback.
    selection.done.store(true, std::memory_order_release);
}

bool SelectGameData(const std::string &settingsFile)
{
    std::string message = "Welcome to OpenCMR2\n\n"
                          "Choose a folder containing your Colin McRae Rally 2.0 copy for PC.\n"
                          "You can also choose a folder inside the installation.\n\n"
                          "Your files stay in place. You only need to choose this folder once.";
    bool warning = false;
    while (AskForGameFolder(message, warning)) {
        FolderSelection selection;
        if (s_testDialogs)
            s_testDialogs->openFolder(FolderSelected, &selection);
        else
            SDL_ShowOpenFolderDialog(FolderSelected, &selection, NULL, NULL, false);
        // Linux portals need events even though the game window is not open yet.
        // The callback can run on another thread; publish its strings atomically.
        while (!selection.done.load(std::memory_order_acquire)) {
            SDL_PumpEvents();
            SDL_Delay(10);
        }
        if (!selection.error.empty()) {
            message = "The folder selector could not be opened.\n\n" + selection.error +
                      "\n\nYou can also set data = <folder> under [paths] in:\n" + settingsFile;
            Sys_Log("%s", message.c_str());
            warning = true;
            continue;
        }
        if (selection.path.empty()) {
            s_setupCanceled = true;
            return false; // Cancel is a normal exit, with no extra error box.
        }
        s_dirCache.clear(); // Allow retry after the user copies missing files.
        std::vector<std::string> matches = FindNearbyGameData(selection.path);
        if (matches.size() > 1) {
            message = "More than one game installation was found in this folder:\n";
            for (size_t i = 0; i < matches.size() && i < 4; ++i)
                message += "\n- " + matches[i];
            message += "\n\nSelect the installation you want to use, or a folder inside it.";
            warning = true;
            continue;
        }
        if (matches.empty()) {
            message = "No complete game installation was found in or near this folder.\n"
                      "Required files missing from the selected folder:" + MissingGameData(WithSlash(selection.path)) +
                      "\n\nSelect the folder of a complete PC installation.\n"
                      "Files on a CD or ISO may need to be installed or extracted first.";
            warning = true;
            continue;
        }
        const std::string &dir = matches.front();
        if (!SaveDataSetting(settingsFile, dir)) {
            message = "The game folder is valid, but its location could not be saved.\n\n" +
                      std::string(SDL_GetError()) + "\n\nCheck that this settings file is writable:\n" + settingsFile;
            Sys_Log("%s", message.c_str());
            warning = true;
            continue;
        }
        s_dataDir = dir;
        return true;
    }
    return false;
}

// Earlier versions kept the user files one level deeper, in OpenCMR2/OpenCMR2
// (~/.local/share/OpenCMR2/OpenCMR2/, %APPDATA%\OpenCMR2\OpenCMR2\). Moves
// them up to userDir once, while it has no settings of its own.
void MoveOldUserDir(const std::string &userDir)
{
    namespace fs = std::filesystem;
    std::error_code error;
    const fs::path dir = fs::u8path(userDir);
    const fs::path old = dir / "OpenCMR2";
    if (fs::exists(dir / "opencmr2.ini", error) || !fs::is_directory(old, error))
        return;
    std::vector<fs::path> entries;
    for (const fs::directory_entry &entry : fs::directory_iterator(old, error))
        entries.push_back(entry.path());
    for (const fs::path &entry : entries) {
        const fs::path target = dir / entry.filename();
        if (fs::exists(target, error))
            continue;
        fs::rename(entry, target, error);
        if (error)
            fprintf(stderr, "Cannot move %s: %s\n", entry.u8string().c_str(), error.message().c_str());
    }
    fs::remove(old, error);   // only when everything was moved
}

// [install] menu_shortcut: unset asks once, 1 keeps the menu entry pointing at
// the copy that runs (it follows the game folder when that moves), 0 removes it.
void UpdateMenuShortcut(const std::string &settingsFile)
{
    if (!Shortcut_IsSupported())
        return;
    const char *setting = Platform_GetSetting("install.menu_shortcut", NULL);
    if (setting == NULL) {
        const std::string message = std::string("Add OpenCMR2 to ") + Shortcut_MenuName() +
            "?\n\nYou can then start the game from there like your other programs."
            "\n\nTo remove it later, set menu_shortcut = 0 in:\n" + settingsFile;
        const SDL_MessageBoxButtonData buttons[] = {
            {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "No"},
            {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Add"}
        };
        SDL_MessageBoxData box{};
        box.flags = SDL_MESSAGEBOX_INFORMATION;
        box.title = "OpenCMR2";
        box.message = message.c_str();
        box.numbuttons = 2;
        box.buttons = buttons;
        int choice = 0;
        // Without a dialog (no display), ask on a later launch.
        if (!(s_testDialogs ? s_testDialogs->messageBox(&box, &choice) : SDL_ShowMessageBox(&box, &choice)))
            return;
        if (!SaveSetting(settingsFile, "install", "menu_shortcut", choice == 1 ? "1" : "0"))
            Sys_Log("could not save install.menu_shortcut: %s", SDL_GetError());
        s_settings["install.menu_shortcut"] = choice == 1 ? "1" : "0";
        if (choice == 1 && !Shortcut_Update(true)) {
            const std::string error = std::string("OpenCMR2 could not be added to ") + Shortcut_MenuName() +
                                      ".\n\n" + SDL_GetError();
            Sys_Log("%s", error.c_str());
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_WARNING, "OpenCMR2", error.c_str(), NULL);
        }
        return;
    }
    if (!Shortcut_Update(Platform_GetSettingInt("install.menu_shortcut", 0) != 0))
        Sys_Log("menu entry: %s", SDL_GetError());
}

} // namespace

// ---- platform lifecycle ------------------------------------------------------

bool Platform_Init(int argc, char **argv)
{
    s_dataDir.clear();
    s_commandLine.clear();
    s_settings.clear();
    s_dirCache.clear();
    s_setupCanceled = false;
    // The identifier names the window for the desktop (the Wayland app ID,
    // matching a future .desktop file) and the game's audio streams.
    SDL_SetAppMetadata("OpenCMR2", NULL, "io.github.pablocpas.OpenCMR2");
#ifdef __ANDROID__
    // Back is the game's Escape (GameActivity). The on-screen keyboard opens
    // only while a name is typed (Sys_RequestTextInput).
    SDL_SetHint(SDL_HINT_ORIENTATIONS, "LandscapeLeft LandscapeRight");
#endif
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }

    std::string userDir;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--user-dir") == 0 && i + 1 < argc)
            userDir = argv[++i];
    }
    if (!userDir.empty()) {
        s_userDir = WithSlash(userDir);
        if (!SDL_CreateDirectory(s_userDir.c_str())) {
            fprintf(stderr, "Cannot create user directory: %s\n", SDL_GetError());
            return false;
        }
    } else {
        char *pref = SDL_GetPrefPath("", "OpenCMR2");
        s_userDir = pref ? pref : "./";
        SDL_free(pref);
        if (pref != NULL)
            MoveOldUserDir(s_userDir);
    }
    s_logFile = OpenHostFile((s_userDir + "opencmr2.log").c_str(), "w");

    std::string settingsFile = s_userDir + "opencmr2.ini";
    if (!SDL_GetPathInfo(settingsFile.c_str(), NULL)) {
        SDL_SaveFile(settingsFile.c_str(), s_defaultSettings, sizeof(s_defaultSettings) - 1);
    }
    LoadSettings(settingsFile);

    std::string dataDir;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) {
            dataDir = argv[++i];
        } else if (strcmp(argv[i], "--user-dir") == 0 && i + 1 < argc) {
            ++i;
        } else {
            if (!s_commandLine.empty())
                s_commandLine += ' ';
            s_commandLine += argv[i];
        }
    }

    std::vector<std::string> candidates;
    if (!dataDir.empty()) {
        const std::string missing = MissingGameData(WithSlash(dataDir));
        if (!missing.empty()) {
            const std::string message = "Missing required game files in " + dataDir + ":" + missing;
            fprintf(stderr, "%s\n", message.c_str());
            Sys_Log("%s", message.c_str());
#ifdef __ANDROID__
            // The launcher checks the copy too, but the files can change
            // after it; without this the game would just close. The paths
            // stay in the log: listed here, they invite copying just those.
            SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenCMR2",
                                     "The game files are incomplete.\n\n"
                                     "Copy the whole installation folder of the PC game to the device "
                                     "and choose it again with Change game folder in the OpenCMR2 launcher.",
                                     NULL);
#endif
            Platform_Shutdown();
            return false;
        }
        candidates.push_back(dataDir);
    }
    if (const char *env = SDL_getenv("OPENCMR2_DATA"))
        candidates.push_back(env);
    // A Data folder beside the executable stays usable if the folder moves to
    // another PC, even when its settings remember an installation on the old one.
    candidates.push_back("./Data");
    if (const char *base = SDL_GetBasePath())
        candidates.push_back(std::string(base) + "Data");
    if (const char *setting = Platform_GetSetting("paths.data", NULL))
        candidates.push_back(setting);
    candidates.push_back(".");
    if (const char *base = SDL_GetBasePath())
        candidates.push_back(base);

    for (const std::string &candidate : candidates) {
        if (candidate.empty())
            continue;
        std::string dir = WithSlash(candidate);
        if (MissingGameData(dir).empty()) {
            s_dataDir = dir;
            break;
        }
    }
    if (s_dataDir.empty() && !SelectGameData(settingsFile)) {
        Platform_Shutdown();
        return false;
    }
    Sys_Log("game data: %s", s_dataDir.c_str());
    Sys_Log("user directory: %s", s_userDir.c_str());
    // Only for the player's own settings: tools and tests use --user-dir.
    const char *headless = SDL_getenv("OPENCMR2_HEADLESS");
    if (userDir.empty() && (headless == NULL || *headless == '0'))
        UpdateMenuShortcut(settingsFile);
    return true;
}

void Platform_Shutdown(void)
{
    Input_SetTextEntryOpen(FALSE);
    Sys_DestroyWindow();
    if (s_logFile != NULL) {
        fclose(s_logFile);
        s_logFile = NULL;
    }
    SDL_Quit();
}

SDL_Window *Platform_GetWindow(void)
{
    return s_window;
}

bool Platform_WasSetupCanceled(void) { return s_setupCanceled; }

const char *Platform_GetDataDir(void)
{
    return s_dataDir.c_str();
}

const char *Platform_GetUserDir(void)
{
    return s_userDir.c_str();
}

const char *Platform_GetSetting(const char *key, const char *fallback)
{
    auto it = s_settings.find(Lower(key));
    return it != s_settings.end() ? it->second.c_str() : fallback;
}

int Platform_GetSettingInt(const char *key, int fallback)
{
    const char *value = Platform_GetSetting(key, NULL);
    return value != NULL ? (int)strtol(value, NULL, 0) : fallback;
}

// ---- time ----------------------------------------------------------------------

extern "C" DWORD Sys_GetTicks(void)
{
    if (s_testClock)
        return s_testClock->ticks();
    return (DWORD)SDL_GetTicks();
}

extern "C" double Sys_GetTicksPrecise(void)
{
    if (s_testClock)
        return s_testClock->ticksPrecise ? s_testClock->ticksPrecise() : (double)s_testClock->ticks();
    return (double)SDL_GetTicksNS() / 1000000.0;
}

extern "C" int Sys_TakeSteps(SysStepClock *clock, int rate, int max)
{
    const DWORD now = Sys_GetTicks();
    const DWORD elapsed = now - clock->last;
    clock->last = now;
    if (!clock->started || elapsed > 250) {
        clock->started = 1;
        clock->remainder = 0;
        return 1;
    }
    const DWORD units = clock->remainder + elapsed * (DWORD)rate;
    clock->remainder = units % 1000;
    const int steps = (int)(units / 1000);
    return steps < max ? steps : max;
}

extern "C" unsigned int Sys_GetUnixTime(void)
{
    return s_testClock ? s_testClock->unixTime : (unsigned int)time(NULL);
}

void Platform_SetTestClock(const PlatformTestClock *clock) { s_testClock = clock; }
void Platform_SetTestDialogs(const PlatformTestDialogs *dialogs) { s_testDialogs = dialogs; }
void Platform_SetTestUserDir(const char *dir) { s_userDir = dir ? dir : ""; }

extern "C" void Sys_Sleep(DWORD ms)
{
    if (s_testClock) {
        s_testClock->sleep(ms);
        return;
    }
    SDL_Delay(ms);
}

// ---- events ----------------------------------------------------------------------

namespace {

// Windows-1252 code of a Unicode code point, or 0.
// The characters of Windows-1252's 0x80 to 0x9f (0: none); the rest are
// Latin-1's.
const Uint16 kWindows1252High[32] = { 0x20ac, 0, 0x201a, 0x0192, 0x201e, 0x2026, 0x2020, 0x2021,
                                      0x02c6, 0x2030, 0x0160, 0x2039, 0x0152, 0, 0x017d, 0,
                                      0, 0x2018, 0x2019, 0x201c, 0x201d, 0x2022, 0x2013, 0x2014,
                                      0x02dc, 0x2122, 0x0161, 0x203a, 0x0153, 0, 0x017e, 0x0178 };

int ToWindows1252(Uint32 cp)
{
    if (cp < 0x80 || (cp >= 0xa0 && cp <= 0xff))
        return (int)cp;
    for (int i = 0; i < 32; i++)
        if (kWindows1252High[i] == cp)
            return 0x80 + i;
    return 0;
}

// Text input can carry several characters; they are handed out one by one.
std::vector<int> s_pendingText;

bool RunInBackground()
{
    return Platform_GetSettingInt("video.run_in_background", 0) != 0;
}

bool Translate(const SDL_Event &e, SysEvent *out)
{
    memset(out, 0, sizeof(*out));
    switch (e.type) {
    case SDL_EVENT_QUIT:
    case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
        out->type = SYS_EVENT_QUIT;
        return true;
    // The game pauses when its window loses the focus or is minimised, as
    // the original did; video.run_in_background keeps it running (network
    // play, two copies on one machine).
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        out->type = SYS_EVENT_FOCUS_LOST;
        return !RunInBackground();
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        out->type = SYS_EVENT_FOCUS_GAINED;
        return !RunInBackground();
    case SDL_EVENT_WINDOW_MINIMIZED:
        out->type = SYS_EVENT_MINIMIZED;
        return !RunInBackground();
    case SDL_EVENT_WINDOW_RESTORED:
        out->type = SYS_EVENT_RESTORED;
        return !RunInBackground();
    case SDL_EVENT_KEY_DOWN:
        // Alt+Enter switches between fullscreen and a window. The game reads
        // the keyboard state too, so Enter is hidden from it until released
        // (it would also confirm the menu entry).
        if ((e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER) &&
            (e.key.mod & SDL_KMOD_ALT) != 0) {
            Input_HoldBackKey(e.key.scancode);
            out->type = SYS_EVENT_TOGGLE_FULLSCREEN;
            return !e.key.repeat;
        }
        // Windows also gave these keys to the game as characters (WM_CHAR),
        // which its text entries read: Backspace deletes, Enter sends the
        // chat line and Escape leaves it.
        if (s_window != NULL && SDL_TextInputActive(s_window)) {
            if (e.key.scancode == SDL_SCANCODE_BACKSPACE)
                s_pendingText.push_back(8);
            else if (e.key.scancode == SDL_SCANCODE_RETURN || e.key.scancode == SDL_SCANCODE_KP_ENTER)
                s_pendingText.push_back(13);
            else if (e.key.scancode == SDL_SCANCODE_ESCAPE)
                s_pendingText.push_back(27);
        }
        out->type = SYS_EVENT_KEY_DOWN;
        out->key = Keys_FromScancode(e.key.scancode);
        out->repeat = e.key.repeat;
        return out->key != 0;
    case SDL_EVENT_TEXT_INPUT: {
        const char *text = e.text.text;
        Uint32 cp;
        while ((cp = SDL_StepUTF8(&text, NULL)) != 0) {
            int c = ToWindows1252(cp);
            if (c != 0)
                s_pendingText.push_back(c);
        }
        return false;
    }
    default:
        return false;
    }
}

bool TakePendingText(SysEvent *out)
{
    if (s_pendingText.empty())
        return false;
    memset(out, 0, sizeof(*out));
    out->type = SYS_EVENT_TEXT;
    out->character = s_pendingText.front();
    s_pendingText.erase(s_pendingText.begin());
    return true;
}

// Text input is on while there is a keyboard, or while the game edits text
// (Sys_RequestTextInput). Without a keyboard, turning it on shows the
// system's on-screen keyboard: the game kept it on for its whole run. Under
// Steam (Steam Deck Game Mode, Big Picture) SDL shows Steam's on-screen
// keyboard whenever text input starts, and gamescope always lists a
// keyboard: there it is on only while the game edits text.
Uint64 s_textInputUntil;
bool s_entryOffered;        // the entry waits to be chosen (Sys_OfferTextInput)
bool s_textGiven;           // a character went to the game in this round of polls

#ifdef __ANDROID__
// Android without a physical keyboard: the entry is edited in a text bar
// over the game (TextEntry.kt), as typing into the game's own text one letter
// at a time, with the keyboard over the touch controls, is awkward. The bar
// opens as an entry starts and closes when it ends; closed, a chip reopens
// it; an offered entry starts with the chip. The text accepted replaces the
// entry's: Backspaces for its characters, then the new ones and Enter, typed
// as the keyboard would, so the game's checks of length and characters still
// apply. Enter sends a chat line; the name entries ignore it.
bool s_entryActive;
bool s_entryHardKeyboard;   // the entry is typed on a physical keyboard
std::string s_entryLabel, s_entryText;  // as the game last gave them
int s_entryMax;
std::atomic<bool> s_textBarReopen;
std::mutex s_textBarMutex;
bool s_textBarDone, s_textBarAccepted;
std::string s_textBarText;  // UTF-8

bool AndroidCall(const char *name, const char *signature, ...)
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jobject activity = (jobject)SDL_GetAndroidActivity();
    if (env == NULL || activity == NULL)
        return false;
    jclass type = env->GetObjectClass(activity);
    jmethodID method = env->GetMethodID(type, name, signature);
    bool result = false;
    if (method != NULL) {
        va_list args;
        va_start(args, signature);
        if (signature[strlen(signature) - 1] == 'Z')
            result = env->CallBooleanMethodV(activity, method, args);
        else {
            env->CallVoidMethodV(activity, method, args);
            result = true;
        }
        va_end(args);
    }
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        result = false;
    }
    env->DeleteLocalRef(type);
    env->DeleteLocalRef(activity);
    return result;
}

std::string Utf8FromWindows1252(const std::string &text)
{
    std::string utf8;
    for (unsigned char c : text) {
        Uint32 cp = c >= 0x80 && c < 0xa0 ? kWindows1252High[c - 0x80] : c;
        char bytes[5] = {};
        if (cp != 0)
            utf8 += std::string(bytes, SDL_UCS4ToUTF8(cp, bytes) - bytes);
    }
    return utf8;
}

void OpenTextBar()
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    if (env == NULL)
        return;
    jstring label = env->NewStringUTF(Utf8FromWindows1252(s_entryLabel).c_str());
    jstring text = env->NewStringUTF(Utf8FromWindows1252(s_entryText).c_str());
    if (label != NULL && text != NULL) {
        // Block on the game thread before the asynchronous UI open. Otherwise
        // a held stick can already move to a different entry in that gap.
        Input_SetTextEntryOpen(TRUE);
        if (!AndroidCall("openTextEntry", "(Ljava/lang/String;Ljava/lang/String;I)V", label, text, (jint)s_entryMax))
            Input_SetTextEntryOpen(FALSE);
    }
    if (label != NULL)
        env->DeleteLocalRef(label);
    if (text != NULL)
        env->DeleteLocalRef(text);
}

// The text bar's answer, on the game's thread.
void TakeTextBarAnswer()
{
    std::lock_guard<std::mutex> lock(s_textBarMutex);
    if (!s_textBarDone)
        return;
    s_textBarDone = false;
    if (!s_textBarAccepted || !s_entryActive)
        return;
    s_pendingText.assign(s_entryText.size(), 8);
    const char *text = s_textBarText.c_str();
    Uint32 cp;
    while ((cp = SDL_StepUTF8(&text, NULL)) != 0) {
        int c = ToWindows1252(cp);
        if (c != 0)
            s_pendingText.push_back(c);
    }
    s_pendingText.push_back(13);
}

void OfferTextBar()
{
    JNIEnv *env = (JNIEnv *)SDL_GetAndroidJNIEnv();
    jstring label = env != NULL ? env->NewStringUTF(Utf8FromWindows1252(s_entryLabel).c_str()) : NULL;
    if (label == NULL)
        return;
    AndroidCall("offerTextEntry", "(Ljava/lang/String;)V", label);
    env->DeleteLocalRef(label);
}
#endif

void UpdateTextInput()
{
    if (s_window == NULL)
        return;
#ifdef __ANDROID__
    TakeTextBarAnswer();
    if (s_entryActive && SDL_GetTicks() >= s_textInputUntil) {
        s_entryActive = false;
        Input_SetTextEntryOpen(FALSE);
        if (!s_entryHardKeyboard)
            AndroidCall("endTextEntry", "()V");
    }
    bool wanted = s_entryActive && s_entryHardKeyboard;
#else
    bool wanted = (SDL_HasKeyboard() && !SDL_HasScreenKeyboardSupport()) || SDL_GetTicks() < s_textInputUntil;
#endif
    if (wanted == SDL_TextInputActive(s_window))
        return;
    // Whether the system's on-screen keyboard may open, and why.
    Sys_Log("input: text input %s; keyboard %s, on-screen keyboard %s, text entry %s", wanted ? "on" : "off",
            SDL_HasKeyboard() ? "yes" : "no", SDL_HasScreenKeyboardSupport() ? "yes" : "no",
            SDL_GetTicks() < s_textInputUntil ? "open" : "closed");
    if (!wanted) {
        SDL_StopTextInput(s_window);
    } else if (s_entryOffered) {
        // Typed into, but not opening Steam's keyboard (Steam+X does).
        SDL_SetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD, "0");
        SDL_StartTextInput(s_window);
        SDL_ResetHint(SDL_HINT_ENABLE_SCREEN_KEYBOARD);
    } else {
        SDL_StartTextInput(s_window);
    }
}

} // namespace

#ifdef __ANDROID__
extern "C" JNIEXPORT void JNICALL Java_io_github_pablocpas_opencmr2_TextEntry_nativeSetOpen(
    JNIEnv *, jclass, jboolean open)
{
    Input_SetTextEntryOpen(open ? TRUE : FALSE);
}

extern "C" JNIEXPORT void JNICALL Java_io_github_pablocpas_opencmr2_TextEntry_nativeTextEntered(
    JNIEnv *env, jclass, jstring text, jboolean accepted)
{
    const char *chars = env->GetStringUTFChars(text, NULL);
    std::lock_guard<std::mutex> lock(s_textBarMutex);
    s_textBarText = chars != NULL ? chars : "";
    s_textBarAccepted = accepted && chars != NULL;
    s_textBarDone = true;
    if (chars != NULL)
        env->ReleaseStringUTFChars(text, chars);
}

extern "C" JNIEXPORT void JNICALL Java_io_github_pablocpas_opencmr2_TextEntry_nativeReopen(JNIEnv *, jclass)
{
    s_textBarReopen = true;
}
#endif

namespace {

void RequestTextInput(const char *label, const char *text, int maxLength, bool offered)
{
    bool starting = SDL_GetTicks() >= s_textInputUntil;
    if (starting)
        s_entryOffered = offered;
#ifdef __ANDROID__
    s_entryLabel = label != NULL ? label : "";
    s_entryText = text != NULL ? text : "";
    s_entryMax = maxLength;
    if (starting) {
        s_entryActive = true;
        s_textBarReopen = false;
        s_entryHardKeyboard = AndroidCall("hasHardwareKeyboard", "()Z");
        Sys_Log("input: text entry%s", s_entryHardKeyboard ? "" : offered ? ", chip" : ", text bar");
        if (!s_entryHardKeyboard && offered)
            OfferTextBar();
        else if (!s_entryHardKeyboard)
            OpenTextBar();
    } else if (s_textBarReopen.exchange(false) && !s_entryHardKeyboard) {
        OpenTextBar();
    }
#else
    (void)label;
    (void)text;
    (void)maxLength;
    if (starting)
        Sys_Log("input: text entry%s",
                SDL_HasKeyboard() && !SDL_HasScreenKeyboardSupport() ? "" : ", on-screen keyboard");
#endif
    s_textInputUntil = SDL_GetTicks() + 250;
    UpdateTextInput();
}

} // namespace

extern "C" void Sys_RequestTextInput(const char *label, const char *text, int maxLength)
{
    RequestTextInput(label, text, maxLength, false);
}

extern "C" void Sys_OfferTextInput(const char *label, const char *text, int maxLength)
{
    RequestTextInput(label, text, maxLength, true);
}

extern "C" int Sys_PollEvent(SysEvent *event)
{
    SDL_Event e;
    UpdateTextInput();
    // One character a round of polls, as the game takes one a frame from a
    // queue of 30: a text box's answer would overflow it.
    if (!s_textGiven && TakePendingText(event)) {
        s_textGiven = true;
        return 1;
    }
    while (SDL_PollEvent(&e)) {
        if (Translate(e, event))
            return 1;
        if (!s_textGiven && TakePendingText(event)) {
            s_textGiven = true;
            return 1;
        }
    }
    s_textGiven = false;
    return 0;
}

extern "C" int Sys_WaitEvent(SysEvent *event)
{
    SDL_Event e;
    if (TakePendingText(event))
        return 1;
    while (SDL_WaitEvent(&e)) {
        if (Translate(e, event))
            return 1;
        if (TakePendingText(event))
            return 1;
    }
    return 0;
}

// ---- window ----------------------------------------------------------------------

extern "C" BOOL Sys_CreateWindow(const char *title, BOOL fullscreen)
{
    if (s_window != NULL)
        return TRUE;
    // The renderer sizes the window once it knows the resolution, and says
    // what kind of window it draws in (OpenGL's).
    SDL_WindowFlags flags = SDL_WINDOW_HIDDEN | SDL_WINDOW_HIGH_PIXEL_DENSITY | (SDL_WindowFlags)Gfx_PrepareWindow();
    if (fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN;
    s_window = SDL_CreateWindow(title, 640, 480, flags);
    if (s_window == NULL) {
        Sys_Log("SDL_CreateWindow failed: %s", SDL_GetError());
        return FALSE;
    }
#ifndef _WIN32
    // On Windows, SDL takes the icon from the executable's resources.
    SDL_Surface *icon = SDL_LoadBMP_IO(SDL_IOFromConstMem(g_opencmr2_icon_bmp, sizeof(g_opencmr2_icon_bmp)), true);
    if (icon != NULL) {
        SDL_SetWindowIcon(s_window, icon);
        SDL_DestroySurface(icon);
    }
#endif
    UpdateTextInput();
    return TRUE;
}

extern "C" void Sys_DestroyWindow(void)
{
    if (s_window != NULL) {
        SDL_DestroyWindow(s_window);
        s_window = NULL;
    }
}

extern "C" void Sys_ShowCursor(BOOL show)
{
    if (show)
        SDL_ShowCursor();
    else
        SDL_HideCursor();
}

extern "C" void Sys_GetDesktopSize(int *width, int *height)
{
    SDL_DisplayID display = s_window ? SDL_GetDisplayForWindow(s_window) : SDL_GetPrimaryDisplay();
    const SDL_DisplayMode *mode = SDL_GetDesktopDisplayMode(display);
    // In pixels: a scaled desktop (Wayland, macOS) gives its size in points,
    // and the pixels per point as its density.
    float density = mode != NULL && mode->pixel_density > 0.0f ? mode->pixel_density : 1.0f;
    *width = mode ? (int)SDL_lroundf(mode->w * density) : 640;
    *height = mode ? (int)SDL_lroundf(mode->h * density) : 480;
}

// ---- messages ----------------------------------------------------------------------

extern "C" int Sys_MessageBox(const char *title, const char *text, int buttons)
{
    SDL_MessageBoxButtonData okButtons[] = {
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT | SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT,
          SYS_MESSAGEBOX_RESULT_OK, "OK" },
    };
    SDL_MessageBoxButtonData retryButtons[] = {
        { SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, SYS_MESSAGEBOX_RESULT_RETRY, "Retry" },
        { SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, SYS_MESSAGEBOX_RESULT_CANCEL, "Cancel" },
    };
    SDL_MessageBoxData data = {};
    data.flags = SDL_MESSAGEBOX_ERROR;
    data.window = s_window;
    data.title = title;
    data.message = text;
    if (buttons == SYS_MESSAGEBOX_RETRY_CANCEL) {
        data.numbuttons = 2;
        data.buttons = retryButtons;
    } else {
        data.numbuttons = 1;
        data.buttons = okButtons;
    }
    Sys_Log("%s: %s", title, text);
    // A fullscreen window can keep the box out of sight, as when the
    // desktop shows it through another display server (XWayland).
    const bool fullscreen = s_window && (SDL_GetWindowFlags(s_window) & SDL_WINDOW_FULLSCREEN);
    if (fullscreen) {
        SDL_SetWindowFullscreen(s_window, false);
        SDL_SyncWindow(s_window);
    }
    int result = SYS_MESSAGEBOX_RESULT_CANCEL;
    if (!SDL_ShowMessageBox(&data, &result))
        Sys_Log("message box: %s", SDL_GetError());
    if (fullscreen)
        SDL_SetWindowFullscreen(s_window, true);
    return result;
}

extern "C" void Sys_Log(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
#ifdef __ANDROID__
    SDL_Log("%s", line);   // logcat: Android apps have no stderr
#else
    fprintf(stderr, "%s\n", line);
#endif
    if (s_logFile != NULL) {
        fprintf(s_logFile, "%s\n", line);
        fflush(s_logFile);
    }
}

extern "C" void Sys_Fatal(const char *format, ...)
{
    char line[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
    Sys_Log("fatal: %s", line);
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "OpenCMR2", line, s_window);
    exit(1);
}

extern "C" void Sys_Exit(int code)
{
    Platform_Shutdown();
    exit(code);
}

extern "C" const char *Sys_GetCommandLine(void)
{
    return s_commandLine.c_str();
}

// ---- files ----------------------------------------------------------------------

struct SysFile {
    FILE *f;
};

extern "C" BOOL Sys_ResolvePath(const char *path, BOOL forWriting, char *out, size_t outSize)
{
    std::string host;
    if (forWriting) {
        std::vector<std::string> parts = SplitGamePath(path);
        if (parts.empty())
            return FALSE;
        host = PathForWriting(parts);
    } else {
        host = ResolveForReading(path);
        if (host.empty()) {
            s_lastMissingFile = path;
            return FALSE;
        }
    }
    if (host.size() + 1 > outSize)
        return FALSE;
    memcpy(out, host.c_str(), host.size() + 1);
    return TRUE;
}

extern "C" const char *Sys_GetLastMissingFile(void)
{
    return s_lastMissingFile.c_str();
}

extern "C" SysFile *Sys_OpenFile(const char *path, int mode)
{
    char host[1024];
    FILE *f = NULL;
    if (Sys_ResolvePath(path, mode == SYS_FILE_WRITE, host, sizeof(host)))
        f = OpenHostFile(host, mode == SYS_FILE_WRITE ? "wb" : "rb");
    if (f == NULL) {
        if (mode != SYS_FILE_WRITE)
            s_lastMissingFile = path;
        return NULL;
    }
    SysFile *file = new SysFile;
    file->f = f;
    return file;
}

extern "C" void Sys_CloseFile(SysFile *file)
{
    if (file != NULL) {
        fclose(file->f);
        delete file;
    }
}

extern "C" DWORD Sys_ReadFile(SysFile *file, void *buffer, DWORD size)
{
    return (DWORD)fread(buffer, 1, size, file->f);
}

extern "C" DWORD Sys_WriteFile(SysFile *file, const void *buffer, DWORD size)
{
    return (DWORD)fwrite(buffer, 1, size, file->f);
}

extern "C" DWORD Sys_SeekFile(SysFile *file, LONG offset, int origin)
{
    int whence = origin == SYS_SEEK_CUR ? SEEK_CUR : origin == SYS_SEEK_END ? SEEK_END : SEEK_SET;
    if (fseek(file->f, offset, whence) != 0)
        return 0xffffffff;
    return (DWORD)ftell(file->f);
}

extern "C" DWORD Sys_GetFileSize(SysFile *file)
{
    long position = ftell(file->f);
    if (position < 0 || fseek(file->f, 0, SEEK_END) != 0)
        return 0xffffffff;
    long size = ftell(file->f);
    fseek(file->f, position, SEEK_SET);
    return size < 0 ? 0xffffffff : (DWORD)size;
}

extern "C" void Sys_FlushFile(SysFile *file)
{
    fflush(file->f);
}

extern "C" BOOL Sys_SaveFile(const char *path, const void *data, DWORD size)
{
    std::vector<std::string> parts = SplitGamePath(path);
    if (parts.empty())
        return FALSE;
    std::string host = PathForWriting(parts);
    if (!Platform_SaveFile(host.c_str(), data, size)) {
        Sys_Log("cannot save %s: %s", host.c_str(), SDL_GetError());
        return FALSE;
    }
    return TRUE;
}

extern "C" BOOL Sys_FileExists(const char *path)
{
    return !ResolveForReading(path).empty();
}

extern "C" BOOL Sys_DeleteFile(const char *path)
{
    // Only files in the user directory can be deleted.
    std::string host = FindUnder(s_userDir, SplitGamePath(path));
    if (host.empty() || !SDL_RemovePath(host.c_str()))
        return FALSE;
    s_dirCache.clear();
    return TRUE;
}

extern "C" void Sys_ListFiles(const char *directory, const char *pattern, SysListCallback callback, void *context)
{
    std::vector<std::string> parts = SplitGamePath(directory);
    std::map<std::string, std::string> names;
    for (const std::string *root : { &s_dataDir, &s_userDir }) {
        std::string dir = parts.empty() ? *root : FindUnder(*root, parts);
        if (dir.empty())
            continue;
        dir = WithSlash(dir);
        for (const auto &entry : ListDir(dir)) {
            SDL_PathInfo info;
            if (MatchPattern(entry.second, pattern) && SDL_GetPathInfo((dir + entry.second).c_str(), &info) &&
                info.type == SDL_PATHTYPE_FILE)
                names[entry.first] = entry.second;   // the user directory's copy wins
        }
    }
    for (const auto &name : names)
        if (!callback(name.second.c_str(), context))
            break;
}

// ---- settings ----------------------------------------------------------------------

namespace {

// The edition (install.sku), unless the data has no CountrySpecific folder
// for it and has one for a single other edition: the text and speech of the
// game are there. Copies of a Polish or American installation then start
// without editing the settings, which Android does not let the player do.
const char *InstalledSku()
{
    static const char *const skus[][2] = {
        { "EUROPE", "Europe" }, { "AMERICA", "Usa" }, { "JAPAN", "Japan" }, { "POLAND", "Poland" } };
    const char *configured = Platform_GetSetting("install.sku", "EUROPE");
    if (s_dataDir.empty())
        return configured;
    auto present = [](const char *folder) {
        std::string path = FindUnder(s_dataDir, { "CountrySpecific", folder });
        SDL_PathInfo info{};
        return !path.empty() && SDL_GetPathInfo(path.c_str(), &info) && info.type == SDL_PATHTYPE_DIRECTORY;
    };
    const char *found = NULL;
    for (const auto &sku : skus) {
        if (SDL_strcasecmp(sku[0], configured) == 0 && present(sku[1]))
            return configured;
        if (present(sku[1]))
            found = found == NULL ? sku[0] : "";
    }
    if (found == NULL || *found == 0)
        return configured;
    static bool logged;
    if (!logged)
        Sys_Log("install: no CountrySpecific folder for sku %s; the data is the %s edition", configured, found);
    logged = true;
    return found;
}

} // namespace

extern "C" const char *Sys_GetInstallSetting(const char *name)
{
    if (SDL_strcasecmp(name, "Game_HDPath") == 0 || SDL_strcasecmp(name, "Game_CDPath") == 0)
        return ".";
    if (SDL_strcasecmp(name, "Install_Version") == 0)
        return "Full";
    if (SDL_strcasecmp(name, "Language") == 0)
        return Platform_GetSetting("install.language", "English");
    if (SDL_strcasecmp(name, "Sku_Type") == 0)
        return InstalledSku();
    return "";
}

extern "C" int Sys_GetOption(const char *name, int fallback)
{
    return Platform_GetSettingInt(name, fallback);
}

extern "C" const char *Sys_GetOptionText(const char *name, const char *fallback)
{
    return Platform_GetSetting(name, fallback);
}

extern "C" BOOL Sys_SetOption(const char *name, int value)
{
    return Sys_SetOptionText(name, std::to_string(value).c_str());
}

extern "C" BOOL Sys_SetOptionText(const char *name, const char *value)
{
    std::string key = Lower(name);
    size_t dot = key.find('.');
    if (dot == std::string::npos)
        return FALSE;
    std::string text(value);
    if (!SaveSetting(s_userDir + "opencmr2.ini", key.substr(0, dot), key.substr(dot + 1), text)) {
        Sys_Log("could not save %s = %s: %s", name, text.c_str(), SDL_GetError());
        s_settings[key] = text;
        return FALSE;
    }
    return TRUE;
}
