#include "ExperimentGroundWetnessRenderBridge.h"
#include <mgfx/vk/Image.h>

#include <cassert>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <array>
#include <limits>
#include <new>
#include <vector>

// Fail a specified ordinary allocation. Tests arm this only after the
// same-size encoding workspace is warm and before an identical publication.
static unsigned allocationFailureCountdown = 0;
static std::size_t ordinaryAllocationCalls = 0;
void fixtureFailNextAllocation() { allocationFailureCountdown = 1; }
void* operator new(std::size_t size) {
    ++ordinaryAllocationCalls;
    if (allocationFailureCountdown && --allocationFailureCountdown == 0) throw std::bad_alloc();
    if (void* result = std::malloc(size ? size : 1)) return result;
    throw std::bad_alloc();
}
void operator delete(void* ptr) noexcept { std::free(ptr); }
void operator delete(void* ptr, std::size_t) noexcept { std::free(ptr); }

using namespace epi_sculpt;
using namespace epi_sculpt::experiment_ground_wetness_gpu_abi;
using Image = mgfx::vk::Image;
CoreImageRenderBridgeBase::~CoreImageRenderBridgeBase() = default;

static GroundWetnessFieldDescriptorGpu descriptor(unsigned width = 2) {
    GroundWetnessFieldDescriptorGpu d;
    d.identity[2] = width;
    d.identity[3] = 2;
    d.worldBounds = {0, 0, 1, 1};
    d.dynamics = {0, 0, 1, 1};
    return d;
}

static void poolAndIdenticalPublication() {
    mgfx::Engine engine, other;
    ExperimentGroundWetnessRenderBridge bridge;
    const auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    const auto publish = [&](std::uint64_t generation, std::uint64_t epoch = 0,
                             std::uint64_t source = 0) {
        return bridge.rebuild(engine, generation, d, cells, epoch, source);
    };
    assert(publish(1));
    auto first = bridge.observationImageOwner();
    const auto* firstAddress = first.get();
    const auto firstBytes = first->bytes;
    std::weak_ptr<const Image> firstWeak = first;
    cells[0].waterSaturation[1] = 0.3f;
    assert(publish(2));
    auto second = bridge.observationImageOwner();
    const auto secondBytes = second->bytes;
    cells[0].waterSaturation[1] = 0.7f;
    assert(publish(3));
    auto third = bridge.observationImageOwner();
    std::weak_ptr<const Image> thirdWeak = third;
    const auto thirdBytes = third->bytes;
    assert(firstAddress != second.get() && second.get() != third.get());
    assert(first->bytes == firstBytes && second->bytes == secondBytes);
    assert(bridge.poolMetrics().entries == 3 && bridge.poolMetrics().allocations == 3);

    // An unchanged publication succeeds even when every pool entry is leased.
    const auto attempts = Image::uploadAttempts;
    const auto allocations = bridge.poolMetrics().allocations;
    const auto unchanged = bridge.poolMetrics().unchangedPublications;
    const auto input = cells;
    assert(publish(4));
    assert(std::memcmp(cells.data(), input.data(), cells.size() * sizeof(cells.front())) == 0);
    assert(bridge.materialImage() == third.get() && bridge.metrics().generation == 4);
    assert(bridge.metrics().uploadedCellCount == 0);
    assert(Image::uploadAttempts == attempts && bridge.poolMetrics().allocations == allocations);
    assert(bridge.poolMetrics().unchangedPublications == unchanged + 1);
    auto fourth = bridge.observationImageOwner();
    third.reset();
    assert(thirdWeak.expired()); // new alias must own a fresh control block
    assert(fourth->bytes == thirdBytes);

    // Sub-byte changes and metadata-only reset/source changes publish new
    // identities without modifying the input or issuing native uploads.
    cells[1].waterSaturation[1] = 0.00001f;
    const auto quantizedInput = cells;
    assert(publish(5, 1, 0));
    assert(bridge.materialImage() == fourth.get() && bridge.metrics().generation == 5);
    assert(publish(5, 1, 7));
    assert(bridge.metrics().generation == 5 && bridge.materialImage() == fourth.get());
    assert(Image::uploadAttempts == attempts && bridge.poolMetrics().allocations == allocations);
    assert(bridge.poolMetrics().unchangedPublications == unchanged + 3);
    assert(std::memcmp(cells.data(), quantizedInput.data(), cells.size() * sizeof(cells.front())) == 0);
    assert(publish(5, 1, 7)); // exact identity remains a no-op
    assert(bridge.poolMetrics().unchangedPublications == unchanged + 3);

    cells[0].waterSaturation[1] = 1.0f;
    assert(!publish(6)); // all native entries are still leased
    assert(bridge.metrics().generation == 5 && bridge.materialImage() == fourth.get());
    assert(bridge.poolMetrics().entries == 3 && bridge.poolMetrics().refusals == 1);
    first.reset();
    assert(firstWeak.expired());
    assert(publish(6));
    assert(bridge.materialImage() == firstAddress && firstWeak.expired());
    assert(second->bytes == secondBytes && fourth->bytes == thirdBytes);
    assert(bridge.poolMetrics().reuses == 1);
    assert(!bridge.rebuild(other, 7, d, cells));
    assert(bridge.metrics().generation == 6);
}

