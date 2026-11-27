// Isolated white-box contract: compile the actual decoder once, with its real
// embedded store and existing stb declarations. Controlled stb results cover
// ownership faults without linking GLTFLoader or pretending to test a PNG parser.
// Including the implementation also exposes private scalar admission helpers;
// do not compile TextureDecode.cpp separately into this test executable.
#include "../mGFX/src/scene/TextureDecode.cpp"

#include <array>
#include <cstdlib>
#include <new>
#include <tuple>
#include <utility>
#include <vector>

namespace fixture {
constexpr std::array<std::uint8_t, 8> pixels{1, 23, 45, 255, 67, 89, 101, 127};
bool failArray = false;
unsigned arrayAllocations = 0, arrayReleases = 0;
unsigned stbAllocations = 0, stbReleases = 0, memoryCalls = 0, fileCalls = 0;
int width = 2, height = 1, encodedLength = 0, requestedChannels = 0;
bool decoderFails = false;
const void* borrowedInput = nullptr;
char filename[64]{};
unsigned assertions = 0;

void reset() {
    failArray = decoderFails = false;
    arrayAllocations = arrayReleases = stbAllocations = stbReleases = 0;
    memoryCalls = fileCalls = 0;
    width = 2;
    height = 1;
    encodedLength = requestedChannels = 0;
    borrowedInput = nullptr;
    filename[0] = '\0';
}

stbi_uc* decoded(int* w, int* h, int* channels, int desiredChannels) {
    *w = width;
    *h = height;
    *channels = 4;
    requestedChannels = desiredChannels;
    if (decoderFails) return nullptr;
    auto* result = static_cast<stbi_uc*>(std::malloc(pixels.size()));
    if (!result) std::abort();
    std::memcpy(result, pixels.data(), pixels.size());
    ++stbAllocations;
    return result;
}
} // namespace fixture

// Only decoder output/fallback arrays use these operators. Store/vector/string
// allocations use scalar new and are not affected by the one-shot fault.
void* operator new[](std::size_t size) {
    if (std::exchange(fixture::failArray, false)) throw std::bad_alloc();
    void* result = std::malloc(size == 0 ? 1 : size);
    if (!result) throw std::bad_alloc();
    ++fixture::arrayAllocations;
    return result;
}

void operator delete[](void* pointer) noexcept {
    if (pointer) ++fixture::arrayReleases;
    std::free(pointer);
}

void operator delete[](void* pointer, std::size_t) noexcept {
    ::operator delete[](pointer);
}

extern "C" {
stbi_uc* stbi_load_from_memory(const stbi_uc* data, int length, int* w, int* h,
                               int* channels, int desiredChannels) {
    ++fixture::memoryCalls;
    fixture::borrowedInput = data;
    fixture::encodedLength = length;
    return fixture::decoded(w, h, channels, desiredChannels);
}

stbi_uc* stbi_load(const char* path, int* w, int* h, int* channels, int desiredChannels) {
    ++fixture::fileCalls;
    std::snprintf(fixture::filename, sizeof(fixture::filename), "%s", path);
    return fixture::decoded(w, h, channels, desiredChannels);
}

const char* stbi_failure_reason() { return "controlled decoder failure"; }

void stbi_image_free(void* pointer) {
    if (pointer) ++fixture::stbReleases;
    std::free(pointer);
}
} // extern "C"

