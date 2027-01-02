#include "server/Config.hpp"
#include "util/Log.hpp"
#include "util/ThreadName.hpp"
#include "main/ServerLog.hpp"
#include "server/Server.hpp"
#include "protocol/Version.hpp"
#include "util/TaskGroup.hpp"
#include "world/level/block/BlockCatalog.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <atomic>
#include <csignal>
#include <cstring>
#include <exception>
#include <mutex>
#include <vector>
#include <filesystem>
#include <iostream>
#include <string>
#include <thread>

using namespace perlin::server;
using perlin::Log;
using perlin::LogError;
using perlin::LogWarn;
using perlin::NameThisThread;

namespace {
    std::atomic<Server*> g_server{nullptr};
    std::atomic<bool> g_stopped{false};

    void OnSignal(int) {
        if (Server* s = g_server.load())
            s->RequestStop();
    }

    // A crash still saves what it can: the world, the players and the level, then the process dies
    // the way it would have.
    void OnCrash(int sig) {
        std::signal(sig, SIG_DFL);
        if (Server* s = g_server.load()) {
            LogError("perlite", "Crashed (signal {})", sig);
            s->saver.EmergencySave();
        }
        std::raise(sig);
    }

    [[noreturn]] void OnTerminate() {
        if (Server* s = g_server.load()) {
            LogError("perlite", "Crashed (uncaught exception)");
            s->saver.EmergencySave();
        }
        std::abort();
    }

#ifdef _WIN32
    // Closing the console window, logging off or shutting down gives the process a few seconds:
    // the tick loop stops and saves the world in them.
    BOOL WINAPI OnConsoleEvent(DWORD event) {
        Server* s = g_server.load();
        if (!s)
            return FALSE;
        s->RequestStop();
        if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT)
            return TRUE;
        for (int i = 0; i < 90 && !g_stopped.load(); i++)
            Sleep(50);
        return TRUE;
    }

    LONG WINAPI OnUnhandledException(EXCEPTION_POINTERS*) {
        if (Server* s = g_server.load()) {
            LogError("perlite", "Crashed (unhandled exception)");
            s->saver.EmergencySave();
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
#endif
}

int main(int argc, char** argv) {
    // The console thread waits for a line until the very end. With the C streams it would hold the lock
    // of the input meanwhile, and a stopped server could not exit before someone pressed Enter.
    std::ios::sync_with_stdio(false);
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    std::string dir = ".";
    int port = 0;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--data" && i + 1 < argc)
            dir = argv[++i];
        else if (a == "--port" && i + 1 < argc)
            port = std::atoi(argv[++i]);
        else if (a == "--no-wizard")
            continue; // accepted for old scripts; there is no wizard any more
        else if (a == "--print-default-properties") {
            std::cout << ServerConfig::FirstRun().PropertiesText();
            return 0;
        } else if (a == "--help" || a == "-h") {
            std::cout
                << "perlite [--data <dir>] [--port <n>]\n"
                   "  reads <dir>/server.properties (a commented default is written if it is missing),\n"
                   "  allowlist.json, permissions.json and plugins from <dir>/plugins\n";
            return 0;
        }
    }
    std::filesystem::create_directories(dir);
    NameThisThread("Server thread");
    StartServerLog(dir + "/logs");
    Log("perlite", "Starting Minecraft: Bedrock Edition server version {} (protocol {})",
        perlin::kBedrockVersion, perlin::kBedrockProtocol);
    Log("perlite", "Loading properties");

    const std::string propsPath = dir + "/server.properties";
    const bool hadProps = std::filesystem::exists(propsPath);
    const bool hadLegacy = std::filesystem::exists(dir + "/server.json");
    std::string error;
    ServerConfig config = ServerConfig::LoadDirectory(dir, &error);
    if (!error.empty()) {
        LogError("perlite", "{}", error);
        return 2;
    }
    if (!hadProps && !hadLegacy) {
        config = ServerConfig::FirstRun();
        if (config.SaveProperties(propsPath))
            Log("perlite", "No server.properties found, wrote the default one to {}", propsPath);
        else
            LogWarn("perlite", "Could not write {}; starting with the default settings", propsPath);
    }
    config.dataDir = dir;
    config.nethernet = true;
    config.loopbackOnly = false;

    if (config.blockDataDir.empty() && argc > 0) {
        const std::filesystem::path beside = std::filesystem::path(argv[0]).parent_path() / "data";
        if (!BlockCatalog::FindBlockData(beside.string()).empty())
            config.blockDataDir = beside.string();
    }
    if (config.pluginDir.empty())
        config.pluginDir = dir + "/plugins";
    if (port > 0)
        config.port = static_cast<uint16_t>(port);
    std::filesystem::create_directories(config.pluginDir);

    Server server(config);
    if (!server.Start(error)) {
        LogError("perlite", "Cannot start: {}", error);
        return 1;
    }
    g_server = &server;
    std::signal(SIGINT, OnSignal);
    std::signal(SIGTERM, OnSignal);
#ifdef SIGHUP
    std::signal(SIGHUP, OnSignal); // the terminal was closed
#endif
    for (int sig : {SIGSEGV, SIGFPE, SIGILL, SIGABRT})
        std::signal(sig, OnCrash);
#ifdef SIGBUS
    std::signal(SIGBUS, OnCrash);
#endif
    std::set_terminate(OnTerminate);
#ifdef _WIN32
    SetConsoleCtrlHandler(OnConsoleEvent, TRUE);
    SetUnhandledExceptionFilter(OnUnhandledException);
#endif

    struct ConsoleInput {
        std::mutex mutex;
        std::vector<std::string> lines;
    };
    const auto input = std::make_shared<ConsoleInput>();
    std::thread([input] {
        NameThisThread("Console");
        std::string line;
        while (std::getline(std::cin, line)) {
            std::lock_guard lock(input->mutex);
            input->lines.push_back(line);
        }
    }).detach();

    using clock = std::chrono::steady_clock;
    auto next = clock::now();
    while (!server.StopRequested()) {
        {
            std::vector<std::string> pending;
            {
                std::lock_guard lock(input->mutex);
                pending.swap(input->lines);
            }
            for (const std::string& l : pending)
                server.RunConsoleCommand(l);
        }
        server.Tick();
        next += server.rate.Delay();
        const auto now = clock::now();
        if (next < now) {
            server.rate.NoteLag(std::chrono::duration_cast<std::chrono::milliseconds>(now - next));
            next = now;
        } else
            std::this_thread::sleep_until(next);
    }
    server.Stop();
    g_server = nullptr;
    g_stopped = true;
    perlin::ProcessTasks().Shutdown();
    return 0;
}