static void failureAndCacheRecovery() {
    mgfx::Engine engine;
    ExperimentGroundWetnessRenderBridge bridge;
    const auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    assert(bridge.rebuild(engine, 1, d, cells));
    auto a = bridge.observationImageOwner();
    const auto aBytes = a->bytes;
    // The first committed upload swaps scratch storage with the empty cache;
    // an identical publication warms scratch before allocation injection.
    assert(bridge.rebuild(engine, 2, d, cells));
    const auto before = Image::uploadAttempts;

    // The single publication allocation can fail without changing the key.
    fixtureFailNextAllocation();
    assert(!bridge.rebuild(engine, 3, d, cells));
    assert(allocationFailureCountdown == 0);
    assert(bridge.metrics().generation == 2 && bridge.materialImage() == a.get());
    assert(bridge.rebuild(engine, 3, d, cells));
    assert(bridge.materialImage() == a.get() && Image::uploadAttempts == before);

    // A fake upload-buffer allocation failure after image construction keeps
    // the previous publication and its committed bytes intact.
    cells[0].waterSaturation[1] = 0.8f;
    Image::failFirstUploadAllocation = true;
    assert(!bridge.rebuild(engine, 4, d, cells));
    assert(!Image::failFirstUploadAllocation && allocationFailureCountdown == 0);
    assert(bridge.metrics().generation == 3 && bridge.materialImage() == a.get());
    assert(bridge.poolMetrics().entries == 1 && a->bytes == aBytes);

    // Failed B must not replace the last committed encoded bytes for A.
    const auto beforeUploadFailure = Image::uploadAttempts;
    Image::failUpload = true;
    assert(!bridge.rebuild(engine, 4, d, cells));
    assert(!Image::failUpload && Image::uploadAttempts == beforeUploadFailure + 1);
    assert(bridge.metrics().generation == 3 && a->bytes == aBytes);
    cells[0].waterSaturation[1] = 0.0f;
    assert(bridge.rebuild(engine, 5, d, cells));
    assert(bridge.materialImage() == a.get() && Image::uploadAttempts == beforeUploadFailure + 1);
    cells[0].waterSaturation[1] = 0.8f;
    assert(bridge.rebuild(engine, 6, d, cells));
    assert(Image::uploadAttempts == beforeUploadFailure + 2 && bridge.materialImage() != a.get());
    assert(bridge.materialImage()->bytes != aBytes && a->bytes == aBytes);
}

