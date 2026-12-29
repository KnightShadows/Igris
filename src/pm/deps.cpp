#include "deps.hpp"
#include "process.hpp"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <future>
#include <string>
#include <vector>

namespace igris::pm {

namespace {

std::string to_low(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string first_line(const std::string& s) {
    const std::string clean = strip_ansi(s);
    const auto nl = clean.find('\n');
    std::string line = (nl == std::string::npos) ? clean : clean.substr(0, nl);
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.back()))) line.pop_back();
    while (!line.empty() && std::isspace(static_cast<unsigned char>(line.front()))) line.erase(line.begin());
    return line;
}

DetectedRuntime probe_cli(const std::string& name,
                          const std::string& exe,
                          const std::vector<std::string>& args) {
    DetectedRuntime rt;
    rt.name = name;
    rt.arch = "x64";
    rt.source = "system";
    const auto r = run_process(exe, args, 8000);
    if (r.launched && r.exit_code == 0) {
        rt.present = true;
        rt.version = first_line(r.stdout_text.empty() ? r.stderr_text : r.stdout_text);
        rt.location = exe;
    }
    return rt;
}

} // namespace

std::vector<DetectedRuntime> detect_system_runtimes() {
    std::vector<DetectedRuntime> out;

    // 1. Microsoft Visual C++ Redistributable (x64 System32 DLL check)
    {
        DetectedRuntime vc;
        vc.name = "vcruntime";
        vc.arch = "x64";
        vc.source = "system";
#ifdef _WIN32
        const std::filesystem::path dll = "C:\\Windows\\System32\\vcruntime140.dll";
        if (std::filesystem::exists(dll)) {
            vc.present = true;
            vc.version = "14.x (v140)";
            vc.location = dll.string();
        }
#endif
        out.push_back(std::move(vc));
    }

    // 2. Probe common developer runtimes concurrently to minimize CLI latency.
    std::vector<std::future<DetectedRuntime>> futs;
    futs.reserve(6);
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("dotnet", "dotnet", {"--version"}); }));
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("python", "python", {"--version"}); }));
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("node", "node", {"--version"}); }));
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("java", "java", {"-version"}); }));
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("git", "git", {"--version"}); }));
    futs.push_back(std::async(std::launch::async, [] { return probe_cli("ffmpeg", "ffmpeg", {"-version"}); }));
    for (auto& f : futs) {
        out.push_back(f.get());
    }
    return out;
}

int sync_detected_runtimes(PackageDB& db) {
    int count = 0;
    for (const auto& rt : detect_system_runtimes()) {
        if (!rt.present) continue;
        DependencyRecord d;
        d.name = rt.name;
        d.version = rt.version;
        d.arch = rt.arch;
        d.location = rt.location;
        d.source = rt.source;
        d.ownership = "pre-existing"; // Safe default: never auto-remove pre-existing runtimes.
        d.detection_info = "auto-detected via system scan";
        if (db.upsert_dependency(d) > 0) ++count;
    }
    return count;
}

std::vector<std::string> infer_known_runtimes(const std::string& package_id_or_name) {
    const std::string k = to_low(package_id_or_name);
    std::vector<std::string> deps;
    if (k.find("vscode") != std::string::npos ||
        k.find("visualstudiocode") != std::string::npos ||
        k.find("python") != std::string::npos ||
        k.find("node") != std::string::npos ||
        k.find("git") != std::string::npos ||
        k.find("blender") != std::string::npos ||
        k.find("vlc") != std::string::npos ||
        k.find("ffmpeg") != std::string::npos ||
        k.find("obs") != std::string::npos) {
        deps.emplace_back("vcruntime");
    }
    return deps;
}

} // namespace igris::pm
