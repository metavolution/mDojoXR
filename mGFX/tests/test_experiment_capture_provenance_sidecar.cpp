#include "../../3dEpiSculpTMorph/ExperimentCaptureProvenance.h"

#include "../../3dEpiSculpTMorph/ExperimentSidecarPublication.h"

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <barrier>
#include <thread>
#include <vector>
#include <charconv>
#include <locale>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>

using namespace epi_sculpt;

namespace {
std::string readFile(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(input), {}};
}

struct FaultIo : detail::ExperimentSidecarIo {
    enum class Failure { None, Open, Write, Close, Rename } failure = Failure::None;
    std::filesystem::path fixedCandidate;
    unsigned collisions = 0;
    unsigned reservations = 0;
    unsigned renames = 0;
    bool closed = false;

    std::filesystem::path scratchPath(const std::filesystem::path& parent) {
        ++reservations;
        if (reservations <= collisions) return fixedCandidate;
        return ExperimentSidecarIo::scratchPath(parent);
    }
    void open(std::ofstream& stream, const std::filesystem::path& path) {
        if (failure == Failure::Open) throw std::ios_base::failure("injected open");
        ExperimentSidecarIo::open(stream, path);
    }
    void write(std::ofstream& stream, std::string_view json) {
        if (failure == Failure::Write) {
            ExperimentSidecarIo::write(stream, json.substr(0, json.size() / 2));
            throw std::ios_base::failure("injected partial write");
        }
        ExperimentSidecarIo::write(stream, json);
    }
    void close(std::ofstream& stream) {
        ExperimentSidecarIo::close(stream);
        // Model a delayed error reported by close after the file was written.
        if (failure == Failure::Close) throw std::ios_base::failure("injected close");
        closed = true;
    }
    void rename(const std::filesystem::path& from,
                const std::filesystem::path& to, std::error_code& error) {
        assert(closed);
        ++renames;
        if (failure == Failure::Rename) {
            error = std::make_error_code(std::errc::permission_denied);
            return;
        }
        ExperimentSidecarIo::rename(from, to, error);
    }
};

void testPublication(const std::filesystem::path& directory,
                     const ExperimentCaptureProvenance& provenance, bool observeReplacements) {
    const auto path = directory / "capture.experiment.json";
    const auto original = serializeExperimentCaptureProvenanceJson(provenance);
    const auto foreign = directory / ".foreign-reservation";
    std::filesystem::create_directory(foreign);
    { std::ofstream file(foreign / "sentinel"); file << "foreign"; }
    // An old/shared .tmp is never ours to truncate or delete.
    { std::ofstream file(path.string() + ".tmp"); file << "legacy"; }
    const auto entryCount = [&] {
        return std::distance(std::filesystem::directory_iterator(directory),
                             std::filesystem::directory_iterator{});
    };
    const auto baselineEntries = entryCount();
    for (auto failure : {FaultIo::Failure::Open, FaultIo::Failure::Write,
                         FaultIo::Failure::Close, FaultIo::Failure::Rename}) {
        FaultIo io;
        io.failure = failure;
        assert(!detail::publishExperimentSidecar(path, "{\"new\":true}", io));
        assert(readFile(path) == original);
        assert(entryCount() == baselineEntries);
        assert(io.renames == (failure == FaultIo::Failure::Rename ? 1U : 0U));
    }
    FaultIo collision;
    collision.fixedCandidate = foreign;
    collision.collisions = 2;
    assert(detail::publishExperimentSidecar(path, original, collision));
    assert(collision.reservations == 3);
    FaultIo exhausted;
    exhausted.fixedCandidate = foreign;
    exhausted.collisions = detail::kSidecarReservationAttempts;
    assert(!detail::publishExperimentSidecar(path, "replacement", exhausted));
    assert(exhausted.reservations == detail::kSidecarReservationAttempts);
    assert(exhausted.renames == 0);
    assert(readFile(path) == original);
    assert(readFile(foreign / "sentinel") == "foreign");
    assert(entryCount() == baselineEntries);

    // Real concurrent callers, each with distinguishable full JSON. Optional
    // continuous observation also tests the filesystem's atomic-rename contract
    // (some FUSE mounts expose a missing target during replacement).
    constexpr unsigned count = 8;
    std::vector<std::string> expected{original};
    for (unsigned i = 0; i < count; ++i) {
        auto next = provenance;
        next.generation += i + 1;
        expected.push_back(serializeExperimentCaptureProvenanceJson(next));
    }
    std::barrier start(static_cast<std::ptrdiff_t>(count + 1));
    std::atomic<unsigned> completed{0};
    std::vector<std::thread> writers;
    for (unsigned i = 0; i < count; ++i) {
        writers.emplace_back([&, i] {
            auto next = provenance;
            next.generation += i + 1;
            start.arrive_and_wait();
            for (unsigned iteration = 0; iteration < 8; ++iteration)
                assert(writeExperimentCaptureProvenanceSidecar(path, next));
            completed.fetch_add(1);
        });
    }
    start.arrive_and_wait();
    if (observeReplacements) do {
        const auto observed = readFile(path);
        if (std::find(expected.begin(), expected.end(), observed) == expected.end()) {
            std::fprintf(stderr, "Unexpected publication (%zu bytes): %s\n", observed.size(), observed.c_str());
            std::abort();
        }
    } while (completed.load() != count);
    for (auto& writer : writers) writer.join();
    const auto final = readFile(path);
    assert(std::find(expected.begin() + 1, expected.end(), final) != expected.end());
    assert(entryCount() == baselineEntries);
    assert(readFile(foreign / "sentinel") == "foreign");
    assert(readFile(path.string() + ".tmp") == "legacy");
}
} // namespace

