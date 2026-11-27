// Real naming/fan-out contract; allocation failures belong only to this binary.
// Linux stderr capture proves the injected failure was caught in path preparation.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <new>
#include <sstream>
#include <stdexcept>
#include <string>

#include <unistd.h>

#include "persistence/SessionOutcome.h"

namespace {

using namespace mdojo;

enum class FaultKind { Standard, Other };
struct PathAllocationFailure final : std::bad_alloc {
    const char* what() const noexcept override { return "sidecar destination probe"; }
};
struct OtherPathFailure {};

struct Allocation {
    void* pointer = nullptr;
    std::size_t bytes = 0;
    std::size_t ordinal = 0;
};

struct Probe {
    static constexpr std::size_t kCapacity = 4096;
    std::array<Allocation, kCapacity> allocations{};
    const char* target = nullptr;
    std::size_t targetBytes = 0;
    std::size_t count = 0;
    std::size_t selected = 0;
    std::size_t selectedBytes = 0;
    std::size_t failAt = 0;
    std::size_t expectedBytes = 0;
    FaultKind kind = FaultKind::Standard;
    bool enabled = false;
    bool overflow = false;
    bool fired = false;
    bool sizeMatched = false;
};

Probe probe;

void* allocate(std::size_t bytes) {
    if (probe.enabled) {
        const auto ordinal = ++probe.count;
        if (probe.failAt == ordinal) {
            // Disarm before throwing: exception handling/diagnostics may allocate.
            probe.fired = true;
            probe.sizeMatched = bytes == probe.expectedBytes;
            probe.enabled = false;
            if (probe.kind == FaultKind::Standard) throw PathAllocationFailure{};
            throw OtherPathFailure{};
        }
    }
    void* memory = std::malloc(bytes == 0 ? 1 : bytes);
    if (!memory) throw std::bad_alloc{};
    // The healthy trace later compares object representations. Initialize its
    // storage so unused capacity/padding never contributes indeterminate bytes.
    if (probe.enabled) std::memset(memory, 0, bytes);
    if (probe.enabled && probe.failAt == 0) {
        if (probe.count <= Probe::kCapacity) {
            probe.allocations[probe.count - 1] = {memory, bytes, probe.count};
        } else {
            probe.overflow = true;
        }
    }
    return memory;
}

void release(void* memory) noexcept {
    if (memory && probe.enabled && probe.failAt == 0) {
        for (std::size_t i = 0; i < probe.count && i < Probe::kCapacity; ++i) {
            auto& allocation = probe.allocations[i];
            if (allocation.pointer != memory) continue;
            // Inspect only live allocated storage before free. Among exact
            // destination buffers, select the earliest allocation, not later
            // filesystem/encoder copies. No stack addresses or STL capacities
            // are assumed; the fault run must also confirm the diagnostic phase.
            if (allocation.bytes >= probe.targetBytes &&
                std::memcmp(memory, probe.target, probe.targetBytes) == 0 &&
                (probe.selected == 0 || allocation.ordinal < probe.selected)) {
                probe.selected = allocation.ordinal;
                probe.selectedBytes = allocation.bytes;
            }
            allocation.pointer = nullptr;
            break;
        }
    }
    std::free(memory);
}

bool expect(bool condition, const char* message) {
    if (!condition) std::fprintf(stderr, "FAIL: %s\n", message);
    return condition;
}

std::string readText(const std::string& path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream text;
    text << input.rdbuf();
    return text.str();
}

struct ProbeResult {
    std::size_t selected = 0;
    std::size_t bytes = 0;
    bool fired = false;
    bool sizeMatched = false;
    bool escaped = false;
    bool captureOk = false;
    bool overflow = false;
    std::string diagnostic;
};

template <typename Call>
ProbeResult probeCall(const std::string& destination, const std::string& logPath,
                      std::size_t failAt, std::size_t expectedBytes,
                      FaultKind kind, Call&& call) {
    ProbeResult result;
    std::FILE* log = std::fopen(logPath.c_str(), "w+b");
    if (!log) return result;
    std::fflush(stderr);
    const int saved = dup(STDERR_FILENO);
    if (saved < 0 || dup2(fileno(log), STDERR_FILENO) < 0) {
        if (saved >= 0) close(saved);
        std::fclose(log);
        return result;
    }
    probe = {};
    probe.target = destination.c_str();
    probe.targetBytes = destination.size() + 1;
    probe.failAt = failAt;
    probe.expectedBytes = expectedBytes;
    probe.kind = kind;
    probe.enabled = true;
    try {
        call();
    } catch (...) {
        result.escaped = true;
    }
    probe.enabled = false;
    result.selected = probe.selected;
    result.bytes = probe.selectedBytes;
    result.fired = probe.fired;
    result.sizeMatched = probe.sizeMatched;
    result.overflow = probe.overflow;
    std::fflush(stderr);
    result.captureOk = dup2(saved, STDERR_FILENO) >= 0;
    close(saved);
    result.captureOk &= std::fclose(log) == 0;
    result.diagnostic = readText(logPath);
    return result;
}

bool caughtAtPath(const ProbeResult& result, const char* kind, FaultKind fault) {
    const std::string expected = std::string(kind) + " summary path preparation threw: " +
        (fault == FaultKind::Standard ? "sidecar destination probe" : "unknown exception");
    return expect(result.captureOk && result.fired && result.sizeMatched &&
                      !result.escaped && result.diagnostic.find(expected) != std::string::npos,
                  "fault was not contained at the intended sidecar path boundary");
}

bool checkNamingOverload(const std::string& root, bool recorded, FaultKind kind) {
    const std::string directory = root + "/direct-" + (recorded ? "recorded-" : "rolling-") +
        (kind == FaultKind::Standard ? "standard/" : "other/") + std::string(80, 'p');
    std::filesystem::create_directories(directory);
    const std::string recording = recorded ? directory + "/origin.mdojoxr" : "";
    const std::string destination = recorded ? recording + ".combat.json" : directory + "/combat_last.json";
    int calls = 0;
    bool written = false;
    const auto call = [&] {
        written = writeSessionSidecar(recording, directory, "combat_last.json", ".combat.json",
            "direct", [&](const std::string& path) { ++calls; return path == destination; });
    };
    const auto trace = probeCall(destination, directory + "/trace.log", 0, 0, kind, call);
    if (!expect(trace.captureOk && !trace.escaped && !trace.overflow && trace.selected != 0 &&
                    trace.diagnostic.empty() && written && calls == 1,
                "healthy naming overload did not identify its destination allocation")) return false;
    calls = 0;
    written = true;
    const auto failure = probeCall(destination, directory + "/failure.log", trace.selected,
                                   trace.bytes, kind, call);
    return caughtAtPath(failure, "direct", kind) &&
        expect(!written && calls == 0, "path allocation failure reached the encoder or reported success");
}

struct Artifact {
    const char* name;
    const char* suffix;
    const char* last;
    const char* diagnosticKind;
};
constexpr std::array<Artifact, 5> artifacts{{
    {"combat", ".combat.json", "combat_last.json", "combat"},
    {"movement", ".movement.json", "movement_last.json", "movement"},
    {"achievements", ".achievements.json", "achievements_last.json", "achievements"},
    {"context", ".context.json", "context_last.json", "session context"},
    {"presentation", ".presentation.json", "presentation_last.json", "presentation evidence"},
}};

SessionOutcomeInput makeInput(const std::string& directory, bool recorded) {
    SessionOutcomeInput input;
    input.sessionDir = directory;
    input.completedSessionSteps = 2;
    input.durationSeconds = .5;
    std::snprintf(input.combat.mode, sizeof(input.combat.mode), "%s", "basic");
    input.combat.deflections = 2;
    input.combat.bestCombo = 2;
    input.context.gameplayDerivationRevision = kGameplayDerivationRevision;
    input.context.movementDerivationRevision = kMovementDerivationRevision;
    if (recorded) {
        input.recordingPath = directory + "/origin.mdojoxr";
        input.recordingSessionId = 9002;
        input.recordedTrackingFrames = input.completedSessionSteps;
        const std::string imagePath = directory + "/preview.ppm";
        std::ofstream image(imagePath, std::ios::binary);
        image << "P6\n1 1\n255\n\x10\x20\x30";
        image.close();
        if (!image) throw std::runtime_error("could not create presentation fixture");
        PresentationEvidence evidence;
        if (!describePublishedPresentationImage(imagePath, 1, evidence))
            throw std::runtime_error("could not describe presentation fixture");
        // Authored fixture metadata; no native/GPU capture acceptance is implied.
        evidence.effectiveGraphicsProfile = "desktop";
        evidence.effectiveGraphicsDetail = "high";
        evidence.qualityGeneration = 1;
        evidence.stylePublicationSha256 = std::string(64, 'a');
        input.presentationEvidence = evidence;
    }
    return input;
}

bool checkFanOut(const std::string& root, bool recorded, std::size_t failed, FaultKind kind) {
    const std::string directory = root + "/" + (recorded ? "recorded/" : "rolling/") +
        artifacts[failed].name + "/" + (kind == FaultKind::Standard ? "standard/" : "other/") +
        std::string(80, 'p');
    std::filesystem::create_directories(directory);
    auto input = makeInput(directory, recorded);
    const std::string careerPath = directory + "/career.json";
    CareerProfile prior;
    prior.sessionsPlayed = 7;
    prior.bestComboEver = 1;
    if (!writeCareerProfile(careerPath, prior)) return false;
    // Prime a complete previous set so calibration and injection both retire an
    // existing manifest. Earlier allocation counts must follow the same branch.
    if (!expect(writeSessionOutcome(input).allWritesSucceeded,
                "could not prime a complete fan-out fixture")) return false;
    if (!writeCareerProfile(careerPath, prior)) return false;
    const auto count = recorded ? artifacts.size() : artifacts.size() - 1;
    std::array<std::string, 5> paths, expected;
    for (std::size_t i = 0; i < count; ++i) {
        paths[i] = recorded ? input.recordingPath + artifacts[i].suffix
                            : directory + "/" + artifacts[i].last;
    }
    const std::string manifest = recorded ? input.recordingPath + ".outcome.json"
                                          : directory + "/outcome_last.json";
    const std::string logPath = directory + "/probe.log";
    SessionOutcomeResult result;
    const auto call = [&] { result = writeSessionOutcome(input); };
    const auto trace = probeCall(paths[failed], logPath, 0, 0, kind, call);
    if (!expect(trace.captureOk && !trace.escaped && !trace.overflow && trace.selected != 0 &&
                    trace.diagnostic.empty() && result.allWritesSucceeded,
                "healthy fan-out did not identify its destination allocation")) return false;
    for (std::size_t i = 0; i < count; ++i) {
        expected[i] = readText(paths[i]);
        if (!expect(!expected[i].empty(), "healthy fan-out artifact missing")) return false;
        if (!writeSidecarText(paths[i], "previous artifact\n")) return false;
    }
    if (!writeCareerProfile(careerPath, prior)) return false;
    const std::string careerBefore = readText(careerPath);
    const std::string manifestBefore = readText(manifest);
    const auto failure = probeCall(paths[failed], logPath, trace.selected, trace.bytes, kind, call);
    if (!caughtAtPath(failure, artifacts[failed].diagnosticKind, kind)) return false;
    const std::array<bool, 5> receipts{result.writes.combat, result.writes.movement,
        result.writes.achievements, result.writes.context, result.writes.presentationEvidence};
    for (std::size_t i = 0; i < count; ++i) {
        if (!expect(receipts[i] == (i != failed) &&
                        readText(paths[i]) == (i == failed ? "previous artifact\n" : expected[i]),
                    "path failure lost independent fan-out or overwrote the failed artifact")) return false;
    }
    if (!expect(!result.allWritesSucceeded && sessionOutcomeExitCode(result) != 0,
                "path failure reported overall success")) return false;
    if (failed == 4) {
        if (!expect(result.writes.manifest && result.writes.career &&
                        !result.writes.careerSkippedForUncommittedOutcome &&
                        readText(manifest) == manifestBefore && result.career.newBestCombo &&
                        result.career.profile.sessionsPlayed == prior.sessionsPlayed + 1 &&
                        readText(careerPath) == careerProfileJson(result.career.profile),
                    "optional path failure prevented an eligible core/career commit")) return false;
    } else if (!expect(!result.writes.manifest && !result.writes.career &&
                           result.writes.careerSkippedForUncommittedOutcome &&
                           !std::filesystem::exists(manifest) && readText(careerPath) == careerBefore &&
                           careerProfileJson(result.career.profile) == careerProfileJson(prior) &&
                           !result.career.newBestCombo && !result.career.newBestGrade &&
                           result.career.firstUnlockedMask == 0,
                       "core path failure retained a stale manifest or advanced career")) return false;

    // Admission gates must return before allocating any member destination.
    // Trace them without injection: an ordinal from the longer originating path
    // must never be reused to fault an unrelated replay career-read allocation.
    std::array<std::string, 5> beforeGate;
    for (std::size_t i = 0; i < count; ++i) beforeGate[i] = readText(paths[i]);
    const std::string currentCareer = readText(careerPath);
    const auto membersUnchanged = [&] {
        for (std::size_t i = 0; i < count; ++i)
            if (readText(paths[i]) != beforeGate[i]) return false;
        return readText(careerPath) == currentCareer;
    };
    const auto noMemberWrites = [&] {
        const auto& writes = result.writes;
        return !writes.combat && !writes.movement && !writes.achievements && !writes.context &&
            !writes.presentationEvidence && !writes.manifest && !writes.career;
    };
    const bool hadManifest = std::filesystem::exists(manifest);
    const std::string manifestAtReplay = readText(manifest);
    const auto originatingKind = input.context.interpretationKind;
    input.context.interpretationKind = SessionInterpretationKind::CurrentRuntimeReinterpretation;
    const auto replay = probeCall(paths[failed], logPath, 0, 0, kind, call);
    if (!expect(replay.captureOk && !replay.escaped && !replay.overflow && replay.selected == 0 &&
                    result.writes.allSkippedForReplay &&
                    noMemberWrites() && membersUnchanged() &&
                    std::filesystem::exists(manifest) == hadManifest && readText(manifest) == manifestAtReplay,
                "replay reached originating sidecar publication")) return false;
    input.context.interpretationKind = originatingKind;
    std::filesystem::remove(manifest);
    std::filesystem::create_directory(manifest);
    const auto blocked = probeCall(paths[failed], logPath, 0, 0, kind, call);
    return expect(blocked.captureOk && !blocked.escaped && !blocked.overflow && blocked.selected == 0 &&
                      result.writes.manifestInvalidationFailed && !result.writes.combat &&
                      noMemberWrites() && !result.allWritesSucceeded &&
                      std::filesystem::is_directory(manifest) && membersUnchanged(),
                  "failed manifest invalidation reached member publication");
}

} // namespace