namespace {
using mgfx::scene::decodeImage;
using mgfx::scene::DecodedImage;
using mgfx::scene::EmbeddedImageStore;
using mgfx::scene::releaseEmbeddedSourceIfAny;

bool expect(bool condition, const char* message) {
    ++fixture::assertions;
    if (!condition) std::fprintf(stderr, "[texture decode] FAIL: %s\n", message);
    return condition;
}

bool whiteFallback(const DecodedImage& image) {
    return expect(!image.ok && image.width == 1 && image.height == 1 && image.pixels,
                  "fallback shape/status") &&
           expect(image.pixels[0] == 255 && image.pixels[1] == 255 &&
                  image.pixels[2] == 255 && image.pixels[3] == 255, "fallback pixels");
}

bool exactPixels(const DecodedImage& image) {
    return expect(image.ok && image.width == 2 && image.height == 1 && image.pixels,
                  "successful image shape/status") &&
           expect(std::memcmp(image.pixels.get(), fixture::pixels.data(), fixture::pixels.size()) == 0,
                  "exact copied RGBA bytes");
}

template <typename F>
bool throwsBadAlloc(F&& operation) {
    try { operation(); }
    catch (const std::bad_alloc&) { return true; }
    return false;
}

struct Source {
    std::string uri;
    Source(const char* mime, const std::vector<std::uint8_t>& bytes)
        : uri(EmbeddedImageStore::instance().store(mime, bytes.data(), bytes.size())) {}
    ~Source() { releaseEmbeddedSourceIfAny(uri); }
    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;
};

std::vector<std::uint8_t> rawPacket(std::uint32_t w, std::uint32_t h, std::size_t count) {
    std::vector<std::uint8_t> bytes(8 + count);
    std::memcpy(bytes.data(), &w, 4);
    std::memcpy(bytes.data() + 4, &h, 4);
    for (std::size_t i = 0; i < count; ++i) bytes[8 + i] = fixture::pixels[i % fixture::pixels.size()];
    return bytes;
}

bool scalarAdmission() {
    using mgfx::scene::rgba8ByteCount;
    using mgfx::scene::stbiEncodedByteCount;
    const auto intMax = static_cast<std::size_t>(std::numeric_limits<int>::max());
    bool ok = expect(rgba8ByteCount(0, 1) == 0 && rgba8ByteCount(1, 0) == 0, "zero extents reject");
    ok &= expect(rgba8ByteCount(2, 1) == 8, "small RGBA extent");
    ok &= expect(rgba8ByteCount(0xffffffffU, 0xffffffffU) == 0, "extent product cannot wrap");
    ok &= expect(stbiEncodedByteCount(0) == 0, "empty encoded span rejects");
    ok &= expect(stbiEncodedByteCount(1) == 1, "small encoded span admitted");
    ok &= expect(stbiEncodedByteCount(intMax) == std::numeric_limits<int>::max(), "INT_MAX remains representable");
    ok &= expect(stbiEncodedByteCount(intMax + 1) == 0, "INT_MAX + 1 rejects before narrowing");
    ok &= expect(stbiEncodedByteCount(std::numeric_limits<std::size_t>::max()) == 0,
                 "SIZE_MAX rejects without allocating encoded storage");
    return ok;
}

bool rawOwnership() {
    fixture::reset();
    Source source("image/x-mgfx-raw-rgba", rawPacket(2, 1, 8));
    const auto entries = EmbeddedImageStore::instance().entryCount();
    auto image = decodeImage(source.uri);
    bool ok = exactPixels(image);
    ok &= expect(EmbeddedImageStore::instance().entryCount() == entries, "decoder does not release source");
    releaseEmbeddedSourceIfAny(source.uri);
    ok &= expect(EmbeddedImageStore::instance().entryCount() + 1 == entries, "source owner releases input");
    ok &= exactPixels(image);
    auto moved = std::move(image);
    ok &= expect(!image.pixels && moved.pixels, "output ownership moves without duplication");
    moved.pixels.reset();
    ok &= expect(fixture::arrayAllocations == 1 && fixture::arrayReleases == 1,
                 "published pixels use delete[] exactly once");
    ok &= expect(fixture::memoryCalls == 0 && fixture::stbReleases == 0, "raw pixels bypass stb");
    return ok;
}

bool invalidRawPackets() {
    fixture::reset();
    bool ok = true;
    for (std::size_t size : {0, 1, 7}) {
        Source source("image/x-mgfx-raw-rgba", std::vector<std::uint8_t>(size));
        ok &= whiteFallback(decodeImage(source.uri));
    }
    for (const auto& [w, h, count] : std::array<std::tuple<std::uint32_t, std::uint32_t, std::size_t>, 5>{
             {{0, 1, 0}, {1, 0, 0}, {0xffffffffU, 0xffffffffU, 0}, {1, 1, 3}, {1, 1, 5}}}) {
        Source source("image/x-mgfx-raw-rgba", rawPacket(w, h, count));
        ok &= whiteFallback(decodeImage(source.uri));
    }
    ok &= expect(fixture::memoryCalls == 0 && fixture::fileCalls == 0, "bad raw input cannot reach stb");
    ok &= expect(fixture::arrayAllocations == 8 && fixture::arrayReleases == 8,
                 "every malformed raw input owns and frees one fallback");
    return ok;
}

bool missingAndEmptyInput() {
    fixture::reset();
    bool ok = whiteFallback(decodeImage(""));
    ok &= whiteFallback(decodeImage("embedded://18446744073709551615"));
    Source empty("image/png", {});
    ok &= whiteFallback(decodeImage(empty.uri));
    releaseEmbeddedSourceIfAny(empty.uri);
    ok &= whiteFallback(decodeImage(empty.uri));
    ok &= expect(fixture::memoryCalls == 0 && fixture::fileCalls == 0, "missing/empty input never calls stb");
    ok &= expect(fixture::arrayAllocations == 4 && fixture::arrayReleases == 4,
                 "missing-input fallbacks release exactly once");
    return ok;
}

bool compressedOwnership() {
    fixture::reset();
    Source source("image/png", {11, 22, 33});
    const std::uint8_t* borrowed = nullptr;
    EmbeddedImageStore::instance().retrieve(source.uri, &borrowed, nullptr);
    auto image = decodeImage(source.uri);
    bool ok = exactPixels(image);
    ok &= expect(fixture::memoryCalls == 1 && fixture::encodedLength == 3 &&
                 fixture::requestedChannels == 4 && fixture::borrowedInput == borrowed,
                 "representable input reaches stb with exact borrowed span and RGBA request");
    ok &= expect(fixture::stbAllocations == 1 && fixture::stbReleases == 1,
                 "stb storage freed before returned image leaves decoder");
    releaseEmbeddedSourceIfAny(source.uri);
    ok &= exactPixels(image);
    image.pixels.reset();
    ok &= expect(fixture::arrayAllocations == 1 && fixture::arrayReleases == 1,
                 "compressed output has independent delete[] ownership");
    return ok;
}

bool invalidDecoderResults() {
    bool ok = true;
    for (const auto& [w, h] : std::array<std::pair<int, int>, 4>{{{0, 1}, {-1, 1}, {1, 0}, {1, -1}}}) {
        fixture::reset();
        fixture::width = w;
        fixture::height = h;
        Source source("image/png", {1});
        ok &= whiteFallback(decodeImage(source.uri));
        ok &= expect(fixture::stbAllocations == 1 && fixture::stbReleases == 1,
                     "allocated invalid-dimension result is freed once");
        ok &= expect(fixture::arrayAllocations == 1 && fixture::arrayReleases == 1,
                     "invalid decoder result fallback has uniform ownership");
    }
    fixture::reset();
    fixture::decoderFails = true;
    Source source("image/png", {1});
    ok &= whiteFallback(decodeImage(source.uri));
    ok &= expect(fixture::stbAllocations == 0 && fixture::stbReleases == 0,
                 "null stb result is not spuriously freed");
    return ok;
}

bool fileBoundary() {
    fixture::reset();
    constexpr std::string_view full = "fixture.png-unused-suffix";
    auto image = decodeImage(full.substr(0, 11));
    bool ok = exactPixels(image);
    ok &= expect(fixture::fileCalls == 1 && std::strcmp(fixture::filename, "fixture.png") == 0,
                 "filesystem view is copied to a NUL-terminated path");
    image.pixels.reset();
    ok &= expect(fixture::stbReleases == 1 && fixture::arrayReleases == 1, "file output uses same ownership");
    fixture::decoderFails = true;
    ok &= whiteFallback(decodeImage("missing-fixture.png"));
    return ok;
}

bool outputAllocationFailure() {
    fixture::reset();
    Source source("image/png", {1});
    fixture::failArray = true;
    bool ok = expect(throwsBadAlloc([&] { (void)decodeImage(source.uri); }), "output allocation failure propagates");
    ok &= expect(!fixture::failArray && fixture::stbAllocations == 1 && fixture::stbReleases == 1,
                 "throwing output allocation still frees stb exactly once");
    ok &= expect(fixture::arrayAllocations == 0 && fixture::arrayReleases == 0,
                 "failed output allocation publishes no buffer");
    ok &= expect(EmbeddedImageStore::instance().entryCount() == 1, "allocation failure preserves caller's source");
    return ok;
}

bool fallbackAllocationFailure() {
    fixture::reset();
    fixture::failArray = true;
    bool ok = expect(throwsBadAlloc([] { (void)decodeImage(""); }), "fallback bad_alloc propagates instead of terminate");
    ok &= expect(!fixture::failArray, "fallback allocation fault actually reached");
    fixture::reset();
    fixture::width = 0;
    Source source("image/png", {1});
    fixture::failArray = true;
    ok &= expect(throwsBadAlloc([&] { (void)decodeImage(source.uri); }), "invalid-result fallback allocation propagates");
    ok &= expect(fixture::stbAllocations == 1 && fixture::stbReleases == 1,
                 "fallback exception still frees allocated decoder result once");
    ok &= expect(fixture::arrayAllocations == 0 && fixture::arrayReleases == 0,
                 "failed fallback publishes no buffer");
    return ok;
}
} // namespace

int main() {
    EmbeddedImageStore::instance().clear();
    bool ok = true;
    for (auto check : {scalarAdmission, rawOwnership, invalidRawPackets, missingAndEmptyInput,
                       compressedOwnership, invalidDecoderResults, fileBoundary,
                       outputAllocationFailure, fallbackAllocationFailure}) {
        ok &= check();
        ok &= expect(EmbeddedImageStore::instance().entryCount() == 0, "test leaves no encoded source entries");
    }
    if (!ok) return 1;
    std::printf("texture_decode_contract: 9 groups, %u assertions passed\n", fixture::assertions);
    return 0;
}
