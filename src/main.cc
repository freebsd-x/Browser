// Browser — the desktop's web browser.
//
// Pages open in our own engine, sdk/xweb, built in from its viewer: sandboxed like
// the other built-in apps, fetching through the compositor's broker. What it can't do
// yet (scripts, forms, cookies) is a click away: "Open in Chromium" asks the shell to
// start this program again with a "chromium:" target, and then it runs Chromium as a
// Wayland app through xwayland-bridge, or says what's missing.
//
//   browser [--open] <path or URL>            our engine
//   browser [--open] chromium:<path or URL>   Chromium
//
// Chromium runs with its own process sandbox, not under the app sandbox: it needs
// the network and files to do its job. So it's started before ours would close.

#include "xkit/application.h"
#include "xkit/widget.h"
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <unistd.h>
#include <vector>

using namespace fbx::xkit;

namespace {

// What Chromium may be asked to open. This comes from whoever asked to open a
// file, so nothing else gets through: an argument like --renderer-cmd-prefix=…
// would have it run a command.
bool openable(std::string_view target) {
    return target.starts_with("/") || target.starts_with("https://") ||
           target.starts_with("http://") || target.starts_with("file://");
}

constexpr std::string_view kChromium = "chromium:";

std::string rawTarget(int argc, char** argv) {
    std::string target;
    for (int i = 1; i < argc; ++i) {
        std::string_view arg = argv[i];
        if (arg == "--open") {
            if (i + 1 < argc) target = argv[++i];
        } else if (target.empty()) {
            target = arg;
        }
    }
    return target;
}

std::string findEngine() {
    if (const char* chosen = std::getenv("FBX_BROWSER_ENGINE"))
        return ::access(chosen, X_OK) == 0 ? chosen : "";
    for (const char* candidate : {"/usr/local/bin/chrome", "/usr/local/bin/chromium"})
        if (::access(candidate, X_OK) == 0) return candidate;
    return {};
}

// Chromium opens a download, its folder and a mailto: link with "xdg-open" and "xdg-email",
// which look for another desktop's programs: they're xopen here, found first.
void useXopen() {
    const int mib[] = {CTL_KERN, KERN_PROC, KERN_PROC_PATHNAME, -1};
    char own[PATH_MAX];
    size_t size = sizeof own;
    std::string open = "/usr/local/bin/xopen";
    if (::sysctl(mib, 4, own, &size, nullptr, 0) == 0) {
        const std::string beside = std::string(own).substr(0, std::string(own).rfind('/') + 1) + "xopen";
        if (::access(beside.c_str(), X_OK) == 0) open = beside;
    }
    const char* run = std::getenv("XDG_RUNTIME_DIR");      // (the user's alone)
    if (!run || run[0] != '/' || ::access(open.c_str(), X_OK) != 0) return;
    const std::string dir = std::string(run) + "/fbx-open";
    struct stat st{};
    (void)::mkdir(dir.c_str(), 0700);
    if (::lstat(dir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::getuid() || (st.st_mode & 022)) return;
    for (const char* name : {"/xdg-open", "/xdg-email"}) {
        const std::string link = dir + name, fresh = link + "." + std::to_string(::getpid());
        if (::symlink(open.c_str(), fresh.c_str()) != 0 || ::rename(fresh.c_str(), link.c_str()) != 0) return;
    }
    const char* path = std::getenv("PATH");
    ::setenv("PATH", (dir + ":" + (path && *path ? path : "/usr/bin:/bin:/usr/local/bin")).c_str(), 1);
    ::setenv("BROWSER", open.c_str(), 0);
}

void runEngine(const std::string& engine, const std::string& target) {
    std::vector<std::string> args{
        engine,
        "--ozone-platform=wayland",
        "--disable-gpu",            // frames go through shared memory: the bridge's tested path
        "--enable-wayland-ime",     // Hangul, kana: from the desktop's input method, by the bridge
        "--wayland-text-input-version=3",
        "--no-first-run",
        "--no-default-browser-check",
    };
    if (const char* extra = std::getenv("FBX_BROWSER_ARGS")) args.emplace_back(extra);
    if (!target.empty()) {
        args.emplace_back("--");    // whatever follows is a page to open, never a switch
        args.push_back(target);
    }
    std::vector<char*> argv;
    for (auto& a : args) argv.push_back(a.data());
    argv.push_back(nullptr);

    ::setenv("WAYLAND_DISPLAY", "wayland-0", 0);
    ::unsetenv("DISPLAY");
    useXopen();
    ::execv(engine.c_str(), argv.data());
}

}  // namespace

int webViewMain(int argc, char** argv);   // sdk/xweb/tools/xweb_view.cc

int main(int argc, char** argv) {
    std::string target = rawTarget(argc, argv);
    if (!target.starts_with(kChromium)) return webViewMain(argc, argv);

    target = target.substr(kChromium.size());
    if (!openable(target)) target.clear();
    const std::string engine = findEngine();
    if (!engine.empty()) runEngine(engine, target);

    // Still here: no engine, or it couldn't start.
    auto message = std::make_shared<TextWidget>(
        engine.empty() ? "The web browser isn't installed." : "The web browser couldn't start.", textSize(TextRole::Subtitle));
    auto hint = std::make_shared<TextWidget>(
        engine.empty() ? "Install the chromium package to browse the web." : engine, textSize(TextRole::Body));
    hint->setColor(ThemeRole::TextSecondary);
    auto root = std::make_shared<FlexColumn>(std::vector<std::shared_ptr<Widget>>{
        message,
        std::make_shared<Spacer>(1, 8),
        hint,
    });
    root->setBackgroundColor(ThemeRole::Background);
    root->setPadding(24);
    return XApplication::Run(root, "/tmp/freebsdx.sock", false, false, [](XBusClient&) {
        XApplication::setTitle("Web Browser");
    });
}
