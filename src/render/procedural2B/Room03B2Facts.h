#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <optional>
#include <vector>

namespace mdojo {
struct Room03B2RealizationFacts {
    std::uint32_t secondaryRadialSegments = 0;
    std::uint32_t patternTileResolution = 0;
    std::uint32_t degradationStep = 0;
    float maxChordError = 0.0f;
    float secondaryLeafFraction = 1.0f;
    bool microdetailEnabled = false;
    std::vector<std::uint32_t> retryReasons;
};
struct Room03B2DomainFacts {
    std::string id;
    std::string contentSha256;
    std::size_t uniqueTriangles = 0;
    std::size_t expandedTriangles = 0;
    std::size_t textureBytes = 0;
    bool placementCertified = false;
    std::optional<double> clearanceLowerBound;
    std::size_t placementWorkItems = 0;
    std::optional<Room03B2RealizationFacts> realization;
};
struct Room03B2Facts {
    std::string requestedUri;
    std::string uri;
    std::string intentSha256;
    std::string semanticSha256;
    std::string outputSha256;
    std::string modulesSha256;
    std::string tierName;
    std::vector<Room03B2DomainFacts> domains;
    std::size_t uniqueTriangles = 0;
    std::size_t expandedTriangles = 0;
    std::size_t textureBytes = 0;
    std::size_t replayItems = 0;
    std::size_t staticBatches = 0;
    std::size_t dynamicBatches = 0;
    std::size_t livingGroups = 0;
    std::size_t replayItemLimit = 0;
    std::size_t nativeTextureBytes = 0;
    std::size_t nativeTextureByteLimit = 0;
    // Source composition costs observed during construction. The compiled
    // composition is released after adoption; these scalars do not imply it
    // remains resident. Instances are a count, not a byte measurement.
    struct PreparedComposition {
        std::size_t geometryBytes = 0;
        std::size_t instances = 0;
        std::size_t uniqueTextureBytes = 0;
        // Flow-only logical vector element bytes; excludes vector capacities,
        // container metadata, and transient compiler scratch.
        std::size_t derivativeBytes = 0;
        std::size_t instanceStreamBytes = 0;
    } preparedComposition;
    // Sum of distinct retained SceneHandle mesh and static-instance Buffer
    // owners' requested sizes. Excludes staging, frame arenas and other engine
    // resources; this is not allocation size, process RSS, or VRAM usage.
    std::size_t nativeRetainedBufferRequestedBytes = 0;
    // Admission charges copied after successful adoption. These are logical
    // uploads, not native allocation sizes; nativeTextureBytes above is the
    // separate image-allocation observation. Staging is the maximum of the
    // sequential, drained adoptions rather than their cumulative sum.
    struct LogicalReplayUploads {
        std::size_t geometryBytes = 0;
        std::size_t textureBytes = 0;
        std::size_t instanceBytes = 0;
        std::size_t maxAdoptionStagingBytes = 0;
        std::size_t geometryByteLimit = 0;
        std::size_t textureByteLimit = 0;
        std::size_t instanceByteLimit = 0;
        std::size_t stagingByteLimit = 0;
    } logicalReplayUploads;
};
} // namespace mdojo
