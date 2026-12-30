#pragma once
#ifndef _WIN32
#include <sys/file.h>
#include <fcntl.h>
#endif

// OS releases ownership even if Hub exits during a directory swap.
class LibraryLock {
#ifdef _WIN32
    HANDLE handle;
#else
    int handle;
#endif
public:
    explicit LibraryLock(const Path &root) {
        const Path path = root / ".install.guard";
        require(!fs::is_symlink(path), "Unsafe library lock");
#ifdef _WIN32
        handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                             OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        require(handle != INVALID_HANDLE_VALUE, "Library busy or not writable");
#else
        handle = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
        require(handle >= 0, "Library is not writable");
        if (flock(handle, LOCK_EX | LOCK_NB)) {
            close(handle);
            throw std::runtime_error("Library busy");
        }
#endif
    }
    LibraryLock(const LibraryLock &) = delete;
    LibraryLock &operator=(const LibraryLock &) = delete;
    ~LibraryLock() {
#ifdef _WIN32
        CloseHandle(handle);
#else
        close(handle);
#endif
    }
};

static Path sibling(Path p, const char *suffixName) {
    p += suffixName;
    return p;
}

static void recoverSwap(const Path &dest) {
    const auto backup = sibling(dest, ".previous");
    const auto temp = sibling(dest, ".rollback");
    const auto lock = sibling(dest, ".lock");
    for (auto &p : {dest, backup, temp, lock})
        require(!fs::is_symlink(p), "Unsafe update path");
    if (fs::exists(temp)) {
        require(!installed(temp).empty(), "Unmanaged recovery folder");
        if (!fs::exists(dest))
            fs::rename(temp, dest);
        else {
            require(!fs::exists(backup) && !installed(dest).empty(), "Conflicting recovery folders");
            fs::rename(temp, backup);
        }
    }
    if (fs::is_regular_file(lock / ".hub-stage")) {
        if (!fs::exists(dest) && !installed(backup).empty())
            fs::rename(backup, dest);
        fs::remove_all(lock);
    }
}

static void rollbackPackage(const Path &dest) {
    recoverSwap(dest);
    auto prev = sibling(dest, ".previous"), temp = sibling(dest, ".rollback");
    auto current = readJson(dest / ".hub.json"), backup = readJson(prev / ".hub.json");
    require(!installed(dest).empty() && !installed(prev).empty() &&
            current.at("kind") == backup.at("kind") && current.at("host") == backup.at("host") &&
            current.value("target", "") == backup.value("target", "") &&
            lineOf(installed(dest)) == lineOf(installed(prev)), "No compatible backup");
    fs::rename(dest, temp);
    try {
        fs::rename(prev, dest);
        fs::rename(temp, prev);
    } catch (...) {
        recoverSwap(dest);
        throw;
    }
}

// Only inspect known package names, never execute a partially installed binary.
static void recoverLibrary(const Path &root) {
    LibraryLock guard(root);
    for (auto name : {"engines", "hub"}) {
        const auto parent = root / name;
        if (!fs::is_directory(parent) || fs::is_symlink(parent)) continue;
        std::set<Path> targets;
        const std::regex pattern(name == Str("engines")
            ? R"(^([0-9]+\.[0-9]+)(\.(lock|rollback))?$)"
            : R"(^([0-9]+\.[0-9]+\.[0-9]+)(\.(lock|rollback))?$)");
        for (auto &entry : fs::directory_iterator(parent)) {
            std::smatch match;
            auto file = entry.path().filename().u8string();
            if (std::regex_match(file, match, pattern))
                targets.insert(parent / match[1].str());
        }
        for (auto &dest : targets) {
            recoverSwap(dest);
            if (name != Str("engines") || installed(dest).empty()) continue;
            auto sdk = dest / "sdk";
            if (fs::is_directory(sdk) && !fs::is_symlink(sdk))
                for (auto target : {"linux", "windows", "switch", "native"}) {
                    recoverSwap(sdk / target);
                    if(fs::is_directory(sdk/target)&&!fs::is_symlink(sdk/target))recoverSwap(sdk/target/"aot");
                }
            for (auto part : {"core", "render", "audio", "physics", "ui", "editor", "player"}) {
#ifdef _WIN32
                Path module = dest / (Str("zephyra_") + part + ".dll");
#else
                Path module = dest / (Str("libzephyra_") + part + ".so");
#endif
                auto pending = sibling(module, ".pending");
                if (fs::is_regular_file(pending)) {
                    require(!fs::is_symlink(pending) && !fs::is_symlink(module), "Unsafe module");
                    if (fs::exists(module)) {
                        auto rejected = sibling(module, ".unverified");
                        require(!fs::exists(rejected), "Unresolved module update");
                        fs::rename(module, rejected);
                    }
                    fs::rename(pending, module);
                }
                recoverSwap(module);
            }
        }
    }
}
