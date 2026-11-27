#include <array>
#include <initializer_list>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "../ShowcaseCli.h"
#include "../DomainInspectionControl.h"

namespace {
using mgfx::proc2b_showcase::InspectionViewControl;
using mgfx::proc2b_showcase::PulsePathControl;
using mgfx::proc2b_showcase::ShowcaseCli;
using mgfx::procedural2B::PerformanceTier;
int checks = 0;
int failures = 0;

void require(bool value, const char* message) {
    ++checks;
    if (!value) { ++failures; std::cerr << "[FAIL] " << message << '\n'; }
}

ShowcaseCli parse(std::initializer_list<std::string_view> options) {
    std::vector<std::string> storage{"showcase"};
    for (const auto option : options) storage.emplace_back(option);
    std::vector<char*> argv;
    for (auto& value : storage) argv.push_back(value.data());
    const int argc = static_cast<int>(argv.size());
    argv.push_back(nullptr);
    return mgfx::proc2b_showcase::parseCli(argc, argv.data());
}

void rejects(std::initializer_list<std::string_view> options, const char* message) {
    try { (void)parse(options); require(false, message); }
    catch (const std::invalid_argument&) { require(true, message); }
}

void frameBudgetContract() {
    require(parse({}).maxFrames == 0 && parse({"--modern"}).maxFrames == 0,
            "omitted frame budget must preserve explicit interactive default");
    for (const auto option : {"--max-frames=0", "--max-frames=1", "--max-frames=120"}) {
        const auto modern = parse({"--modern", option});
        const auto legacy = parse({option});
        require(modern.maxFrames == legacy.maxFrames && modern.maxFrames >= 0,
                "valid frame budgets must retain consistent modern/legacy meaning");
    }
    require(parse({"--max-frames=120"}).maxFrames == 120 &&
                parse({"--modern", "--max-frames=1"}).maxFrames == 1,
            "positive frame counts must survive exact CLI dispatch");
    for (const auto option : {"--max-frames", "--max-frames=", "--max-frames=oops",
                             "--max-frames=120junk", "--max-frames=-1",
                             "--max-frames=-0", "--max-frames=+1", "--max-frames= 1",
                             "--max-frames=1 "}) {
        rejects({"--modern", option}, "bad modern frame budget must not launch native work");
        rejects({option}, "bad legacy frame budget must not become an open-ended run");
    }
    const auto maximum = "--max-frames=" + std::to_string(std::numeric_limits<int>::max());
    require(parse({"--modern", maximum}).maxFrames == std::numeric_limits<int>::max() &&
                parse({maximum}).maxFrames == std::numeric_limits<int>::max(),
            "maximum representable frame budget must not overflow or truncate");
    const auto over = "--max-frames=" +
        std::to_string(static_cast<unsigned long long>(std::numeric_limits<int>::max()) + 1);
    for (const auto& option : {over, maximum + "0", "--max-frames=" + std::string(256, '9')}) {
        rejects({"--modern", option}, "overflowing modern frame budget must reject");
        rejects({option}, "overflowing legacy frame budget must reject");
    }
    require(parse({"--modern", "--max-frames=120", "--max-frames=0"}).maxFrames == 0 &&
                parse({"--modern", "--max-frames=0", "--max-frames=120"}).maxFrames == 120,
            "valid repeated frame budgets must preserve existing last-option override behavior");
}

void inspectionLaunchContract() {
    using View = InspectionViewControl::View;
    const auto cli = parse({"--view=garden", "--modern", "--floor-y=2.5", "--center-z=12",
                            "--pulsepath=pingpong", "--max-frames=60"});
    require(cli.viewSpecified && cli.view == View::Garden && cli.floorY == 2.5f &&
                cli.centerZ == 12.0f && cli.pulsePath == PulsePathControl::Path::PingPong &&
                cli.maxFrames == 60,
            "real parser must preserve view, frame and resident-control launch intent");
    const auto camera = InspectionViewControl(cli.view).camera(0, *cli.floorY, *cli.centerZ);
    require(camera.eye.y == 3.85f && camera.eye.z == 10.0f && camera.target.z == 8.0f,
            "admitted CLI coordinates must reach the actual camera helper once");
    for (const auto view : {"--view=orbit", "--view=front", "--view=garden",
                           "--view=ceiling", "--view=floor"}) {
        require(parse({"--modern", view}).viewSpecified, "modern named views must be admitted");
        rejects({view}, "inspection views must reject without modern host selection");
    }
    rejects({"--modern", "--view"}, "bare view option must reject in actual dispatch");
    rejects({"--modern", "--view=unknown"}, "unknown view must reject");
    rejects({"--modern", "--view=front", "--view=floor"}, "duplicate views must reject");
    rejects({"--pulsepath=loop"}, "pulse selection must retain modern-only admission");
    rejects({"--modern", "--pulsepath=unknown"}, "invalid pulse path must reject");
}

void existingAdmissionContract() {
    const auto cli = parse({"--modern", "--world=forest", "--tier=med", "--seed=0x2a",
        "--density=0", "--animate=off", "--breathing=off", "--pulse=off", "--wind=1",
        "--intensity=2", "--speed=0", "--morphology=2", "--compile-only"});
    require(cli.world == "forest" && cli.tier == PerformanceTier::Med && cli.seed == 42 &&
                cli.density == 0 && !cli.animate && !cli.breathing && !cli.pulse &&
                cli.wind == 1 && cli.intensity == 2 && cli.speed == 0 &&
                cli.morphologyComplexity == 2 && cli.headlessCompileOnly,
            "extraction must retain existing valid modern launch controls");
    for (const auto option : {"--density=nan", "--density=inf", "--density=-1", "--density=3",
        "--seed=-1", "--seed=oops", "--candidates=2", "--tier=unknown", "--speed=3",
        "--floor-y=1000", "--center-z=nan", "--animate=maybe", "--unknown"})
        rejects({"--modern", option}, "existing modern admission must reject before synthesis");
    require(parse({"--candidates=2"}).candidates == 2,
            "legacy multi-seed selection must remain available");
}

void domainSoloContract() {
    using mgfx::proc2b_showcase::DomainInspectionControl;
    const std::array<std::string_view, 4> domains{"court", "architecture", "garden", "sky"};
    require(!parse({}).soloSpecified && parse({"--modern"}).soloDomain == "all",
            "solo opt-in must preserve legacy and modern full-scene defaults");
    for (const auto name : {"all", "court", "architecture", "garden", "sky"}) {
        const auto option = std::string("--solo=") + name;
        const auto cli = parse({option, "--modern", "--view=garden"});
        DomainInspectionControl control;
        require(cli.soloSpecified && cli.soloDomain == name && control.selectNamed(cli.soloDomain, domains),
                "actual parser intent must reach the shared domain selector alongside camera selection");
    }
    for (const auto option : {"--solo", "--solo=", "--solo=Garden", "--solo=garden ",
                             "--solo=garden/sky", "--solo=garden&seed=1"})
        rejects({"--modern", option}, "malformed solo domain must reject before native startup");
    const auto overlong = "--solo=" + std::string(65, 'a');
    rejects({"--modern", overlong}, "solo ID must have bounded launch storage");
    rejects({"--solo=garden"}, "solo inspection must require the modern host");
    rejects({"--modern", "--solo=garden", "--solo=all"}, "duplicate solo intent must reject");
    rejects({"--modern", "--solo=garden", "--compile-only"}, "CPU-only output cannot apply a visual solo");
    for (const auto option : {"--solo=all", "--solo=garden"}) {
        rejects({"--modern", "--tour-out=build/tour", option},
                "manual solo intent must never label hidden geometry as a full-scene tour");
        rejects({"--modern", option, "--tour-out=build/tour"},
                "tour conflict must reject independently of option order");
    }
    const auto unknown = parse({"--modern", "--solo=absent-domain"});
    DomainInspectionControl control;
    require(!control.selectNamed(unknown.soloDomain, domains) && !control.selected(),
            "syntactically valid but absent IDs must reject actual composition selection");
}

void tourLaunchContract() {
    const auto defaults = parse({"--modern", "--tour-out=build/review tour"});
    require(defaults.tourOutput == "build/review tour" && defaults.tourSettleFrames == 12 &&
                defaults.maxFrames == 600, "tour has explicit output and bounded default execution");
    const auto custom = parse({"--modern", "--tour-settle=120", "--tour-out=build/tour", "--max-frames=900"});
    require(custom.tourSettleFrames == 120 && custom.maxFrames == 900,
            "tour preserves admitted settle and attempt budgets");
    for (const auto option : {"--tour-out", "--tour-out=", "--tour-settle=0", "--tour-settle=121",
                             "--tour-settle=-1", "--tour-settle=12junk", "--tour-settle=999999999999"})
        rejects({"--modern", "--tour-out=build/tour", option}, "invalid tour intent must reject before native work");
    rejects({"--tour-out=build/tour"}, "tour is modern-only");
    rejects({"--modern", "--tour-settle=12"}, "settle override requires a tour");
    rejects({"--modern", "--tour-out=build/a", "--tour-out=build/b"}, "tour output must be unique");
    rejects({"--modern", "--tour-out=build/a", "--tour-settle=1", "--tour-settle=2"}, "duplicate settle override rejects");
    rejects({"--modern", "--tour-out=build/a", "--view=front"}, "tour and manual initial view conflict");
    rejects({"--modern", "--tour-out=build/a", "--compile-only"}, "compile-only cannot claim an inspection tour");
    require(parse({"--modern"}).maxFrames == 0 && parse({}).tourOutput.empty(),
            "tour opt-in cannot change legacy or interactive defaults");
}

void patternStudyLaunchContract() {
    require(!parse({}).patternStudy() && !parse({"--modern"}).patternStudy(),
            "pattern study must be opt-in only");
    for (const auto name : {"enso", "sand", "lotus", "lattice", "harmonograph", "river", "mineral"}) {
        const auto option = std::string("--pattern=") + name;
        const auto cli = parse({"--modern", option, "--tier=med", "--seed=42",
                                "--view=front", "--max-frames=30", "--compile-only"});
        require(cli.patternStudy() && cli.pattern == name && cli.tier == PerformanceTier::Med &&
                    cli.seed == 42 && cli.maxFrames == 30 && cli.headlessCompileOnly,
                "all seven modern pattern studies must admit valid study flags");
        rejects({option}, "pattern study must require --modern");
        rejects({"--modern", option, "--world=zen"}, "pattern study must reject explicit world");
        rejects({"--modern", "--world=zen", option}, "world conflict must be order-independent");
        rejects({"--modern", option, "--density=1.0"}, "pattern study must reject world density");
        rejects({"--modern", option, "--animate=off"}, "pattern study must reject animation flags");
        rejects({"--modern", option, "--tour-out=build/tour"}, "pattern study must reject full-world tour");
    }
    for (const auto bad : {"--pattern", "--pattern=", "--pattern=unknown", "--pattern=Enso"}) {
        rejects({"--modern", bad}, "malformed or unknown pattern study must reject");
    }
    rejects({"--modern", "--pattern=enso", "--pattern=lotus"}, "duplicate pattern study must reject");
}
} // namespace

int main() {
    try {
        frameBudgetContract();
        inspectionLaunchContract();
        existingAdmissionContract();
        domainSoloContract();
        tourLaunchContract();
        patternStudyLaunchContract();
    } catch (const std::exception& error) {
        require(false, "unexpected launch exception");
        std::cerr << error.what() << '\n';
    }
    std::cout << "Showcase CLI: " << checks << " checks, " << failures << " failures\n";
    return failures == 0 ? 0 : 1;
}
