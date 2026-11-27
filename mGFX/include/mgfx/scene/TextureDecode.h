#pragma once
//
// mgfx/scene/TextureDecode.h — turn compressed/encoded texture bytes into RGBA8.
//
// ─── MENTAL MODEL ──────────────────────────────────────────────────────────
// The asset pipeline produces `TextureSource` records whose `uri` field is
// either a filesystem path or an `embedded://N` handle into the
// `EmbeddedImageStore`. CPU preparation or the adoption worker turns either
// source into owning RGBA8 bytes. `TexturePayload` then produces a base-only
// or complete role-aware mip payload before the Vulkan backend sees it.
//
// Decoding lives in `mgfx_scene` because that's where `STB_IMAGE_IMPLEMENTATION`
// is defined (via tinygltf's bundled stb_image inside `GLTFLoader.cpp`).
// Putting the decoder in `mgfx_vk` would either (a) multi-define stb's
// symbols when both libraries link into the same executable, or (b) require
// a parallel stb fetch in the backend — neither acceptable.
//
// `decodeImage` handles three input shapes uniformly:
//
//   1. `embedded://N` URI  → look up bytes in EmbeddedImageStore, decode
//                             via stbi_load_from_memory (PNG/JPEG/etc.)
//   2. `embedded://N` URI with mime `image/x-mgfx-raw-rgba`
//                          → already-decoded RGBA8 with an 8-byte header
//                             (width:u32, height:u32) — skip stbi
//   3. external file path  → stbi_load(path)
//
// The "raw-rgba" path exists because tinygltf decodes external sidecar
// files / data: URIs eagerly into `image.image`; re-encoding to PNG just
// to round-trip through stbi would be silly. GLTFLoader stashes those with
// the special mime; we read the prefix here.
//
// Malformed/unsupported input returns a default 1×1 white pixel so the upload
// pipeline stays single-path. Allocation failure may propagate to the existing
// scene-preparation/adoption boundary. The caller owns failure diagnostics.
// ───────────────────────────────────────────────────────────────────────────

#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>

namespace mgfx::scene {

// Owning RGBA8 byte buffer. `pixels` is `width * height * 4` bytes.
struct DecodedImage {
    // Retain native stb output directly; raw/fallback pixels use delete[].
    struct Deleter {
        bool stbiAllocated = false;
        void operator()(std::uint8_t* p) const noexcept;
    };
    using pixels_type = std::unique_ptr<std::uint8_t[], Deleter>;

    pixels_type   pixels{nullptr, Deleter{false}};
    std::uint32_t width  = 0;
    std::uint32_t height = 0;
    bool          ok     = false;   // false ⇒ pixels points at the 1×1 white fallback
};

struct TextureDecodeLimits {
    std::size_t maxDecodedBytes = 256ULL * 1024ULL * 1024ULL;
    std::uint32_t maxDimension = 16384;
};

class TextureDecodeCapacityError : public std::runtime_error {
public:
    explicit TextureDecodeCapacityError(const char* message) : std::runtime_error(message) {}
};

struct ImageProbe {
    std::uint32_t width = 1;
    std::uint32_t height = 1;
    std::size_t rgbaBytes = 4;
    bool valid = false; // Invalid/unavailable input resolves to the bounded white fallback.
};

struct EmbeddedImageData;

// Captures an embedded source once; probing and decoding use the same lease,
// even if its registration is subsequently removed. A missed embedded source
// stays missing. Filesystem paths are retained but their contents are not.
class ImageInput {
public:
    ImageInput() = default;
    explicit ImageInput(std::string_view uri);

    [[nodiscard]] ImageProbe probe(const TextureDecodeLimits& limits = {}) const;
    [[nodiscard]] DecodedImage decode(const TextureDecodeLimits& limits = {}) const;

private:
    std::string m_uri;
    std::shared_ptr<const EmbeddedImageData> m_embedded;
};

// Header-only facts for admission, not a guarantee that compressed pixels decode.
// Capacity violations throw rather than silently substituting a smaller image.
ImageProbe probeImage(std::string_view uri, const TextureDecodeLimits& limits = {});

// Repeat header/output limits at decode; corrupt/missing input retains the 1x1
// fallback contract. Embedded reads pin their encoded bytes for this call;
// unregistering before a later call can still make that call miss. External
// files are not snapshotted. Output limits do not bound codec-internal scratch.
DecodedImage decodeImage(std::string_view uri, const TextureDecodeLimits& limits = {});

// Release the matching EmbeddedImageStore slot once all encoded-source readers
// have finished and any later work uses owning DecodedImage/TexturePayload bytes.
// Active read leases retain their bytes, but later acquisitions will miss.
// GPU completion is not needed for encoded-byte release; upload/staging owners
// retain their own lifetime contract. No-op for filesystem URIs.
void releaseEmbeddedSourceIfAny(std::string_view uri);

}  // namespace mgfx::scene