static void shapePressureAndInvalidInput() {
    mgfx::Engine engine;
    ExperimentGroundWetnessRenderBridge bridge;
    auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    assert(bridge.rebuild(engine, 1, d, cells));
    auto old = bridge.observationImageOwner();
    const auto oldBytes = old->bytes;
    auto changed = descriptor(3);
    std::vector<GroundWetnessCellGpu> changedCells(6);
    changedCells[0].waterSaturation[1] = 0.5f;
    Image::allocationOverride = ExperimentGroundWetnessRenderBridge::kMaxPoolBytes + 1;
    assert(!bridge.rebuild(engine, 2, changed, changedCells));
    assert(bridge.materialImage() == old.get() && bridge.metrics().generation == 1);
    assert(bridge.poolMetrics().residentBytes <= ExperimentGroundWetnessRenderBridge::kMaxPoolBytes);
    Image::allocationOverride = 0;
    assert(bridge.rebuild(engine, 2, changed, changedCells));
    auto current = bridge.observationImageOwner();
    assert(current->width() == 3 && old->bytes == oldBytes);
    assert(bridge.poolMetrics().entries == 2);
    assert(bridge.poolMetrics().residentBytes == old->allocationSize() + current->allocationSize());
    changedCells[0].waterSaturation[1] = std::numeric_limits<float>::quiet_NaN();
    assert(!bridge.rebuild(engine, 3, changed, changedCells));
    assert(bridge.materialImage() == current.get() && bridge.metrics().generation == 2);
    changedCells[0].waterSaturation[1] = 0.5f;
    assert(bridge.rebuild(engine, 3, changed, changedCells));
    assert(bridge.materialImage() == current.get());
    assert(!bridge.rebuild(engine, 0, changed, changedCells));
    changedCells.pop_back();
    assert(!bridge.rebuild(engine, 4, changed, changedCells));
    assert(bridge.materialImage() == current.get() && bridge.metrics().generation == 3);
}

static void recycledUploadFailure() {
    mgfx::Engine engine;
    ExperimentGroundWetnessRenderBridge bridge;
    auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    assert(bridge.rebuild(engine, 1, d, cells));
    auto first = bridge.observationImageOwner();
    std::weak_ptr<const Image> weak = first;
    cells[0].waterSaturation[1] = 0.3f;
    assert(bridge.rebuild(engine, 2, d, cells));
    auto current = bridge.observationImageOwner();
    const auto currentBytes = current->bytes;
    first.reset();
    assert(weak.expired());
    cells[0].waterSaturation[1] = 0.9f;
    Image::failUpload = true;
    const auto attempts = Image::uploadAttempts;
    assert(!bridge.rebuild(engine, 3, d, cells));
    assert(!Image::failUpload && Image::uploadAttempts == attempts + 1);
    assert(bridge.metrics().generation == 2 && bridge.materialImage() == current.get());
    assert(current->bytes == currentBytes && weak.expired());
    cells[0].waterSaturation[1] = 0.3f;
    assert(bridge.rebuild(engine, 4, d, cells));
    assert(bridge.materialImage() == current.get() && Image::uploadAttempts == attempts + 1);
    cells[0].waterSaturation[1] = 0.9f;
    assert(bridge.rebuild(engine, 5, d, cells));
    assert(Image::uploadAttempts == attempts + 2 && current->bytes == currentBytes);
    assert(bridge.materialImage()->bytes != currentBytes && weak.expired());
}


using Bridge = ExperimentGroundWetnessRenderBridge;
using WorldSample = Bridge::WorldWetnessSample;

static void assertSameSample(const WorldSample& actual, const WorldSample& expected) {
    assert(actual.image.get() == expected.image.get());
    assert(!actual.image.owner_before(expected.image) && !expected.image.owner_before(actual.image));
    assert(actual.mapping == expected.mapping);
    assert(actual.generation == expected.generation);
    assert(actual.resetEpoch == expected.resetEpoch);
    assert(actual.sourceStateIdentity == expected.sourceStateIdentity);
}


