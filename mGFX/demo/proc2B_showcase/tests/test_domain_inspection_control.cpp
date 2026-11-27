#include <array>
#include <iostream>
#include <span>
#include <type_traits>

#include "../DomainInspectionControl.h"

namespace {
using mgfx::proc2b_showcase::DomainInspectionControl;
constexpr std::array<std::string_view, 4> domains{"court", "architecture", "garden", "sky"};
int checks = 0, failures = 0;

void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

void selectionContract() {
    static_assert(std::is_trivially_copyable_v<DomainInspectionControl>);
    DomainInspectionControl control;
    require(!control.selected(), "default must show the complete scene");
    for (std::size_t i = 0; i < domains.size(); ++i)
        require(control.visible(i), "default must retain every generated domain");
    for (std::size_t selected = 0; selected < domains.size(); ++selected) {
        require(control.selectNamed(domains[selected], domains) && control.selected() == selected,
                "exact generated names must resolve to their actual domain index");
        for (std::size_t i = 0; i < domains.size(); ++i)
            require(control.visible(i) == (i == selected),
                    "solo selection must apply the same predicate to all replay phases");
        for (const auto unknown : {"", "Garden", "garden ", "missing", "garden&seed=7"})
            require(!control.selectNamed(unknown, domains) && control.selected() == selected,
                    "unresolved domain must preserve the previous selection");
    }
    require(control.selectNamed("all", domains) && !control.selected(),
            "all must return to the full composition");
    const std::array<std::string_view, 2> reordered{"garden", "court"};
    require(control.selectNamed("garden", reordered) && control.selected() == 0,
            "selection must resolve actual order instead of assuming fixed world slots");
}

void keyAndPublicationContract() {
    DomainInspectionControl control;
    for (unsigned press = 1; press <= 15; ++press) {
        require(control.updateNext(true, domains.size()), "Tab edge must cycle the inspection layer");
        const auto slot = press % 5;
        require(slot == 0 ? !control.selected() : control.selected() == slot - 1,
                "cycling must visit each domain and return to the complete scene");
        for (unsigned held = 0; held < 4; ++held)
            require(!control.updateNext(true, domains.size()), "held Tab must not cycle each frame");
        require(!control.updateNext(false, domains.size()), "release must not change selection");
    }
    require(control.selectNamed("garden", domains), "publication fixture must start soloed");
    require(control.updateNext(true, domains.size()), "publication fixture must hold Tab");
    control.reset(); // Explicitly return to the complete scene while Tab is held.
    require(!control.selected() && !control.updateNext(true, 2),
            "explicit reset must show all without treating held Tab as a new press");
    require(!control.updateNext(false, 2) && control.updateNext(true, 2) && control.selected() == 0,
            "first released/repressed key must select the new generation's first domain");
    control.reset();
    require(!control.updateNext(false, 0) && !control.updateNext(true, 0) && !control.selected(),
            "an empty domain set must never create an invalid selection");
    require(!control.updateNext(true, 1), "appearance of domains must not turn a held key into a press");
    (void)control.updateNext(false, 1);
    require(control.updateNext(true, 1) && control.selected() == 0, "one-domain scene must support solo");
    (void)control.updateNext(false, 1);
    require(control.updateNext(true, 1) && !control.selected(), "one-domain scene must wrap to all");
}

void replacementContract() {
    static_assert(std::is_nothrow_copy_assignable_v<DomainInspectionControl>);
    const std::array<std::string_view, 4> reversed{"sky", "garden", "architecture", "court"};
    const std::array<std::string_view, 2> withoutGarden{"court", "sky"};
    for (std::size_t i = 0; i < domains.size(); ++i) {
        DomainInspectionControl published;
        require(published.selectNamed(domains[i], domains), "replacement fixture must select its source layer");
        const auto identical = published.forReplacement(domains, domains);
        require(identical.selected() == i, "unchanged domain order must preserve selected focus");
        const auto reordered = published.forReplacement(domains, reversed);
        require(reordered.selected() == 3 - i && published.selected() == i,
                "candidate must resolve names in new order without changing the published selection");
        for (std::size_t j = 0; j < reversed.size(); ++j)
            require(reordered.visible(j) == (reversed[j] == domains[i]),
                    "replacement must show the same named layer, never the old slot's new occupant");
    }

    DomainInspectionControl published;
    (void)published.updateNext(true, domains.size()); // Simulate a held Tab key at publication.
    require(published.selectNamed("garden", domains), "held-key fixture must focus garden");
    const auto discarded = published.forReplacement(domains, withoutGarden);
    require(!discarded.selected() && published.selected() == 2,
            "missing-layer candidate must fall back to all without clearing a still-published solo");
    auto replacement = published.forReplacement(domains, reversed);
    require(published.selected() == 2, "preparing or discarding replacement must not mutate active state");
    published = replacement; // Mirrors the host's successful native publication boundary.
    require(published.selected() == 1 && !published.updateNext(true, reversed.size()),
            "published replacement must preserve both semantic focus and held-key latch");
    require(!published.updateNext(false, reversed.size()) && published.updateNext(true, reversed.size()) &&
                published.selected() == 2,
            "released/repressed Tab must continue from the new slot");

    DomainInspectionControl all;
    require(!all.forReplacement(domains, reversed).selected(),
            "full-scene selection must stay full after a replacement");
    require(!published.forReplacement({}, reversed).selected() &&
                !published.forReplacement(reversed, {}).selected(),
            "unavailable old names or an empty replacement must fall back to full scene");
    require(!published.forReplacement(withoutGarden, reversed).selected(),
            "stale out-of-range old slot must never index the previous names");
}

void projectionContract() {
    std::array<int, 4> resident{10, 20, 30, 40};
    const std::array<int, 4> immutable{11, 21, 31, 41};
    DomainInspectionControl control;
    static_assert(noexcept(control.visibleDomains(std::span(resident))));
    static_assert(std::is_same_v<decltype(control.visibleDomains(std::span(immutable))),
                                 std::span<const int>>);
    auto all = control.visibleDomains(std::span(resident));
    require(all.data() == resident.data() && all.size() == resident.size(),
            "full-scene projection must borrow the original range without copying");
    require(control.visibleDomains(std::span<int>{}).empty(),
            "full-scene projection must accept empty storage");
    for (std::size_t selected = 0; selected < resident.size(); ++selected) {
        require(control.selectNamed(domains[selected], domains), "projection fixture must select a layer");
        auto solo = control.visibleDomains(std::span(resident));
        require(solo.size() == 1 && solo.data() == &resident[selected],
                "solo projection must borrow exactly the selected element");
        solo.front() = static_cast<int>(100 + selected);
        require(resident[selected] == static_cast<int>(100 + selected),
                "projection must preserve mutable element identity instead of owning a copy");
        const auto readOnly = control.visibleDomains(std::span(immutable));
        require(readOnly.size() == 1 && readOnly.data() == &immutable[selected],
                "const and mutable projections must select the same slot");
        for (std::size_t count = 0; count <= resident.size(); ++count) {
            const auto input = std::span(resident).first(count);
            const auto projected = control.visibleDomains(input);
            require(projected.size() == (selected < count ? 1u : 0u),
                    "out-of-range solo must produce an empty view, never out-of-bounds access or all");
            for (std::size_t i = 0; i < count; ++i) {
                const bool included = !projected.empty() && projected.data() == &resident[i];
                require(included == control.visible(i),
                        "borrowed projection must preserve the previous per-domain visibility policy");
            }
        }
        require(control.selected() == selected && control.visibleDomains(std::span<int>{}).empty(),
                "projection over absent storage must not alter selection");
    }

    (void)control.selectNamed("garden", domains);
    const std::array<std::string_view, 4> reordered{"sky", "garden", "court", "architecture"};
    const auto replacement = control.forReplacement(domains, reordered);
    require(replacement.visibleDomains(std::span(immutable)).data() == &immutable[1],
            "replacement projection must follow the resolved name rather than its old slot");
    control.reset();
    const auto dynamic = control.visibleDomains(std::span(resident).subspan(1, 2));
    require(dynamic.size() == 2 && dynamic.data() == &resident[1],
            "all must retain caller-supplied dynamic subrange boundaries");
}
} // namespace

int main() {
    selectionContract();
    keyAndPublicationContract();
    replacementContract();
    projectionContract();
    std::cout << "Domain inspection: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
