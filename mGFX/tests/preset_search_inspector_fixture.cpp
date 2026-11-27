// Controlled catalog IO for the actual inspector translation unit. Controller,
// schema and codec code are real; no native host or preset-file IO is required.
#include "SculpturePresetLibrary.h"
#include "SculptureMorphSpace.h"
#include "SculptureResourcePaths.h"
#include "SculptureSerializer.h"
#include "SculptureMorphChoreographer.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <limits>
#include <utility>

namespace epi_sculpt {

namespace {
auto morphEndpoints() {
    SculptureProgramParams from{};
    from.worldScale = 1.0f;
    from.radiusScale = 0.4f;
    from.hueRotation = 0.9f;
    from.pre.scaleReal = 1.0f;
    from.pre.offsetReal = 0.0f;
    from.rotorAlpha = from.rotorBeta = from.rotorTheta4D = 0.0f;
    from.feedbackIterations = 2U;
    auto to = from;
    to.worldScale = 3.0f;
    to.radiusScale = 0.8f;
    to.hueRotation = 0.1f;
    to.pre.scaleReal = 9.0f;
    to.pre.offsetReal = 2.0f;
    to.feedbackIterations = 6U;
    return std::array{from, to};
}
}

bool SculpturePresetLibrary::reload(const std::filesystem::path& root, const std::filesystem::path&) {
    entries_.clear();
    const auto add = [&](std::string id, std::string title, std::string category,
                         std::string description, bool authored = true) {
        SculpturePresetAsset preset;
        preset.id = std::move(id);
        preset.title = std::move(title);
        preset.category = std::move(category);
        preset.description = std::move(description);
        preset.authoredOnDisk = authored;
        entries_.push_back(std::move(preset));
    };
    const auto neighbor = [&](const char* id, float scale) {
        add(id, std::string(id) + " title", "neighbors", "Controlled spatial program");
        entries_.back().params.worldScale = scale;
        entries_.back().revision = std::string("fixture-") + id;
    };
    if (root.filename() == "preset-path" || root.filename().string().starts_with("preset-path-json-")
        || root.filename().string().starts_with("preset-path-tour-")) {
        neighbor("start", 1.0f); neighbor("first", 3.0f);
        neighbor("second", 7.0f); neighbor("finish", 15.0f);
        for(auto& entry:entries_)entry.sourcePath=root/(entry.id+".epimode");
        const auto variant=root.filename().string();
        if(variant=="preset-path-tour-automation")entries_[1].macroAutomationJson="{}";
        if(variant=="preset-path-tour-recipe")++entries_[1].worldRecipe.instanceBudget;
        if(variant=="preset-path-tour-routing")for(auto& entry:entries_)entry.routingMap={"not-a-route"};
        if(variant=="preset-path-tour-state")entries_[0].state.time=std::numeric_limits<float>::quiet_NaN();
        if(variant=="preset-path-tour-pipe")entries_[0].id="start|injected";
        if (variant == "preset-path-json-bytes") {
            entries_[1].id = std::string{"first\"\\\n"} + '\0' + static_cast<char>(0xff);
            entries_[1].revision = std::string{"revision\t"} + '\0' + static_cast<char>(0x80);
            entries_[2].revision.clear();
        }
        return variant != "preset-path-json-undiscovered";
    }
    if(root.filename()=="path-tour-reopen"){
        const auto world=SculptureSerializer::loadWorldModeFromFile((root.parent_path()/"path-tour.epimode").string());
        if(!world || world->params.worldScale!=1 || world->presetName!="start" ||
           !world->hasResolvedWorldRecipe || !world->playlist.active || !world->playlist.paused ||
           world->playlist.loop || world->playlist.targetIndex!=0 || world->playlist.targets.size()!=4)
            throw std::runtime_error("exported tour failed actual WorldMode reader/policy");
        const std::array ids{"start","first","second","finish"};
        const std::array scales{1.0f,3.0f,7.0f,15.0f};
        SculptureMorphChoreographer playback(world->params);
        for(std::size_t i=0;i<ids.size();++i){
            const auto& cue=world->playlist.targets[i];
            if(cue.presetId!=ids[i] || cue.durationSeconds!=2.5f || cue.dwellSeconds!=1 ||
               cue.easing!=MorphEasing::Smoothstep)throw std::runtime_error("tour cue codec mismatch");
            SculpturePresetAsset entry;entry.id=ids[i];entry.params=world->params;entry.params.worldScale=scales[i];
            playback.addPlaylistAsset(entry,cue.durationSeconds,cue.dwellSeconds,cue.easing);
        }
        if(!playback.trySetTourPlaybackMode(world->playlist.playbackMode))
            throw std::runtime_error("tour playback policy refused");
        playback.restorePlaylistRuntime(0,false,true,0,true);
        playback.update(10);
        if(!playback.isPlaylistActive() || !playback.isPlaylistPaused() || playback.playlistLoops() ||
           playback.currentParams().worldScale!=1)throw std::runtime_error("paused tour moved");
        playback.togglePlaylistPause();
        for(unsigned tick=0;tick<400;++tick)playback.update(0.1f);
        if(playback.currentParams().worldScale!=15 || playback.isPlaylistActive())
            throw std::runtime_error("nonlooping tour did not finish at its last cue");
        neighbor("reopened",world->params.worldScale);
        return true;
    }
    if (root.filename() == "morph-study") {
        const auto endpoints = morphEndpoints();
        neighbor("from", 1.0f);
        entries_.back().params = endpoints[0];
        entries_.back().state.time = 0.125f;
        entries_.back().worldRecipe.instanceBudget = 12345U;
        entries_.back().worldRecipe.generatorHz = 17U;
        entries_.back().worldRecipe.materialBandCount = 7U;
        entries_.back().routingMap = {"lfo:sine -> hue:0.25"};
        entries_.back().revision = "from-revision";
        entries_.back().sourcePath = root / "from.epimode";
        const auto baseline = entries_.back();
        const auto append = [&](std::string id) -> SculpturePresetAsset& {
            entries_.push_back(baseline);
            auto& entry = entries_.back();
            entry.id = std::move(id);
            entry.params = endpoints[1];
            entry.state.time = 0.875f;
            entry.revision = "to-revision";
            entry.sourcePath = root / "to.epimode";
            return entry;
        };
        append("to");
        append("selector").params.inner = endpoints[0].inner == InnerMap::Square ? InnerMap::Identity : InnerMap::Square;
        append("budget").worldRecipe.instanceBudget = 12346U;
        append("cadence").worldRecipe.generatorHz = 18U;
        append("bands").worldRecipe.materialBandCount = 8U;
        append("routing").routingMap.clear();
        append("automation").macroAutomationJson = "{}";
        append("nonfinite").params.worldScale = std::numeric_limits<float>::quiet_NaN();
        append("canonical").canonicalFeedbackMode.emplace();
        append("implicit").presentationOwnership = SculpturePresentationOwnership::ImplicitField;
        append("dedicated").worldRecipe.delivery = WorldRecipeDelivery::DedicatedGeneratorRequired;
        append("quoted").revision = "line\nbreak";
        append("duplicate");
        append("duplicate");
        return true;
    }
    if (root.filename() == "morph-reopen-0" || root.filename() == "morph-reopen-half"
        || root.filename() == "morph-reopen-1") {
        const auto mode = SculptureSerializer::loadWorldModeFromFile((root / "variant.epimode").string());
        if (!mode) return false;
        const auto endpoints = morphEndpoints();
        const auto expected = root.filename() == "morph-reopen-0" ? endpoints[0]
            : root.filename() == "morph-reopen-1" ? endpoints[1]
            : SculptureMorphChoreographer::interpolateParams(endpoints[0], endpoints[1], 0.5f);
        if (mode->params != expected || mode->state.time != (root.filename() == "morph-reopen-1" ? 0.875f : 0.125f)
            || !mode->hasResolvedWorldRecipe || mode->resolvedWorldRecipe.instanceBudget != 12345U
            || mode->resolvedWorldRecipe.generatorHz != 17U || mode->resolvedWorldRecipe.materialBandCount != 7U
            || mode->routingMap != std::vector<std::string>{"lfo:sine -> hue:0.25"}) return false;
        neighbor("reopened", mode->params.worldScale);
        entries_.back().params = mode->params;
        return true;
    }
    if (root.filename() == "mutation-study") {
        neighbor("source", 1.2f);
        entries_.back().sourcePath = root / "original.epimode";
        entries_.back().state.time = 0.123456791f;
        entries_.back().routingMap = {"lfo:sine -> hue:0.25"};
        auto& params = entries_.back().params;
        params.radiusScale = 0.7f; params.chromaBreath = 0.3f; params.lumaDrift = 0.4f;
        params.hueRotation = 0.6f; params.latentW = 0.2f; params.topologyBlend = 0.5f;
        params.feedbackIterations = 4U;
        neighbor("nonfinite", std::numeric_limits<float>::quiet_NaN());
        neighbor("duplicate", 1.0f);
        neighbor("duplicate", 1.0f);
        neighbor("tab\tid", 1.0f);
        entries_.back().revision = "line\nbreak";
        neighbor("canonical", 1.0f);
        entries_.back().canonicalFeedbackMode.emplace();
        neighbor("implicit", 1.0f);
        entries_.back().presentationOwnership = SculpturePresentationOwnership::ImplicitField;
        return true;
    }
    if (root.filename() == "mutation-reopen") {
        const auto mode = SculptureSerializer::loadWorldModeFromFile((root / "variant.epimode").string());
        if (!mode) return false;
        neighbor("reopened", mode->params.worldScale);
        entries_.back().params = mode->params;
        entries_.back().state = mode->state;
        entries_.back().presentationOwnership = mode->presentationOwnership;
        entries_.back().worldRecipe = mode->resolvedWorldRecipe;
        entries_.back().routingMap = mode->routingMap;
        return true;
    }
    if (root.filename() == "selectable-study" || root.filename() == "selectable-study-reverse") {
        add("unique", "Hopf visible", "kinetic", "hopf", true);
        add("dupe", "Hopf duplicate", "kinetic", "hopf", true);
        add("dupe", "Other duplicate", "dimensional", "hidden", false);
        add("", "Hopf unnamed", "kinetic", "hopf", true);
        add("Case", "Hopf upper", "kinetic", "hopf", true);
        add("case", "Hopf lower", "dimensional", "hopf", true);
        if (root.filename() == "selectable-study-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "facet-study" || root.filename() == "facet-study-reverse") {
        add("one", "First", "kinetic", "hopf");
        add("two", "Second", "Kinetic", "hopf", false);
        add("three", "Third", "", "hopf");
        add("four", "Fourth", "line\tbreak", "hopf");
        if (root.filename() == "facet-study-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "bridge-details-study") {
        for (const auto& [id, value] : std::array{
                 std::pair{"from", 0U}, std::pair{"to", 8U}, std::pair{"bridge", 2U}}) {
            neighbor(id, float(value));
            auto& params = entries_.back().params;
            params.pre.offsetImag = float(value);
            params.audioSpectrum[2] = float(value);
            params.feedbackIterations = value;
        }
        return true;
    }
    if (root.filename() == "bridge-study" || root.filename() == "bridge-study-reverse") {
        neighbor("from", 0.0f);
        neighbor("to", 8.0f);
        neighbor("z-balance", 2.0f);
        neighbor("a-balance", 2.0f);
        neighbor("one", 1.0f);
        neighbor("four", 4.0f);
        neighbor("five", 5.0f);
        neighbor("six", 6.0f);
        neighbor("seven", 7.0f);
        neighbor("outside", 16.0f);
        neighbor("identical", 0.0f);
        neighbor("other-route", 2.0f);
        entries_.back().worldRecipe.generator = WorldGeneratorKind::HopfFibers;
        neighbor("other-selector", 2.0f);
        entries_.back().params.inner = entries_.back().params.inner == InnerMap::Identity
            ? InnerMap::Square : InnerMap::Identity;
        neighbor("canonical", 2.0f);
        entries_.back().canonicalFeedbackMode.emplace();
        neighbor("nonfinite", std::numeric_limits<float>::infinity());
        neighbor("duplicate", 2.0f);
        neighbor("duplicate", 2.0f);
        neighbor("impostor", 2.0f);
        entries_.back().title = "title-only";
        // A title-only endpoint fixture is outside the improvement interval.
        entries_.back().params.worldScale = 16.0f;
        neighbor("", 2.0f);
        if (root.filename() == "bridge-study-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "journeys" || root.filename() == "journeys-reverse") {
        neighbor("journey/a", 1.0f);
        entries_.back().params.pre.scaleReal = 0.0f;
        entries_.back().params.inner = InnerMap::Identity;
        const auto baseline = entries_.back().params;
        const auto append = [&](const char* id) -> SculpturePresetAsset& {
            neighbor(id, 1.0f);
            entries_.back().params = baseline;
            return entries_.back();
        };
        auto& b = append("journey/b");
        b.params.worldScale = 3.0f;
        b.params.pre.scaleReal = 1.0f;
        append("journey/selectors").params.inner = InnerMap::KaliSetOrbit;
        append("journey/route").worldRecipe.generator = WorldGeneratorKind::HopfFibers;
        append("journey/canonical").canonicalFeedbackMode.emplace();
        append("journey/nonfinite").params.worldScale = std::numeric_limits<float>::quiet_NaN();
        append("journey/duplicate").revision = "duplicate-first";
        append("journey/duplicate").revision = "duplicate-second";
        append("journey/impostor").title = "journey/title-only";
        append("journey/unsupported");
        if (root.filename() == "journeys-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "morph-all" || root.filename() == "morph-empty"
        || root.filename() == "morph-mixed" || root.filename() == "morph-mixed-reverse") {
        SculptureMorphSpace definitions;
        for (std::size_t bank = 0; bank < definitions.bankCount(); ++bank) {
            definitions.loadBank(bank);
            for (std::size_t corner = 0; corner < 4; ++corner) {
                const auto& id = definitions.activeBank()->cornerPresetNames[corner];
                if (root.filename() == "morph-all" || (bank == 0 && corner == 0
                    && root.filename() != "morph-empty")) {
                    add(id, "Resolved corner", "morph", "Exact corner reference");
                    entries_.back().revision = "fixture-morph-r1";
                } else if (bank == 0 && root.filename() != "morph-empty" && corner == 1) {
                    add(id, "Duplicate first", "morph", "Ambiguous corner reference");
                    add(id, "Duplicate second", "morph", "Ambiguous corner reference");
                } else if (bank == 0 && root.filename() != "morph-empty" && corner == 2) {
                    add("impostor-id", id, "morph", "Title cannot resolve a saved ID");
                }
            }
        }
        if (root.filename() == "morph-mixed-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "identity-forward" || root.filename() == "identity-reverse") {
        add("unique-id", "Unique identity sentinel", "identity", "One exact stable identity");
        entries_.back().revision = "identity-unique";
        entries_.back().routingMap = {"macro0 -> preScale : 0.25"};
        for (const auto* id : {"duplicate-a", "duplicate-b"}) {
            for (const int variant : {1, 2}) {
                const auto sentinel = std::string(id) + "-record-" + std::to_string(variant);
                add(id, sentinel, "identity", sentinel);
                entries_.back().revision = sentinel;
                entries_.back().params.worldScale = static_cast<float>(variant);
                entries_.back().routingMap = {
                    "macro0 -> preScale : " + std::to_string(variant)};
            }
        }
        // Model discovery order independently of the actual inspector resolver.
        if (root.filename() == "identity-reverse") std::reverse(entries_.begin(), entries_.end());
        return true;
    }
    if (root.filename() == "routes") {
        add("valid-routing", "Valid routing title", "routing", "Ordered authored map");
        entries_.back().revision = "fixture-routing-v1";
        entries_.back().routingMap = {
            "latentLFO -> latentW : 0.5", "macro:warp -> smoothstep * -0.25 / slew:0.1 -> preScale",
            "latentLFO -> latentW : 0.5"};
        add("bad-routing", "Bad routing title", "routing", "Whole-map rejection");
        entries_.back().routingMap = {"macro0 -> preScale", "unknown -> preScale",
                                    "macro1 -> postScale", "macro0 -> preScale : nan"};
        add("default-routing", "Default routing title", "routing", "Empty authored map");
        add("overflow-routing", "Overflow routing title", "routing", "Parsed map with unrepresentable response");
        entries_.back().routingMap = {
            "macro0 -> preScale", "macro0 -> linear * 3e38 + 3e38 -> preScale", "macro1 -> postScale"};
        add("duplicate-routing", "Duplicate one", "routing", "Ambiguous identity");
        add("duplicate-routing", "Duplicate two", "routing", "Ambiguous identity");
        return true;
    }
    if (root.filename() == "extremes") {
        neighbor("positive", std::numeric_limits<float>::max());
        neighbor("negative", -std::numeric_limits<float>::max());
        return true;
    }
    if (root.filename() == "neighbor-details") {
        neighbor("source", 1.0f);
        auto& source = entries_.back().params;
        source.pre.scaleReal = 0.0f;
        source.post.offsetImag = 0.0f;
        source.latentW = 0.0f;
        source.feedbackIterations = 1;
        const auto baseline = source;
        const auto append = [&](const char* id) -> SculptureProgramParams& {
            neighbor(id, 1.0f);
            entries_.back().params = baseline;
            return entries_.back().params;
        };
        append("same");
        append("audio-only").audioSpectrum[0] = 1.0f;
        append("audio-later").audioSpectrum[2] = 1.0f;
        append("iterations-only").feedbackIterations = 3;
        auto& mixed = append("mixed");
        mixed.worldScale = 3.0f;
        mixed.pre.scaleReal = 1.0f;
        mixed.post.offsetImag = -1.0f;
        mixed.audioSpectrum[2] = 1.0f;
        mixed.feedbackIterations = 3;
        mixed.latentW = 0.25f;
        append("nonfinite").audioSpectrum[2] = std::numeric_limits<float>::quiet_NaN();
        return true;
    }
    if (root.filename() == "neighbors-many") {
        neighbor("source", 1.0f);
        // Later discoveries are closer, forcing bounded result replacement.
        for (int index = 64; index > 0; --index) {
            const auto id = "many-" + std::to_string(index);
            neighbor(id.c_str(), 1.0f + static_cast<float>(index) * 0.1f);
        }
        return true;
    }
    if (root.filename() == "neighbors") {
        neighbor("source", 1.0f);
        neighbor("same", 1.0f);
        neighbor("near", 1.1f);
        neighbor("tie", 1.1f);
        neighbor("mid", 2.0f);
        neighbor("far", 3.0f);
        neighbor("beyond-limit", 4.0f);
        neighbor("other-selector", 1.0f);
        entries_.back().params.inner = InnerMap::Identity;
        neighbor("other-control", 1.0f);
        entries_.back().params.outputMode = 1;
        neighbor("other-route", 1.0f);
        entries_.back().worldRecipe.generator = WorldGeneratorKind::EpimorphicGyroidMaze;
        neighbor("other-presentation", 1.0f);
        entries_.back().presentationOwnership = SculpturePresentationOwnership::ImplicitField;
        neighbor("retained", 1.0f);
        entries_.back().canonicalFeedbackMode.emplace();
        neighbor("nonfinite", std::numeric_limits<float>::quiet_NaN());
        neighbor("duplicate", 1.0f);
        neighbor("duplicate", 1.0f);
        neighbor("lonely", 1.0f);
        entries_.back().params.inner = InnerMap::HyperbolicMandelboxFold;
        return true;
    }
    add("desc-hit", "Plain", "kinetic", "Hopf fibers");
    add("title-hit", "Hopf", "dimensional", "First equal-relevance title");
    add("title-tie", "Hopf", "dimensional", "Second equal-relevance title");
    add("hopf", "Plain", "kinetic", "Exact stable identity", false);
    add("authored/hopf", "Plain", "kinetic", "ID substring");
    add("unrelated", "Plain", "kinetic", "No matching concept");
    return true;
}

std::size_t SculptureTourInspection::readyCount() const noexcept {
    return static_cast<std::size_t>(std::count_if(entries.begin(), entries.end(),
        [](const auto& entry) { return entry.status == SculptureTourEntryStatus::Ready; }));
}
std::vector<std::string> SculpturePresetLibrary::availableTours() const { return {}; }
SculptureTourInspection SculpturePresetLibrary::inspectCuratedTour(std::string_view name) const {
    using Status = SculptureTourEntryStatus;
    if (name == "journey-study") {
        SculptureTourInspection tour{.recognized = true};
        for (const auto* id : {"journey/a", "journey/b", "journey/b", "journey/a",
                "journey/selectors", "journey/a", "journey/route", "journey/a",
                "journey/canonical", "journey/a", "journey/nonfinite", "journey/a",
                "journey/duplicate", "journey/a", "journey/title-only", "journey/a",
                "journey/missing", "journey/a", "journey/unsupported", "journey/a"}) {
            tour.entries.push_back({id, "", std::string_view(id) == "journey/unsupported"
                ? Status::UnsupportedRoute : Status::Ready});
        }
        return tour;
    }
    if (name == "journey-long") {
        SculptureTourInspection tour{.recognized = true};
        for (std::size_t i = 0; i < 90; ++i)
            tour.entries.push_back({i % 2 == 0 ? "journey/a" : "journey/b", "", Status::Ready});
        return tour;
    }
    if (name == "journey-single") return {true, {{"journey/a", "", Status::Ready}}};
    if (name == "study-a") return {true, {
        {"A", "First A", Status::Ready}, {"B", "Missing B", Status::MissingAsset},
        {"A", "Second A", Status::AmbiguousAsset}, {"C", "Planned C", Status::UnsupportedRoute}}};
    if (name == "study-b") return {true, {
        {"A", "First A", Status::Ready}, {"A", "Second A", Status::Ready},
        {"D", "New D", Status::Ready}, {"B", "Available B", Status::Ready}}};
    if (name == "empty-study") return {.recognized = true};
    if (name == "unavailable-study") return {true, {{"missing", {}, Status::MissingAsset}}};
    return {};
}
SculptureResourcePaths SculptureResourceLocator::resolve(
    const char*, const std::optional<std::filesystem::path>&) {
    throw std::logic_error("CLI fixture requires explicit --root after argument validation");
}

} // namespace epi_sculpt