// A full pool and warmed same-size encoding workspace leave exactly the new
// publication record as the sole ordinary allocation in either encoding.
static void singleAllocationIdenticalPublication(Bridge::Encoding encoding) {
    mgfx::Engine engine;
    Bridge bridge(encoding);
    auto d = descriptor();
    d.worldBounds = {-8, -8, 8, 8};
    std::vector<GroundWetnessCellGpu> cells(4);
    assert(bridge.rebuild(engine, 1, d, cells, 1, 2));
    auto first = bridge.observationImageOwner();
    cells[0].waterSaturation[1] = 0.3f;
    assert(bridge.rebuild(engine, 2, d, cells, 1, 2));
    auto second = bridge.observationImageOwner();
    cells[0].waterSaturation[1] = 0.7f;
    assert(bridge.rebuild(engine, 3, d, cells, 1, 2));
    auto third = bridge.observationImageOwner();
    std::weak_ptr<const Image> thirdWeak = third;
    auto oldWorld = bridge.worldWetnessSample();
    const auto bytes = third->bytes;
    const auto pool = bridge.poolMetrics();
    const auto uploads = Image::uploadAttempts;
    assert(pool.entries == 3 && pool.allocations == 3);
    auto newBounds = d;
    if (encoding == Bridge::Encoding::WorldSaturation)
        newBounds.worldBounds = {-4, -12, 12, 4};

    // Failing the only publication allocation must preserve both halves of
    // the world snapshot and leave the encoded cache usable for an upload-free retry.
    fixtureFailNextAllocation();
    assert(!bridge.rebuild(engine, 4, newBounds, cells, 7, 8));
    assert(allocationFailureCountdown == 0 && bridge.metrics().generation == 3);
    assert(bridge.observationImageOwner().get() == third.get());
    assert(Image::uploadAttempts == uploads && third->bytes == bytes);
    assert(bridge.poolMetrics().entries == pool.entries &&
           bridge.poolMetrics().unchangedPublications == pool.unchangedPublications);
    if (encoding == Bridge::Encoding::WorldSaturation)
        assertSameSample(bridge.worldWetnessSample(), oldWorld);
    else
        assert(!bridge.worldWetnessSample().image);

    const auto allocationsBefore = ordinaryAllocationCalls;
    const bool accepted = bridge.rebuild(engine, 4, newBounds, cells, 7, 8);
    const auto allocationsAfter = ordinaryAllocationCalls;
    assert(accepted);
    const bool identicalPublicationExactlyOneAllocation = allocationsAfter - allocationsBefore == 1;
    assert(identicalPublicationExactlyOneAllocation);
    assert(Image::uploadAttempts == uploads && bridge.poolMetrics().allocations == pool.allocations);
    assert(bridge.poolMetrics().unchangedPublications == pool.unchangedPublications + 1);
    auto fourth = bridge.observationImageOwner();
    assert(fourth.get() == third.get() && fourth->bytes == bytes);
    assert(fourth.owner_before(third) || third.owner_before(fourth));
    if (encoding == Bridge::Encoding::WorldSaturation) {
        const auto current = bridge.worldWetnessSample();
        assert(current.image.get() == fourth.get() && current.mapping != oldWorld.mapping);
        assert(current.generation == 4 && current.resetEpoch == 7 && current.sourceStateIdentity == 8);
    }
    oldWorld.image.reset();
    third.reset();
    assert(thirdWeak.expired());
    assert(fourth->bytes == bytes && first && second);
}