void* operator new(std::size_t bytes) { return allocate(bytes); }
void* operator new[](std::size_t bytes) { return allocate(bytes); }
void operator delete(void* memory) noexcept { release(memory); }
void operator delete[](void* memory) noexcept { release(memory); }
void operator delete(void* memory, std::size_t) noexcept { release(memory); }
void operator delete[](void* memory, std::size_t) noexcept { release(memory); }

int main(int argc, char** argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: session_sidecar_path_contract <owned-fixture-dir>\n");
        return 1;
    }
    try {
        // Own only a child of the caller-supplied directory, never wipe the root.
        const std::string root = std::string(argv[1]) + "/sidecar-path-contract";
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        unsigned cases = 0;
        for (bool recorded : {false, true}) {
            for (FaultKind kind : {FaultKind::Standard, FaultKind::Other}) {
                if (!checkNamingOverload(root, recorded, kind)) return 1;
                ++cases;
                for (std::size_t artifact = 0; artifact < (recorded ? 5u : 4u); ++artifact) {
                    if (!checkFanOut(root, recorded, artifact, kind)) return 1;
                    ++cases;
                }
            }
        }
        std::filesystem::remove_all(root);
        std::printf("session_sidecar_path_contract: OK (%u cases)\n", cases);
        return 0;
    } catch (const std::exception& error) {
        probe.enabled = false;
        std::fprintf(stderr, "FAIL: unexpected fixture exception: %s\n", error.what());
    } catch (...) {
        probe.enabled = false;
        std::fprintf(stderr, "FAIL: unexpected nonstandard fixture exception\n");
    }
    return 1;
}
