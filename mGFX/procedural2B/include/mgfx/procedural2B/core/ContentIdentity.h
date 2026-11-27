#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "mgfx/procedural2B/core/SceneCompiler.h"

namespace mgfx::procedural2B {

// Identity is scoped to these declared generator/build/numeric policies; it is
// not a claim of bit-identical procedural math across platforms or compilers.
struct ContentIdentityPolicy {
    std::string worldId;
    std::uint64_t masterSeed = 0;
    std::string generatorVersion;
    // Cache reuse requires sha256:<64 lowercase hex> identifying an external
    // build manifest covering source, dependencies, compiler and all flags.
    // An unqualified label remains usable for a diagnostic/runtime receipt.
    std::string buildFingerprint;
    std::string numericPolicy;
    // Sorted by key during serialization. Include module versions and external
    // output-affecting dependency fingerprints here; duplicate keys are rejected.
    std::vector<std::pair<std::string, std::string>> dependencies;
};

struct ContentIdentityResult {
    bool valid = false;
    std::string sha256;
    std::string diagnostic;
    bool cacheable = false;
};

inline constexpr std::uint32_t kContentIdentitySchema = 4;

// Schema 4 includes per-object preserveIndividualReplay intent. All identities
// change; keys from earlier schemas must not be reused under this schema.
// SHA-256 over explicit fixed-width little-endian fields, u64 length
// prefixes, and IEEE binary32 bits (including signed zero). Non-finite values
// and unresolved texture bytes are rejected, except that instance PBR override
// z is encoded as opaque bits and may have any bit pattern. Nonempty rich
// instance records are authoritative; otherwise legacy instance arrays are
// encoded. Shadowed legacy arrays are ignored. Arrays retain their indexed
// order; callers must construct resources, objects and living bindings canonically.
// Only documented rendering/selection metadata keys are included; names,
// source paths, diagnostics, receipt counters and timings are excluded. Newly
// consumed metadata must be added to the allowlist with a schema increment.
// Callers applying external metadata selectors must fingerprint those inputs in
// dependencies; arbitrary free-form metadata is deliberately not identity.
[[nodiscard]] ContentIdentityResult computeContentIdentity(
    const scene::Scene& scene,
    const std::vector<LivingObjectBinding>& livingObjects,
    const ResolvedProc2BBudget& budget,
    const ContentIdentityPolicy& policy);

} // namespace mgfx::procedural2B