static void legacyEncodingAndEmptyWorldSample() {
    mgfx::Engine engine;
    Bridge bridge;
    assert(!bridge.worldWetnessSample().image);
    auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    cells[0].waterSaturation = {0, 0, 0, 1};
    cells[1].waterSaturation = {0, 0.25f, 0, 0};
    cells[2].waterSaturation = {0, 0.5f, 0, 0.5f};
    cells[3].waterSaturation = {0, 1, 0, 0.25f};
    assert(bridge.rebuild(engine, 1, d, cells));
    const std::vector<std::uint8_t> expected{
        255, 14, 89, 0, 0, 190, 6, 64,
        128, 77, 57, 128, 64, 34, 48, 255};
    assert(bridge.observationImageOwner()->bytes == expected);
    assert(!bridge.worldWetnessSample().image);
}

// Double-precision oracle derives UVs from the declared physical rectangle,
// independently of the float mapping published by the bridge.
static std::array<double, 2> referenceUv(const GroundWetnessFieldDescriptorGpu& d,
                                          double x, double z) {
    return {(x - static_cast<double>(d.worldBounds[0])) /
                (static_cast<double>(d.worldBounds[2]) - d.worldBounds[0]),
            (z - static_cast<double>(d.worldBounds[1])) /
                (static_cast<double>(d.worldBounds[3]) - d.worldBounds[1])};
}

static void assertMappedUv(const WorldSample& sample,
                           const GroundWetnessFieldDescriptorGpu& d, double x, double z) {
    const auto expected = referenceUv(d, x, z);
    const double u = (x - sample.mapping[0]) * sample.mapping[2];
    const double v = (z - sample.mapping[1]) * sample.mapping[3];
    assert(std::abs(u - expected[0]) < 1e-6);
    assert(std::abs(v - expected[1]) < 1e-6);
}

static void worldMappingAndEncoding() {
    mgfx::Engine engine;
    Bridge bridge(Bridge::Encoding::WorldSaturation);
    assert(!bridge.worldWetnessSample().image);
    auto d = descriptor(4);
    d.identity[3] = 2;
    d.worldBounds = {-11, 2, 5, 10}; // translated, rectangular, unequal resolution
    std::vector<GroundWetnessCellGpu> cells(8);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        cells[i].waterSaturation[1] = static_cast<float>(i) / 7.0f;
        cells[i].waterSaturation[3] = 1.0f - cells[i].waterSaturation[1];
    }
    assert(bridge.rebuild(engine, 12, d, cells, 3, 7));
    const auto sample = bridge.worldWetnessSample();
    assert(sample.image && sample.generation == 12 && sample.resetEpoch == 3
           && sample.sourceStateIdentity == 7);
    assert(sample.image->bytes.size() == cells.size() * 4);
    for (std::size_t i = 0; i < cells.size(); ++i) {
        const auto expected = static_cast<std::uint8_t>(std::lround(
            static_cast<double>(cells[i].waterSaturation[1]) * 255.0));
        assert(sample.image->bytes[4 * i] == expected); // saturation, not puddle
        const double x = -11.0 + (static_cast<double>(i % 4) + 0.5) * 4.0;
        const double z = 2.0 + (static_cast<double>(i / 4) + 0.5) * 4.0;
        assertMappedUv(sample, d, x, z);
        const auto uv = referenceUv(d, x, z);
        assert(std::abs(uv[0] - (static_cast<double>(i % 4) + 0.5) / 4.0) < 1e-12);
        assert(std::abs(uv[1] - (static_cast<double>(i / 4) + 0.5) / 2.0) < 1e-12);
    }
    // Boundary and outside values provide exact spatial cases for the shader
    // contract; actual outside-domain dry behavior requires a shader test.
    for (const auto& point : std::array<std::array<double, 2>, 12>{{
             {-11, 2}, {5, 2}, {-11, 10}, {5, 10},
             {-11, 6}, {5, 6}, {-3, 2}, {-3, 10},
             {-11.25, 6}, {5.25, 6}, {-3, 1.75}, {-3, 10.25}}}) {
        assertMappedUv(sample, d, point[0], point[1]);
    }

    auto square = d;
    square.worldBounds = {-8, -8, 8, 8};
    assert(bridge.rebuild(engine, 13, square, cells, 3, 7));
    const auto s = bridge.worldWetnessSample();
    assertMappedUv(s, square, -4, -4);
    assertMappedUv(s, square, 4, 4);
    assertMappedUv(s, square, -9, 0);
    assertMappedUv(s, square, 9, 0);
    assertMappedUv(s, square, 0, -9);
    assertMappedUv(s, square, 0, 9);
    assertMappedUv(s, square, -18, -18); // geometry extends beyond the field
    assertMappedUv(s, square, 18, 18);
    assert(referenceUv(square, -4, 4) == (std::array<double, 2>{0.25, 0.75}));
}

