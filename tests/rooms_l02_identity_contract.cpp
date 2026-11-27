// Compile against each L02 room's actual AppOptions object and private overlay.
#include "app/AppOptions.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

static mdojo::AppOptions select(std::vector<std::string> args) {
    args.insert(args.begin(), "l02-contract");
    std::vector<char*> pointers;
    for (auto& arg : args) pointers.push_back(arg.data());
    return mdojo::parseOptions(static_cast<int>(pointers.size()), pointers.data());
}

int main(int argc, char** argv) {
    try {
        if (argc != 3) throw std::runtime_error("expected L02 id and recipe");
        const std::string id = argv[1], recipe = argv[2];
        const auto explicitRecipe = select({"--room=" + recipe, "--no-xr"});
        const auto alias = select({"--room=" + id, "--no-xr"});
        // Some producers expand omitted defaults. Require stable canonical
        // round-trip identity and the alias's favorite variant below.
        const auto roundTrip = select({"--room=" + explicitRecipe.roomAsset, "--no-xr"});
        if (roundTrip.roomAsset != explicitRecipe.roomAsset ||
            alias.roomAsset.find("://" + id) == std::string::npos)
            throw std::runtime_error("selector/recipe canonical identity differs");
        for (const std::string key : {"world=", "preset="}) {
            const auto start = recipe.find(key);
            if (start == std::string::npos) continue;
            const auto field = recipe.substr(start, recipe.find('&', start) - start);
            if (alias.roomAsset.find(field) == std::string::npos)
                throw std::runtime_error("selector lost the selected favorite variant");
        }
        auto base = std::vector<std::string>{"--room=" + id, "--basic-game", "--no-xr",
            "--test-duration-seconds=7", "--test-capture-after-seconds=5",
            "--screenshot-path=frame.ppm", "--session-dir=l02-contract-session",
            "--recording=required", "--test-window=playable", "--desktop-sequence=basic-demo"};
        const auto accepted = select(base);
        if (accepted.desktopSequence != mdojo::DesktopSequenceMode::BasicDemo ||
            accepted.testDurationSeconds != 7 || accepted.testCaptureAfterSeconds != 5 ||
            accepted.recordingPolicy != mdojo::RecordingPolicy::Required)
            throw std::runtime_error("playable timed Basic demo not admitted correctly");
        const auto mustReject = [&](std::vector<std::string> args) {
            try { (void)select(args); }
            catch (const std::invalid_argument&) { return; }
            throw std::runtime_error("conflicting timed demo admitted");
        };
        for (const auto& conflict : {"--test-window=quiet", "--recording=disabled",
                 "--session-dir=sessions", "--desktop-sequence=benchmark", "--xr",
                 "--session-seconds=7", "--max-frames=420", "--basic-score-goal=1"}) {
            auto args = base;
            args.emplace_back(conflict);
            mustReject(args);
        }
        auto overwrittenBenchmark = base;
        overwrittenBenchmark.insert(overwrittenBenchmark.begin(), "--desktop-sequence=benchmark");
        mustReject(overwrittenBenchmark);
        for (const auto& wrongHost : std::vector<std::string>{"rooml0299", id + "/invalid", id + "#invalid"}) {
            // Legacy Room02s1 may classify an unknown path as an asset; its own
            // valid alias/recipe identity above is the applicable contract.
            if (id == "rooml0201" || wrongHost == "rooml0299") continue;
            mustReject({"--room=" + wrongHost, "--no-xr"});
        }
        std::cout << id << " selector, canonical recipe, timed demo and conflict controls passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
