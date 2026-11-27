#include "mgfx/procedural2B/worlds/CompositionPipeline.h"

#include <exception>
#include <iostream>
#include <string_view>
#include <utility>

namespace {
namespace proc = mgfx::procedural2B;
namespace worlds = mgfx::procedural2B::worlds;

int checks = 0;
int failures = 0;

void check(bool condition, const char* label) {
    ++checks;
    if (!condition) {
        ++failures;
        std::cerr << "[FAIL] " << label << '\n';
    }
}

// Checking the admission-stage diagnostic as well as the typed reason prevents
// an unrelated downstream producer failure from masquerading as rejection.
void rejectsAtAdmission(const char* label, worlds::WorldPlan plan,
                        const proc::ISpatialKeepoutField& keepout,
                        std::string_view diagnostic) {
    try {
        (void)worlds::compileComposition(std::move(plan), keepout);
        check(false, label);
    } catch (const proc::GenerationAdmissionError& error) {
        const bool expected = error.reason == proc::AdmissionFailure::InvalidInput &&
            std::string_view(error.what()).find(diagnostic) != std::string_view::npos;
        check(expected, label);
        if (!expected) std::cerr << "  unexpected admission failure: " << error.what() << '\n';
    } catch (const std::exception& error) {
        check(false, label);
        std::cerr << "  unexpected exception: " << error.what() << '\n';
    }
}

class UnattestedKeepout final : public proc::ISpatialKeepoutField {
public:
    [[nodiscard]] float signedClearance(const mgfx::math::vec3&) const noexcept override {
        ++queries;
        return 1000.0f;
    }
    [[nodiscard]] bool isFlatFootingZone(const mgfx::math::vec2&) const noexcept override {
        ++queries;
        return false;
    }
    mutable unsigned queries = 0;
};

void accepts(const char* label, const worlds::WorldPlan& plan,
             const proc::ISpatialKeepoutField& keepout) {
    try {
        const auto result = worlds::compileComposition(plan, keepout);
        check(!result.domains.empty() && result.domains.size() == plan.domains.size(), label);
    } catch (const std::exception& error) {
        check(false, label);
        std::cerr << "  unexpected exception: " << error.what() << '\n';
    }
}
} // namespace

int main() {
    try {
        worlds::WorldIntent intent;
        intent.preset = worlds::WorldPreset::Zen;
        intent.density = 0.0f;
        intent.botany = 0.0f;
        intent.starfield = false;
        const auto policy = proc::resolveGenerationPolicy(proc::PerformanceTier::Low,
                                                          intent.density, false);
        const proc::EmptyKeepoutField keepout(intent.floorY);
        const auto baseline = worlds::prepareWorldPlan(intent, policy);

        accepts("untouched prepared plan compiles", baseline, keepout);

        constexpr std::string_view modified = "prepared world plan";
        auto changed = baseline;
        changed.layout.walkableCourt.minXZ.x += 0.125f;
        rejectsAtAdmission("modified placement rejected", std::move(changed), keepout, modified);

        changed = baseline;
        changed.layout.lightRig.keyStrengthOnUnlit += 0.125f;
        rejectsAtAdmission("modified light rig rejected", std::move(changed), keepout, modified);

        changed = baseline;
        check(!changed.layout.semanticSha256.empty(), "prepared semantic digest exists");
        if (!changed.layout.semanticSha256.empty()) {
            auto& first = changed.layout.semanticSha256.front();
            first = first == '0' ? '1' : '0';
            rejectsAtAdmission("modified semantic digest rejected", std::move(changed), keepout, modified);
        }

        check(!baseline.domains.empty(), "prepared domain inventory exists");
        if (!baseline.domains.empty()) {
            changed = baseline;
            changed.domains.front().id += "-changed";
            rejectsAtAdmission("modified domain identity rejected", std::move(changed), keepout, modified);
            changed = baseline;
            ++changed.domains.front().allowancePercent;
            rejectsAtAdmission("modified domain allowance rejected", std::move(changed), keepout, modified);
        }

        changed = baseline;
        ++changed.intent.seed;
        rejectsAtAdmission("changed intent with stale layout rejected", std::move(changed), keepout, modified);
        ++intent.seed;
        const auto reconfigured = worlds::prepareWorldPlan(intent, policy);
        accepts("fresh plan for changed intent compiles", reconfigured, keepout);

        const proc::EmptyKeepoutField wrongDeck(intent.floorY + 1.0f);
        rejectsAtAdmission("different keepout deck rejected", baseline, wrongDeck,
                           "keepout deck elevation");
        UnattestedKeepout unknown;
        rejectsAtAdmission("unattested keepout rejected", baseline, unknown, "unattested keepout");
        check(unknown.queries == 0, "unattested keepout not queried by domain work");
    } catch (const std::exception& error) {
        check(false, "fixture preparation");
        std::cerr << "  unexpected exception: " << error.what() << '\n';
    }

    std::cout << "Proc2B prepared-plan admission: " << checks << " checks, "
              << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