static void worldPublicationTransactions() {
    mgfx::Engine engine;
    Bridge bridge(Bridge::Encoding::WorldSaturation);
    auto d = descriptor();
    d.worldBounds = {-8, -8, 8, 8};
    std::vector<GroundWetnessCellGpu> cells(4);
    for (auto& cell : cells) { cell.waterSaturation[1] = 0.5f; cell.waterSaturation[3] = 0.9f; }
    assert(bridge.rebuild(engine, 1, d, cells, 2, 3));
    auto first = bridge.worldWetnessSample();
    auto oldBytes = first.image->bytes;
    std::weak_ptr<const Image> oldWeak = first.image;
    const auto attempts = Image::uploadAttempts;
    auto shifted = d;
    shifted.worldBounds = {-4, -12, 12, 4};
    assert(!bridge.rebuild(engine, 1, shifted, cells, 2, 3)); // identity conflict
    assertSameSample(bridge.worldWetnessSample(), first);
    auto shape = d;
    shape.identity[2] = 4;
    shape.identity[3] = 1;
    assert(!bridge.rebuild(engine, 1, shape, cells, 2, 3));
    assertSameSample(bridge.worldWetnessSample(), first);
    assert(Image::uploadAttempts == attempts);
    // Failed metadata-only publication cannot advance its mapping or lease.
    fixtureFailNextAllocation();
    assert(!bridge.rebuild(engine, 2, shifted, cells, 2, 3));
    assert(allocationFailureCountdown == 0);
    assertSameSample(bridge.worldWetnessSample(), first);
    assert(Image::uploadAttempts == attempts);
    assert(bridge.rebuild(engine, 2, shifted, cells, 2, 3));
    auto second = bridge.worldWetnessSample();
    assert(second.image.get() == first.image.get() && second.mapping != first.mapping);
    assert(second.image.owner_before(first.image) || first.image.owner_before(second.image));
    assert(second.generation == 2 && Image::uploadAttempts == attempts);
    assertMappedUv(first, d, -4, 4);
    assertMappedUv(second, shifted, -4, 4);
    first.image.reset();
    assert(oldWeak.expired());
    assert(second.image->bytes == oldBytes);

    cells[0].waterSaturation[1] = 0.75f;
    Image::failUpload = true;
    assert(!bridge.rebuild(engine, 3, d, cells, 4, 5));
    assert(!Image::failUpload && Image::uploadAttempts == attempts + 1);
    assertSameSample(bridge.worldWetnessSample(), second);
    assert(second.image->bytes == oldBytes);
    cells[0].waterSaturation[1] = 0.5f;
    assert(bridge.rebuild(engine, 2, shifted, cells, 4, 3)); // reset only
    auto reset = bridge.worldWetnessSample();
    assert(reset.generation == 2 && reset.resetEpoch == 4 && reset.sourceStateIdentity == 3);
    assert(reset.mapping == second.mapping && Image::uploadAttempts == attempts + 1);
    assert(bridge.rebuild(engine, 2, shifted, cells, 4, 9)); // source only
    auto source = bridge.worldWetnessSample();
    assert(source.generation == 2 && source.resetEpoch == 4 && source.sourceStateIdentity == 9);
    assert(source.mapping == second.mapping && Image::uploadAttempts == attempts + 1);
    assert(second.generation == 2 && second.resetEpoch == 2 && second.sourceStateIdentity == 3);
    assert(second.image->bytes == oldBytes);
}