int main(int argc, char** argv) {
    assert(argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--observe-replacements"));
    const bool observeReplacements = argc == 2;
    ExperimentCaptureProvenance provenance{};
    provenance.experimentId = "sprinkler-rainbow";
    provenance.generation = 9U;
    provenance.resetEpoch = 2U;
    provenance.sourceStateIdentity = 77U;
    provenance.simulationTime = 0.125f;
    provenance.palette = {
        ExperimentScientificPaletteMode::TopologyDiverging, 1.25f, 0.80f};
    provenance.resourceCount = 2U;
    provenance.schemaVersions[0] = 3U;
    provenance.schemaVersions[1] = 5U;
    provenance.hasSprinklerReplayIdentity = true;
    provenance.sprinklerReplay = {1U, 101U, 202U, 17U};
    assert(provenance.valid());

    const std::string json = serializeExperimentCaptureProvenanceJson(provenance);
    assert(!json.empty());
    assert(json.find("\"mode\": \"topology-diverging\"") != std::string::npos);
    const auto number = [](const std::string& text, const char* field) {
        const std::string key = std::string("\"") + field + "\": ";
        const auto pos = text.find(key);
        assert(pos != std::string::npos);
        float value = 0;
        const char* begin = text.data() + pos + key.size();
        const auto result = std::from_chars(begin, text.data() + text.size(), value);
        assert(result.ec == std::errc{});
        assert(result.ptr < text.data() + text.size()
            && (*result.ptr == ',' || *result.ptr == '\n'));
        return value;
    };
    assert(number(json, "exposure") == provenance.palette.exposure);
    assert(number(json, "gamma") == provenance.palette.gamma);
    struct CommaLocale : std::numpunct<char> {
        char do_decimal_point() const override { return ','; }
    };
    const auto previousLocale = std::locale();
    std::locale::global(std::locale(previousLocale, new CommaLocale));
    auto precise = provenance;
    precise.simulationTime = 1.2345678e-8f;
    precise.palette.exposure = std::nextafter(1.0f, 2.0f);
    const auto preciseJson = serializeExperimentCaptureProvenanceJson(precise);
    std::locale::global(previousLocale);
    assert(number(preciseJson, "simulationTime") == precise.simulationTime);
    assert(number(preciseJson, "exposure") == precise.palette.exposure);
    precise.palette.mode = static_cast<ExperimentScientificPaletteMode>(255);
    assert(serializeExperimentCaptureProvenanceJson(precise).empty());

    ExperimentResourceManifest manifest{};
    manifest.resourceCount = 1; manifest.generation = 3;
    manifest.resetEpoch = 4; manifest.sourceStateIdentity = 5;
    auto& desc = manifest.resources[0].descriptor;
    desc.id.value = 0; desc.role = ExperimentResourceRole::Observation;
    desc.kind = ExperimentResourceKind::ObservationMetadata;
    desc.shape = ExperimentResourceShape::Metadata;
    desc.schemaVersion = 1; desc.generation = 3; desc.resetEpoch = 4;
    desc.sourceStateIdentity = 5;
    ExperimentCaptureProvenance retained;
    {
        std::string lookup = "lenia";
        retained = makeExperimentCaptureProvenance(lookup, manifest);
        lookup.assign(1000, 'x');
    }
    assert(retained.valid());
    assert(retained.experimentId == "continuous-cellular-automata");
    assert(retained.experimentId.data()
        == findExperimentCatalogEntry("lenia")->id.data());
    assert(json.find("\"acceptedSimulationStep\": 17") != std::string::npos);
    assert(json.find("\"resourceSchemaVersions\": [3, 5]") != std::string::npos);

    detail::ExperimentSidecarIo scratchNames;
    const auto directory = scratchNames.scratchPath(std::filesystem::current_path());
    assert(std::filesystem::create_directory(directory));
    const auto path = directory / "capture.experiment.json";
    std::error_code error;
    assert(writeExperimentCaptureProvenanceSidecar(path, provenance));
    std::ifstream input(path, std::ios::binary);
    const std::string persisted((std::istreambuf_iterator<char>(input)), {});
    assert(persisted == json);
    assert(!std::filesystem::exists(path.string() + ".tmp"));
    input.close();
    testPublication(directory, provenance, observeReplacements);
    std::filesystem::remove_all(directory, error);

    provenance.sprinklerReplay.configurationIdentity = 0U;
    assert(serializeExperimentCaptureProvenanceJson(provenance).empty());
    return 0;
}
