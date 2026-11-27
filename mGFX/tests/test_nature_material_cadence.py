"""Exercise the actual nature-material live block with controlled endpoints."""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
DEMO = ROOT / "mGFX/demo/nature_material/main.cpp"
RECIPE = ROOT / "mGFX/src/nature/ProceduralMaterial.cpp"
FIXTURE = ROOT / "mGFX/tests/test_nature_material_cadence.cpp"
AUTHORING = ROOT / "mGFX/demo/nature_material/MaterialAuthoring.h"
OPTIONS = ROOT / "mGFX/demo/nature_material/DemoOptions.h"


def block(source, signature):
    start = source.index(signature)
    opening = source.index("{", start)
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == "{":
            depth += 1
        elif source[index] == "}":
            depth -= 1
            if depth == 0:
                return source[start:index + 1]
    raise AssertionError("unclosed demo live block")


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise AssertionError(f"mutation boundary changed: {old}")
    return source.replace(old, new, 1)


def run(command, label, expected=None):
    result = subprocess.run(command, cwd=ROOT, capture_output=True, text=True, timeout=90)
    # The real demo emits one diagnostic per injected recoverable OOM.
    diagnostics = [line for line in result.stderr.splitlines()
                   if line.startswith("[mgfx nature_material demo] ")]
    expected_count = {"production": 3, "no-cooldown": 1, "late-publication": 1}.get(label, 0)
    expected_diagnostic = "[mgfx nature_material demo] controlled submission failure; new bakes deferred for 1.0 s"
    if diagnostics != [expected_diagnostic] * expected_count:
        raise AssertionError(f"{label} emitted unexpected recovery diagnostics: {diagnostics}\n{result.stderr}")
    stderr = "\n".join(line for line in result.stderr.splitlines()
                       if not line.startswith("[mgfx nature_material demo] "))
    output = result.stdout + stderr
    if expected is not None:
        if result.returncode != 1 or result.stdout.strip() or stderr.strip() != expected:
            raise AssertionError(f"{label} did not detect the intended defect:\n{output}")
        print(f"{label}: expected failure observed", flush=True)
    elif result.returncode:
        raise AssertionError(f"{label} failed ({result.returncode}):\n{output}")
    elif output.strip():
        print(output.strip(), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--compiler", default=os.environ.get("CXX", "c++"))
    parser.add_argument("--control", choices=["ungated-request", "gated-poll", "saturated-request", "frame-time-clock", "sequence-bypass", "eased-bypass", "no-host-guard", "loop-morph", "linear-morph", "missing-pair", "no-cooldown", "late-publication", "static-baker", "distance-bypass", "distance-displacement", "pingpong-bypass", "missing-wear-owner", "wear-revalidation", "missing-handoff", "wrong-wrapper", "cold-seed", "cold-family-order", "duplicate-batch", "curve-wiring", "wet-curve-wiring", "wet-sample-bypass", "target-values", "response-bypass", "quantized-feedback", "sampler-bypass", "curved-response-wiring", "custom-response-wiring", "wet-band-validation", "response-mode-validation", "response-mode-precedence",
                        "sampler-option-admission", "sampler-constructor-admission", "sampler-input-admission",
                        "sampler-time-order", "sampler-state-commit", "sampler-time-commit",
                        "frame-policy-movement", "frame-policy-scalar", "frame-policy-rotation", "frame-policy-target",
                        "smoother-wiring", "cycle-duration-wiring", "cycle-duration-validation", "cycle-mode-validation",
                        "cycle-playback-wiring", "cycle-playback-pingpong", "bake-quality-wiring", "bake-quality-budget",
                        "startup-options-validation"],
                        action="append", default=[])
    args = parser.parse_args()
    compiler = shlex.split(args.compiler)
    flags = ["-DMGFX_TEST_WEAR_VALIDATION_COUNTER", "-std=c++23", "-O0", "-g0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
             "-pedantic", "-fsanitize=undefined", "-fno-sanitize-recover=undefined",
             "-I" + str(ROOT / "mGFX/include")]
    output = ROOT / "build-slice-checks/nature-material-cadence"
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="cadence-", dir=output) as temp:
        work = Path(temp)
        os.environ["TMPDIR"] = str(work)
        flags += ["-I" + str(work), "-I" + str(AUTHORING.parent)]
        contents = DEMO.read_text()
        actual = block(contents, "            if (live) {")
        declaration = "    std::optional<nature::MaterialBaker> baker;"
        end = "    auto desiredRecipe = liveRecipe;"
        if contents.count(declaration) != 1 or contents.count(end) != 1:
            raise AssertionError("demo baker setup boundary changed")
        baker_setup = contents[contents.index(declaration) + len(declaration):contents.index(end)]
        cold_start = "    std::array<MaterialOwner, 4> materials;"
        cold_end = "    if (baker) baker->recycle(std::move(initialLiveImages));"
        if contents.count(cold_start) != 1 or contents.count(cold_end) != 1:
            raise AssertionError("demo cold startup boundary changed")
        cold_setup = contents[contents.index(cold_start):contents.index(cold_end) + len(cold_end)]
        constants = [line for line in contents.splitlines() if line.startswith(
            ("constexpr double kWearSpeedMetersPerSecond =", "constexpr double kBakeRetrySeconds =",
             "constexpr float kSphereRadius ="))]
        if len(constants) != 3:
            raise AssertionError("demo constants boundary changed")
        (work / "nature_material_constants.inc").write_text("\n".join(constants) + "\n")
        retry_state = [line.strip() for line in contents.splitlines()
                       if line.strip().startswith("double nextBakeAttemptTime =")]
        if len(retry_state) != 1:
            raise AssertionError("demo retry-state boundary changed")
        (work / "nature_material_retry_state.inc").write_text(retry_state[0] + "\n")
        publication = block(contents, "    const auto publishGeneration = [&]") + ";\n"
        (work / "nature_material_publication.inc").write_text(publication)
        sampler_declaration = "    std::optional<material_authoring::PreparedSampler> sampler;"
        sampler_start = contents.index(sampler_declaration)
        sampler_end = contents.index("\n    pbr::LightSourceRegistry lights{};", sampler_start)
        sampler_setup = contents[sampler_start + len(sampler_declaration):sampler_end]
        sampler_alias = "    const auto& samplerOptions = options.sampler;"
        policy_declaration = "    const auto framePolicy = samplerOptions.framePolicy(live);"
        if contents.count(sampler_alias) != 1 or contents.count(policy_declaration) != 1:
            raise AssertionError("demo sampler options boundary changed")
        # Exercise the caller's real alias, policy and prepared-sampler construction.
        policy_setup = replace_once(policy_declaration, "const auto framePolicy =", "framePolicy =")
        sampler_setup = sampler_alias + "\n" + policy_setup + "\n" + sampler_setup

        def mutate_sampler_alias(field, value):
            mutant = ("    const auto samplerOptions = [&] { auto copy = options.sampler; "
                      + field + " = " + value + "; return copy; }();")
            return replace_once(sampler_setup, sampler_alias, mutant)

        options_source = OPTIONS.read_text()
        # Only the temporary header has this one-shot fault endpoint. It lets
        # the real transaction run both integrations before failing at sampling;
        # no public production hook or replacement sampling algorithm is needed.
        test_hooks = """
inline bool testFailRecipeSample = false;
inline unsigned testRecipeSampleFailures = 0;
inline void testRecipeSampleBoundary() {
    if (testFailRecipeSample) {
        testFailRecipeSample = false;
        ++testRecipeSampleFailures;
        throw std::runtime_error("controlled sampler recipe failure");
    }
}
"""
        namespace_alias = "namespace nature = mgfx::nature;"
        authoring = replace_once(AUTHORING.read_text(), namespace_alias, namespace_alias + test_hooks)
        recipe_sample = "            if (wetnessCurve_) recipe = wetnessCurve_->sample(nextWetness);"
        sample_checkpoint = "            testRecipeSampleBoundary();"
        authoring = replace_once(authoring, recipe_sample, sample_checkpoint + "\n" + recipe_sample)
        bake_times = [line.strip() for line in contents.splitlines()
                      if line.strip().startswith("const double bakeTime =")]
        if len(bake_times) != 1:
            raise AssertionError("demo bake-time boundary changed")
        (work / "nature_material_bake_time.inc").write_text(bake_times[0] + "\n")
        path_start = contents.index("            const double pathPhase =")
        path_end = contents.index("            if (live) {", path_start)
        (work / "nature_material_path.inc").write_text(contents[path_start:path_end])
        callback_signature = "            engine.runFrame(camera, [&](Drawable& draw)"
        if contents.count(callback_signature) != 1:
            raise AssertionError("demo draw callback boundary changed")
        callback = block(contents, callback_signature)
        draw_loop = "                for (std::size_t i = 0; i < materials.size(); ++i)"
        if callback.count(draw_loop) != 1:
            raise AssertionError("demo draw loop boundary changed")
        actual_draw = block(callback, draw_loop)
        recipe = work / "recipe.o"
        recipe_source = RECIPE.read_text()
        signature = "std::string validateMaterialRecipe(const SurfaceMaterialRecipe& r) {"
        if recipe_source.count(signature) != 1:
            raise AssertionError("recipe validation instrumentation boundary changed")
        recipe_source = ("namespace mgfx::nature { unsigned testWearValidationCount = 0; }\n" +
                         recipe_source.replace(signature, signature + "\n    ++testWearValidationCount;", 1))
        recipe_input = work / "recipe.cpp"
        recipe_input.write_text(recipe_source)
        run(compiler + flags + ["-c", str(recipe_input), "-o", str(recipe)], "compile recipe")

        def execute(name, live_block, argument=None, expected=None, helper=authoring, owner_setup=baker_setup,
                    sampler_owner_setup=sampler_setup, startup_setup=cold_setup, options_source=options_source,
                    draw_source=actual_draw):
            (work / "DemoOptions.h").write_text(options_source)
            (work / "nature_material_cold_setup.inc").write_text(startup_setup + "\n")
            (work / "nature_material_baker_setup.inc").write_text(owner_setup + "\n")
            (work / "nature_material_sampler_setup.inc").write_text(sampler_owner_setup)
            (work / "nature_material_live_block.inc").write_text(live_block + "\n")
            (work / "nature_material_draw.inc").write_text(draw_source + "\n")
            (work / "MaterialAuthoring.h").write_text(helper)
            obj, binary = work / (name + ".o"), work / name
            run(compiler + flags + ["-c", str(FIXTURE), "-o", str(obj)], "compile " + name)
            run(compiler + flags + [str(obj), str(recipe), "-o", str(binary)], "link " + name)
            run([str(binary)] + ([argument] if argument else []), name, expected)

        execute("production", actual)
        if "bake-quality-wiring" in args.control:
            execute("bake-quality-wiring", actual, "bake-quality", "live baker options differ",
                    owner_setup=replace_once(baker_setup, ".extent = bakeOptions.extent", ".extent = 512"))
        if "bake-quality-budget" in args.control:
            guard = "kStartupMaterialCount > (maxPayloadBytes - footprint.scratchBytes) / footprint.outputBytes"
            execute("bake-quality-budget", actual, "bake-quality", "invalid bake budget accepted",
                    helper=replace_once(authoring, guard, "false"))
        if "cycle-playback-wiring" in args.control:
            execute("cycle-playback-wiring", actual, "cycle-playback", "caller playback wiring differs",
                    sampler_owner_setup=mutate_sampler_alias("copy.cyclePlayback",
                        "material_authoring::CyclePlayback::Forward"))
        if "cycle-playback-pingpong" in args.control:
            execute("cycle-playback-pingpong", actual, "cycle-playback", "ping-pong authored stops differ",
                    helper=replace_once(authoring, "else if (cyclePlayback_ == CyclePlayback::PingPong)",
                                        "else if (false)"))
        if "cycle-duration-wiring" in args.control:
            execute("cycle-duration-wiring", actual, "cycle-duration", "custom cycle quarter differs",
                    helper=replace_once(authoring, "options.cycleSeconds.value_or(20.0)", "20.0"))
        if "cycle-duration-validation" in args.control:
            guard = "if (cycleSeconds && (!std::isfinite(*cycleSeconds) || *cycleSeconds <= 0.0))"
            execute("cycle-duration-validation", actual, "cycle-duration", "invalid cycle duration accepted",
                    helper=replace_once(authoring, guard, "if (false)"))
        if "cycle-mode-validation" in args.control:
            guard = "if (cycleSeconds && !(sequence || easedSequence || smootherSequence || wetCycle))"
            execute("cycle-mode-validation", actual, "cycle-duration", "cycle duration accepted without looping mode",
                    helper=replace_once(authoring, guard, "if (false)"))
        if "smoother-wiring" in args.control:
            easing = ("const auto easing = options.smootherSequence\n"
                      "            ? Interpolation::Smootherstep : Interpolation::Smoothstep;")
            execute("smoother-wiring", actual, "smoother",
                    "smoother sequence quarter differs from smootherstep",
                    helper=replace_once(authoring, easing, "const auto easing = Interpolation::Smoothstep;"))
        if "frame-policy-movement" in args.control:
            execute("frame-policy-movement", actual, "frame-policy", "frame policy movement differs",
                    helper=replace_once(authoring, ".moveSphere = live && distanceDriven", ".moveSphere = false"))
        if "frame-policy-scalar" in args.control:
            gate = "if (framePolicy.animateRoughness) {"
            execute("frame-policy-scalar", replace_once(actual, gate, "if (false) {"),
                    "frame-policy", "frame policy scalar updates differ")
        rotation_gate = "if (framePolicy.moveSphere && i == 3)"
        if "frame-policy-rotation" in args.control:
            execute("frame-policy-rotation", actual, "frame-policy", "frame policy draw pose differs",
                    draw_source=replace_once(actual_draw, rotation_gate, "if (false)"))
        if "frame-policy-target" in args.control:
            execute("frame-policy-target", actual, "frame-policy", "frame policy draw pose differs",
                    draw_source=replace_once(actual_draw, rotation_gate, "if (framePolicy.moveSphere)"))
        if "sampler-option-admission" in args.control:
            guard = ("if (!std::isfinite(morphSeconds) || morphSeconds < 0.0 ||\n"
                     "            !std::isfinite(distanceSequenceMeters) || distanceSequenceMeters < 0.0 ||\n"
                     "            !std::isfinite(pingPongDistanceMeters) || pingPongDistanceMeters < 0.0)")
            execute("sampler-option-admission", actual, "sampler-options", "invalid sampler options accepted",
                    helper=replace_once(authoring, guard, "if (false)"))
        if "sampler-constructor-admission" in args.control:
            execute("sampler-constructor-admission", actual, "sampler-options", "invalid sampler options accepted",
                    helper=replace_once(authoring, "        options.validate();", "        (void)options;"))
        if "sampler-input-admission" in args.control:
            # Remove only distance admission: the default mode ignores distance,
            # so detection does not rely on an unsafe time-to-seed conversion.
            guard = "!std::isfinite(accumulatedDistance) || accumulatedDistance < 0.0"
            execute("sampler-input-admission", actual, "sampler-inputs", "invalid sampler inputs accepted",
                    helper=replace_once(authoring, guard, "false"))
        if "sampler-time-order" in args.control:
            guard = "if (mode_ == Mode::WetnessResponse && bakeTime < previousWetnessTime_)"
            execute("sampler-time-order", actual, "sampler-inputs", "backward wet sample missed sampler boundary",
                    helper=replace_once(authoring, guard, "if (false)"))
        for name, early_commit in (("sampler-state-commit", "wetnessState_ = nextWetness;"),
                                   ("sampler-time-commit", "previousWetnessTime_ = bakeTime;")):
            if name in args.control:
                execute(name, actual, "sampler-rollback", "rejected wet sample changed continuation",
                        helper=replace_once(authoring, sample_checkpoint,
                                            "            " + early_commit + "\n" + sample_checkpoint))
        if "missing-handoff" in args.control:
            execute("missing-handoff", actual, "cold-start", "cold handoff count or wrapper identity differs",
                    startup_setup=cold_setup.replace(cold_end, "(void)baker;", 1))
        if "wrong-wrapper" in args.control:
            capture = "if (live && i == 3) initialLiveImages = std::move(images);"
            if cold_setup.count(capture) != 1:
                raise AssertionError("demo cold capture boundary changed")
            execute("wrong-wrapper", actual, "cold-start", "cold handoff count or wrapper identity differs",
                    startup_setup=cold_setup.replace(capture,
                        "if (live && i == 2) initialLiveImages = std::move(images);", 1))
        if "cold-seed" in args.control:
            seed = "recipes[i].seed = 42u + static_cast<std::uint32_t>(i);"
            if cold_setup.count(seed) != 1:
                raise AssertionError("demo cold seed boundary changed")
            execute("cold-seed", actual, "cold-start", "cold batch inputs differ",
                    startup_setup=cold_setup.replace(seed,
                        "recipes[i].seed = 43u + static_cast<std::uint32_t>(i);", 1))
        if "cold-family-order" in args.control:
            families = ("nature::MaterialFamily::Sand,\n"
                        "                                  nature::MaterialFamily::Rock,")
            if cold_setup.count(families) != 1:
                raise AssertionError("demo cold family boundary changed")
            execute("cold-family-order", actual, "cold-start", "cold batch inputs differ",
                    startup_setup=cold_setup.replace(families,
                        "nature::MaterialFamily::Rock,\n"
                        "                                  nature::MaterialFamily::Sand,", 1))
        if "duplicate-batch" in args.control:
            batch = "auto initialImages = nature::bakeMaterials(context, recipes, bakeOptions.extent, bakeOptions.maxPayloadBytes);"
            if cold_setup.count(batch) != 1:
                raise AssertionError("demo cold batch boundary changed")
            execute("duplicate-batch", actual, "cold-start", "cold batch call count differs",
                    startup_setup=cold_setup.replace(batch,
                        "(void)nature::bakeMaterials(context, recipes, bakeOptions.extent, bakeOptions.maxPayloadBytes);\n    " + batch, 1))
        if "sampler-bypass" in args.control:
            call = "sampler->sample(\n                        bakeTime, bakeTime * kWearSpeedMetersPerSecond)"
            if actual.count(call) != 1:
                raise AssertionError("demo sampler call boundary changed")
            execute("sampler-bypass", actual.replace(call, "liveRecipe", 1), "distance",
                    "distance sequence midpoint did not request an intermediate recipe")
        distance_sample = "recipe = curve_->sampleDistance(accumulatedDistance, distanceMeters_);"
        if "distance-bypass" in args.control:
            execute("distance-bypass", actual, "distance",
                    "distance sequence midpoint did not request an intermediate recipe",
                    helper=replace_once(authoring, distance_sample, "recipe = base_;"))
        if "distance-displacement" in args.control:
            call = "bakeTime, bakeTime * kWearSpeedMetersPerSecond"
            if actual.count(call) != 1:
                raise AssertionError("demo sampler call boundary changed")
            execute("distance-displacement", actual.replace(call, "bakeTime, pathZ", 1), "distance",
                    "distance sequence followed displacement rather than accumulated travel")
        if "pingpong-bypass" in args.control:
            sample = "recipe = curve_->samplePingPongDistance(accumulatedDistance, distanceMeters_);"
            execute("pingpong-bypass", actual, "pingpong", "ping-pong midpoint did not request an intermediate recipe",
                    helper=replace_once(authoring, sample, "recipe = base_;"))
        if "missing-wear-owner" in args.control:
            sample = "recipe = wear_->sampleDistance(accumulatedDistance);"
            execute("missing-wear-owner", actual, "wear-prepared", "prepared wear lost cadence or recreated its owner",
                    helper=replace_once(authoring, sample, "recipe = base_;"))
        if "wear-revalidation" in args.control:
            sample = "wear_->sampleDistance(accumulatedDistance)"
            mutant = replace_once(authoring, sample, "nature::materialRecipeWithWear(base_, accumulatedDistance, nature::MaterialWearProfile{1.0, 4})")
            execute("wear-revalidation", actual, "wear-prepared", "prepared wear revalidated in demo", helper=mutant)
        if "static-baker" in args.control:
            guard = "if (live) {"
            if baker_setup.count(guard) != 1:
                raise AssertionError("demo baker live guard boundary changed")
            execute("static-baker", actual, "baker-modes", "static mode constructed baker",
                    owner_setup=baker_setup.replace(guard, "if (true) {", 1))
        if "no-cooldown" in args.control:
            gate = "t >= nextBakeAttemptTime &&"
            if actual.count(gate) != 1:
                raise AssertionError("demo cooldown boundary changed")
            execute("no-cooldown", actual.replace(gate, "true &&", 1), "recovery",
                    "cooldown allowed an early retry")
        if "late-publication" in args.control:
            harvest = "publishGeneration(baker->poll(nature::MaterialBaker::SubmissionPolicy::Defer));"
            scalar = "                if (framePolicy.animateRoughness) {"
            if actual.count(harvest) != 1 or actual.count(scalar) != 1:
                raise AssertionError("demo publication boundary changed")
            mutant = actual.replace(harvest, "auto delayed = baker->poll(nature::MaterialBaker::SubmissionPolicy::Defer);", 1)
            mutant = mutant.replace(scalar, "publishGeneration(std::move(delayed));\n" + scalar, 1)
            execute("late-publication", mutant, "recovery",
                    "completion was not published before rejected attempt")
        host_guard = "if (recipe != desiredRecipe) {"
        if "no-host-guard" in args.control:
            if actual.count(host_guard) != 1:
                raise AssertionError("demo host recipe guard boundary changed")
            execute("no-host-guard", actual.replace(host_guard, "if (true) {", 1),
                    "initial", "cold-published recipe caused async bake")
        sample = "recipe = curve_->sample(progress);"
        for control, argument, error in (
            ("sequence-bypass", "sequence", "sequence midpoint differs from authored stone transition"),
            ("eased-bypass", "eased", "eased sequence quarter differs from smoothstep"),
            ("wet-sample-bypass", "wet", "wet cycle quarter differs from smoothstep")):
            if control in args.control:
                if authoring.count(sample) != 1:
                    raise AssertionError("demo sequence sampling boundary changed")
                execute(control, actual, argument, error,
                        helper=replace_once(authoring, sample, "recipe = base_; (void)progress;"))
        gate = "if (bakeTime != lastRecipeTime && (!wear || desiredRecipe.corrosion < 1.0f)) {"
        if any(control in args.control for control in ("ungated-request", "saturated-request")):
            if actual.count(gate) != 1:
                raise AssertionError("demo cadence gate boundary changed")
        if "ungated-request" in args.control:
            if actual.count(host_guard) != 1:
                raise AssertionError("demo host recipe guard boundary changed")
            # Remove both duplicate-request defenses so this control detects
            # repeated cadence samples at the request sink.
            mutant = actual.replace(gate, "if (!wear || desiredRecipe.corrosion < 1.0f) {", 1)
            mutant = mutant.replace(host_guard, "if (true) {", 1)
            execute("ungated-request", mutant,
                    "cadence", "same cadence tick repeated recipe request")
        if "gated-poll" in args.control:
            opening = "if (live) {"
            poll = "publishGeneration(baker->poll(nature::MaterialBaker::SubmissionPolicy::Defer));"
            if actual.count(opening) != 1 or actual.count(poll) != 1:
                raise AssertionError("demo poll control boundary changed")
            mutant = actual.replace(opening, opening + "\nconst bool testCadenceChanged = bakeTime != lastRecipeTime;", 1)
            mutant = mutant.replace(poll, "if (testCadenceChanged) " + poll, 1)
            execute("gated-poll", mutant, "cadence", "same-tick polling failed to publish and recycle exactly once")
        if "saturated-request" in args.control:
            if actual.count(host_guard) != 1:
                raise AssertionError("demo host recipe guard boundary changed")
            # The host equality guard independently suppresses saturated
            # requests, so remove both defenses to observe repeated requests.
            mutant = actual.replace(gate, "if (bakeTime != lastRecipeTime) {", 1)
            mutant = mutant.replace(host_guard, "if (true) {", 1)
            execute("saturated-request", mutant,
                    "saturation", "saturated wear continued recipe requests")
        if "frame-time-clock" in args.control:
            clock = "lastSubmissionTime = submissionTime();"
            if actual.count(clock) != 1:
                raise AssertionError("demo submission clock boundary changed")
            execute("frame-time-clock", actual.replace(clock, "lastSubmissionTime = t;", 1),
                    "duration", "slow submission used frame-start timestamp")
        if "loop-morph" in args.control:
            progress = ("const double p = bakeTime >= morphSeconds_\n"
                        "                ? 1.0 : std::clamp(bakeTime / morphSeconds_, 0.0, 1.0);")
            ease = "const double smooth = bakeTime >= morphSeconds_ ? 1.0 :"
            if authoring.count(progress) != 1 or authoring.count(ease) != 1:
                raise AssertionError("demo morph endpoint boundary changed")
            mutant = replace_once(authoring, progress, "const double p = std::fmod(bakeTime, morphSeconds_) / morphSeconds_;")
            mutant = replace_once(mutant, ease, "const double smooth =")
            execute("loop-morph", actual, "morph", "morph endpoint was not exact target", helper=mutant)
        if "linear-morph" in args.control:
            ease = "p * p * (3.0 - 2.0 * p)"
            execute("linear-morph", actual, "morph", "morph quarter differs from eased quantized value",
                    helper=replace_once(authoring, ease, "p"))
        if "curve-wiring" in args.control:
            execute("curve-wiring", actual, "distance", "distance sequence start differs",
                    sampler_owner_setup=mutate_sampler_alias("copy.distanceSequenceMeters", "0.0"))
        if "wet-curve-wiring" in args.control:
            execute("wet-curve-wiring", actual, "wet", "wet cycle cold dry recipe was rebaked",
                    sampler_owner_setup=mutate_sampler_alias("copy.wetCycle", "false"))
        if "curved-response-wiring" in args.control:
            execute("curved-response-wiring", actual, "response-curved",
                    "curved response did not preserve saturation or async budget",
                    sampler_owner_setup=mutate_sampler_alias("copy.wetnessResponse",
                        "material_authoring::WetnessResponseMode::Constant"))
        if "custom-response-wiring" in args.control:
            execute("custom-response-wiring", actual, "response-custom",
                    "custom wet response rates did not reach the caller",
                    sampler_owner_setup=mutate_sampler_alias("copy.wetnessBands",
                        "material_authoring::WetnessBands{}"))
        if "wet-band-validation" in args.control:
            execute("wet-band-validation", actual, "wet-band-options",
                    "invalid custom wet band accepted before Vulkan",
                    options_source=replace_once(options_source, "    options.sampler.validate();", "    (void)options.sampler;"))
        if "startup-options-validation" in args.control:
            execute("startup-options-validation", actual, "startup-options",
                    "invalid startup options accepted before native initialization",
                    options_source=replace_once(options_source, "    options.bake.validate();", "    (void)options.bake;"))
        if "response-mode-validation" in args.control:
            guard = "if (!wetnessBands.empty() && wetnessResponse != WetnessResponseMode::Curved)"
            execute("response-mode-validation", actual, "response-mode-options",
                    "non-curved sampler silently ignored authored wet bands",
                    helper=replace_once(authoring, guard, "if (false)"))
        if "response-mode-precedence" in args.control:
            guard = "if (sampler.wetnessResponse == WetnessResponseMode::None)"
            # Broken precedence is rejected by shared option admission before
            # the valid-order fixture can inspect the returned selection.
            execute("response-mode-precedence", actual, "wet-band-options",
                    "wetness bands require curved response mode",
                    options_source=replace_once(options_source, guard, "if (true)"))
        response_sample = "recipe = wetness_->sample(nextWetness);"
        if "response-bypass" in args.control:
            execute("response-bypass", actual, "response", "response quarter recipe differs",
                    helper=replace_once(authoring, response_sample, "recipe = base_;"))
        if "quantized-feedback" in args.control:
            mutant = replace_once(authoring, response_sample, response_sample + "\n            nextWetness = recipe.wetness;")
            execute("quantized-feedback", actual, "response-continuous", "response lost continuous state", helper=mutant)
        if "target-values" in args.control:
            hue = "target.hue = 0.65f;"
            if authoring.count(hue) != 1:
                raise AssertionError("demo target hue boundary changed")
            execute("target-values", actual, "target-values", "authored target values differ",
                    helper=authoring.replace(hue, "target.hue = 0.66f;", 1))
        if "missing-pair" in args.control:
            pair = ("if (options.transition || options.morph) {\n"
                    "        const std::array<nature::MaterialRecipeStop, 2> stops{{\n"
                    "            {0.0, base}, {1.0, target}}};")
            if authoring.count(pair) != 1:
                raise AssertionError("demo pair-curve boundary changed")
            execute("missing-pair", actual, "morph", "morph quarter differs from eased quantized value",
                    helper=authoring.replace(pair, pair.replace("{1.0, target}", "{1.0, base}"), 1))



if __name__ == "__main__":
    main()