static void invalidWorldBoundsRetainSample() {
    mgfx::Engine engine;
    Bridge bridge(Bridge::Encoding::WorldSaturation);
    auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    assert(bridge.rebuild(engine, 1, d, cells, 1, 1));
    const auto old = bridge.worldWetnessSample();
    const auto attempts = Image::uploadAttempts;
    const float inf = std::numeric_limits<float>::infinity();
    const float nan = std::numeric_limits<float>::quiet_NaN();
    const float tiny = std::numeric_limits<float>::min() / 8.0f;
    const std::array<std::array<float, 4>, 10> invalid{{
        {nan, 0, 1, 1}, {0, nan, 1, 1}, {0, 0, nan, 1}, {0, 0, 1, nan},
        {-inf, 0, 1, 1}, {0, 0, inf, 1}, {0, -inf, 1, 1}, {0, 0, 1, inf},
        {0, 0, 0, 1}, {0, 0, tiny, 1}}};
    for (const auto& bounds : invalid) {
        auto candidate = d;
        candidate.worldBounds = bounds;
        assert(!bridge.rebuild(engine, 2, candidate, cells, 1, 1));
        assertSameSample(bridge.worldWetnessSample(), old);
        assert(Image::uploadAttempts == attempts);
    }
    auto reverse = d;
    reverse.worldBounds = {1, 0, -1, 1};
    assert(!bridge.rebuild(engine, 2, reverse, cells, 1, 1));
    assertSameSample(bridge.worldWetnessSample(), old);
}


// World pixel content depends only on the quantized scalar; publication
// lineage remains independent. The old legacy encoder is tested above.
static void worldScalarContentReuse() {
    mgfx::Engine engine;
    Bridge bridge(Bridge::Encoding::WorldSaturation);
    const auto d = descriptor();
    std::vector<GroundWetnessCellGpu> cells(4);
    cells[0].waterSaturation = {1, 0, 2, 0};
    cells[1].waterSaturation = {2, 0.25f, 3, 0};
    cells[2].waterSaturation = {3, 0.5f, 4, 0};
    cells[3].waterSaturation = {4, 1, 5, 0};
    assert(bridge.rebuild(engine, 1, d, cells, 4, 6));
    const auto first = bridge.worldWetnessSample();
    const std::vector<std::uint8_t> expected{
        0, 0, 0, 255, 64, 0, 0, 255,
        128, 0, 0, 255, 255, 0, 0, 255};
    assert(first.image && first.image->bytes == expected);
    const auto initialAttempts = Image::uploadAttempts;
    const auto initialUploads = Image::successfulUploads;
    const auto initialAllocations = bridge.poolMetrics().allocations;

    // Vary every ignored field while preserving saturation. This named
    // assertion is a negative control for ignored-channel leakage.
    for (std::size_t i = 0; i < cells.size(); ++i) {
        cells[i].waterSaturation[0] += 10.0f;
        cells[i].waterSaturation[2] += 20.0f;
        cells[i].waterSaturation[3] = 1.0f - cells[i].waterSaturation[3];
    }
    const auto changedInput = cells;
    assert(bridge.rebuild(engine, 2, d, cells, 4, 6));
    const auto second = bridge.worldWetnessSample();
    const bool ignoredChannelsDidNotUpload = Image::uploadAttempts == initialAttempts;
    assert(ignoredChannelsDidNotUpload);
    assert(Image::successfulUploads == initialUploads);
    assert(bridge.poolMetrics().allocations == initialAllocations);
    assert(std::memcmp(cells.data(), changedInput.data(), cells.size() * sizeof(cells.front())) == 0);
    assert(second.generation == 2 && second.mapping == first.mapping);
    assert(second.resetEpoch == 4 && second.sourceStateIdentity == 6);
    assert(second.image.get() == first.image.get() && second.image->bytes == expected);
    assert(second.image.owner_before(first.image) || first.image.owner_before(second.image));

    cells[1].waterSaturation[1] = 0.25001f; // still rounds to byte 64
    const auto quantizedInput = cells;
    assert(bridge.rebuild(engine, 3, d, cells, 4, 6));
    const auto equivalent = bridge.worldWetnessSample();
    assert(equivalent.generation == 3 && equivalent.image.get() == first.image.get());
    assert(equivalent.image->bytes == expected && Image::uploadAttempts == initialAttempts);
    assert(Image::successfulUploads == initialUploads);
    assert(bridge.poolMetrics().allocations == initialAllocations);
    assert(std::memcmp(cells.data(), quantizedInput.data(), cells.size() * sizeof(cells.front())) == 0);

    cells[2].waterSaturation[1] = 0.75f; // byte 128 becomes 191
    assert(bridge.rebuild(engine, 4, d, cells, 4, 6));
    const auto changed = bridge.worldWetnessSample();
    auto changedBytes = expected;
    changedBytes[8] = 191;
    assert(changed.generation == 4 && changed.image.get() != first.image.get());
    assert(changed.image->bytes == changedBytes && first.image->bytes == expected);
    assert(second.image->bytes == expected && equivalent.image->bytes == expected);
    assert(Image::uploadAttempts == initialAttempts + 1);
    assert(Image::successfulUploads == initialUploads + 1);

    cells[0].waterSaturation[3] = std::numeric_limits<float>::quiet_NaN();
    assert(!bridge.rebuild(engine, 5, d, cells, 4, 6));
    assertSameSample(bridge.worldWetnessSample(), changed);
    assert(changed.image->bytes == changedBytes && Image::uploadAttempts == initialAttempts + 1);
    cells[0].waterSaturation[3] = 0.0f;

    cells[1].waterSaturation[1] = 0.8f; // byte 64 becomes 204
    const auto retryInput = cells;
    Image::failUpload = true;
    assert(!bridge.rebuild(engine, 5, d, cells, 4, 6));
    assert(!Image::failUpload && Image::uploadAttempts == initialAttempts + 2);
    assert(Image::successfulUploads == initialUploads + 1);
    assertSameSample(bridge.worldWetnessSample(), changed);
    assert(changed.image->bytes == changedBytes && first.image->bytes == expected);
    assert(bridge.rebuild(engine, 5, d, cells, 4, 6));
    const auto retried = bridge.worldWetnessSample();
    auto retriedBytes = changedBytes;
    retriedBytes[4] = 204;
    assert(retried.generation == 5 && retried.image->bytes == retriedBytes);
    assert(retried.mapping == changed.mapping && retried.resetEpoch == changed.resetEpoch
           && retried.sourceStateIdentity == changed.sourceStateIdentity);
    assert(Image::uploadAttempts == initialAttempts + 3);
    assert(Image::successfulUploads == initialUploads + 2);
    assert(changed.image->bytes == changedBytes && first.image->bytes == expected);
    assert(std::memcmp(cells.data(), retryInput.data(), cells.size() * sizeof(cells.front())) == 0);
}

int main() {
    singleAllocationIdenticalPublication(Bridge::Encoding::LegacyMrao);
    singleAllocationIdenticalPublication(Bridge::Encoding::WorldSaturation);
    poolAndIdenticalPublication();
    failureAndCacheRecovery();
    shapePressureAndInvalidInput();
    recycledUploadFailure();
    legacyEncodingAndEmptyWorldSample();
    worldMappingAndEncoding();
    worldPublicationTransactions();
    invalidWorldBoundsRetainSample();
    worldScalarContentReuse();
}
