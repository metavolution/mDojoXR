// Pipeline.cpp — graphics pipeline using Vulkan 1.3 dynamic rendering.

#include "mgfx/vk/Pipeline.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Common.h"
#include "mgfx/vk/ShaderLiteralEdit.h"
#include "mgfx/core/ScopeGuard.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace mgfx::vk {

namespace {

template <class TContext>
std::string resolveContextShaderPath(const TContext& ctx, const std::string& path) {
    if constexpr (requires { ctx.resolveShaderPath(path).string(); }) {
        return ctx.resolveShaderPath(path).string();
    } else {
        return path;
    }
}

template <class TDevice>
bool deviceSupportsFragmentDensityMap(const TDevice& dev) noexcept {
    if constexpr (requires { dev.fragmentDensityDevicePlan().fragmentDensityMap; }) {
        return dev.fragmentDensityDevicePlan().fragmentDensityMap;
    } else {
        return false;
    }
}

constexpr std::uint32_t rotr32(std::uint32_t x, unsigned n) noexcept {
    return (x >> n) | (x << (32U - n));
}

ShaderModuleContentIdentity identifyShaderWords(
        const std::uint32_t* words, std::size_t wordCount) noexcept {
    static constexpr std::array<std::uint32_t, 64> kRoundConstants = {
        0x428a2f98U, 0x71374491U, 0xb5c0fbcfU, 0xe9b5dba5U,
        0x3956c25bU, 0x59f111f1U, 0x923f82a4U, 0xab1c5ed5U,
        0xd807aa98U, 0x12835b01U, 0x243185beU, 0x550c7dc3U,
        0x72be5d74U, 0x80deb1feU, 0x9bdc06a7U, 0xc19bf174U,
        0xe49b69c1U, 0xefbe4786U, 0x0fc19dc6U, 0x240ca1ccU,
        0x2de92c6fU, 0x4a7484aaU, 0x5cb0a9dcU, 0x76f988daU,
        0x983e5152U, 0xa831c66dU, 0xb00327c8U, 0xbf597fc7U,
        0xc6e00bf3U, 0xd5a79147U, 0x06ca6351U, 0x14292967U,
        0x27b70a85U, 0x2e1b2138U, 0x4d2c6dfcU, 0x53380d13U,
        0x650a7354U, 0x766a0abbU, 0x81c2c92eU, 0x92722c85U,
        0xa2bfe8a1U, 0xa81a664bU, 0xc24b8b70U, 0xc76c51a3U,
        0xd192e819U, 0xd6990624U, 0xf40e3585U, 0x106aa070U,
        0x19a4c116U, 0x1e376c08U, 0x2748774cU, 0x34b0bcb5U,
        0x391c0cb3U, 0x4ed8aa4aU, 0x5b9cca4fU, 0x682e6ff3U,
        0x748f82eeU, 0x78a5636fU, 0x84c87814U, 0x8cc70208U,
        0x90befffaU, 0xa4506cebU, 0xbef9a3f7U, 0xc67178f2U,
    };

    const auto* bytes = reinterpret_cast<const std::uint8_t*>(words);
    const std::size_t size = wordCount * sizeof(std::uint32_t);
    std::array<std::uint32_t, 8> state = {
        0x6a09e667U, 0xbb67ae85U, 0x3c6ef372U, 0xa54ff53aU,
        0x510e527fU, 0x9b05688cU, 0x1f83d9abU, 0x5be0cd19U,
    };

    auto compress = [&](const std::uint8_t block[64]) noexcept {
        std::array<std::uint32_t, 64> w{};
        for (std::size_t i = 0; i < 16; ++i) {
            w[i] = (static_cast<std::uint32_t>(block[i * 4U]) << 24U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 1U]) << 16U) |
                   (static_cast<std::uint32_t>(block[i * 4U + 2U]) << 8U) |
                   static_cast<std::uint32_t>(block[i * 4U + 3U]);
        }
        for (std::size_t i = 16; i < 64; ++i) {
            const std::uint32_t s0 = rotr32(w[i - 15], 7U) ^ rotr32(w[i - 15], 18U) ^ (w[i - 15] >> 3U);
            const std::uint32_t s1 = rotr32(w[i - 2], 17U) ^ rotr32(w[i - 2], 19U) ^ (w[i - 2] >> 10U);
            w[i] = w[i - 16] + s0 + w[i - 7] + s1;
        }

        auto [a, b, c, d, e, f, g, h] = state;
        for (std::size_t i = 0; i < 64; ++i) {
            const std::uint32_t s1 = rotr32(e, 6U) ^ rotr32(e, 11U) ^ rotr32(e, 25U);
            const std::uint32_t ch = (e & f) ^ (~e & g);
            const std::uint32_t temp1 = h + s1 + ch + kRoundConstants[i] + w[i];
            const std::uint32_t s0 = rotr32(a, 2U) ^ rotr32(a, 13U) ^ rotr32(a, 22U);
            const std::uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
            const std::uint32_t temp2 = s0 + maj;
            h = g;
            g = f;
            f = e;
            e = d + temp1;
            d = c;
            c = b;
            b = a;
            a = temp1 + temp2;
        }
        state[0] += a;
        state[1] += b;
        state[2] += c;
        state[3] += d;
        state[4] += e;
        state[5] += f;
        state[6] += g;
        state[7] += h;
    };

    std::size_t offset = 0;
    for (; offset + 64U <= size; offset += 64U) {
        compress(bytes + offset);
    }

    std::array<std::uint8_t, 128> tail{};
    const std::size_t remaining = size - offset;
    for (std::size_t i = 0; i < remaining; ++i) {
        tail[i] = bytes[offset + i];
    }
    tail[remaining] = 0x80U;
    const std::size_t totalTailBytes = remaining < 56U ? 64U : 128U;
    const std::uint64_t bitLength = static_cast<std::uint64_t>(size) * 8U;
    for (std::size_t i = 0; i < 8U; ++i) {
        tail[totalTailBytes - 1U - i] =
            static_cast<std::uint8_t>((bitLength >> (i * 8U)) & 0xffU);
    }
    compress(tail.data());
    if (totalTailBytes == 128U) {
        compress(tail.data() + 64U);
    }

    ShaderModuleContentIdentity identity{};
    identity.byteCount = static_cast<std::uint64_t>(size);
    for (std::size_t i = 0; i < state.size(); ++i) {
        identity.sha256[i * 4U] = static_cast<std::uint8_t>((state[i] >> 24U) & 0xffU);
        identity.sha256[i * 4U + 1U] = static_cast<std::uint8_t>((state[i] >> 16U) & 0xffU);
        identity.sha256[i * 4U + 2U] = static_cast<std::uint8_t>((state[i] >> 8U) & 0xffU);
        identity.sha256[i * 4U + 3U] = static_cast<std::uint8_t>(state[i] & 0xffU);
    }
    return identity;
}

std::vector<std::uint32_t> readShaderWords(
        const std::string& path,
        VkShaderStageFlagBits expectedStage,
        std::uint64_t maxBytes = std::numeric_limits<std::uint64_t>::max()) {
    std::error_code statusError;
    const auto status = std::filesystem::status(path, statusError);
    if (statusError || !std::filesystem::is_regular_file(status)) {
        throw std::runtime_error("failed to open shader file: " + path);
    }
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) {
        throw std::runtime_error("failed to open shader file: " + path);
    }
    constexpr std::uint64_t kHardLimit = 64U * 1024U * 1024U;
    const std::uint64_t byteCap = std::min(maxBytes, kHardLimit);
    std::vector<std::uint32_t> words;
    std::uint64_t totalBytes = 0;
    std::array<char, 16384> chunk{};
    while (f) {
        f.read(chunk.data(), static_cast<std::streamsize>(chunk.size()));
        const std::streamsize got = f.gcount();
        if (got < 0 || (!f.eof() && f.fail())) {
            throw std::runtime_error("failed to read shader file: " + path);
        }
        const auto count = static_cast<std::uint64_t>(got);
        if (count > byteCap - totalBytes) {
            throw std::runtime_error("SPIR-V file exceeds shader byte limit: " + path);
        }
        if (totalBytes == 0 && count >= 4U) {
            std::uint32_t magic = 0;
            std::memcpy(&magic, chunk.data(), sizeof(magic));
            if (magic != 0x07230203U)
                throw std::runtime_error("SPIR-V file has invalid magic word: " + path);
        }
        totalBytes += count;
        if (count % 4U != 0U) {
            throw std::runtime_error("SPIR-V file size must be a multiple of 4: " + path);
        }
        const std::size_t oldWords = words.size();
        words.resize(oldWords + static_cast<std::size_t>(count / 4U));
        if (count != 0) std::memcpy(words.data() + oldWords, chunk.data(), static_cast<std::size_t>(count));
    }
    const std::uint64_t rawSize = totalBytes;
    if (rawSize < 20U || rawSize % 4U != 0U) {
        throw std::runtime_error("SPIR-V file size must be a non-empty multiple of 4: " + path);
    }
    if (words[0] != 0x07230203U) {
        throw std::runtime_error("SPIR-V file has invalid magic word: " + path);
    }
    const std::uint32_t version = words[1];
    if (version < 0x00010000U || version > 0x00010600U ||
        words[3] == 0U || words[3] > 0x00400000U || words[4] != 0U) {
        throw std::runtime_error("SPIR-V file has invalid header words: " + path);
    }
    std::uint32_t expectedModel = ~0u;
    if (expectedStage == VK_SHADER_STAGE_VERTEX_BIT) expectedModel = 0u;
    else if (expectedStage == VK_SHADER_STAGE_FRAGMENT_BIT) expectedModel = 4u;
    else if (expectedStage == VK_SHADER_STAGE_COMPUTE_BIT) expectedModel = 5u;
    std::size_t matchingMainCount = 0;
    for (std::size_t i = 5; i < words.size();) {
        const std::uint32_t wordCount = words[i] >> 16U;
        const std::uint32_t opcode = words[i] & 0xffffU;
        if (wordCount == 0U || i + wordCount > words.size()) {
            throw std::runtime_error("SPIR-V instruction stream is truncated: " + path);
        }
        if (opcode == 15U) { // OpEntryPoint
            if (wordCount < 4U || words[i + 1] != expectedModel) {
                throw std::runtime_error("SPIR-V entry point stage does not match pipeline: " + path);
            }
            const char* name = reinterpret_cast<const char*>(&words[i + 3]);
            const std::size_t maxNameBytes = (wordCount - 3U) * sizeof(std::uint32_t);
            const void* nul = std::memchr(name, '\0', maxNameBytes);
            if (!nul || std::strcmp(name, "main") != 0) {
                throw std::runtime_error("SPIR-V entry point is not main: " + path);
            }
            ++matchingMainCount;
        }
        i += wordCount;
    }
    if (matchingMainCount != 1U) {
        throw std::runtime_error("SPIR-V module must declare exactly one stage main entry point: " + path);
    }
    return words;
}

// ─── Exception-safe construction ───────────────────────────────────────────
// C++ rule: if a constructor throws, the object's destructor never runs, so
// any raw Vulkan handle created before the throw leaks (the validation layer
// then reports it at vkDestroyDevice). Two small RAII tools make every exit
// path correct without per-constructor try/catch blocks:
//
//   ScopedShaderModule  — shader modules are only needed until the pipeline
//                         is created, so they always die at scope end.
//   RollbackOnThrow     — (mgfx/core/ScopeGuard.h) runs a cleanup lambda
//                         during unwinding unless commit() was reached.
//
// None of these objects has ever been submitted to a queue, so releasing them
// immediately requires no GPU synchronization.
class ScopedShaderModule {
public:
    ScopedShaderModule(VkDevice device, VkShaderModule module) noexcept
        : m_device(device), m_module(module) {}
    ~ScopedShaderModule() {
        if (m_module) vkDestroyShaderModule(m_device, m_module, nullptr);
    }
    ScopedShaderModule(const ScopedShaderModule&) = delete;
    ScopedShaderModule& operator=(const ScopedShaderModule&) = delete;
    [[nodiscard]] VkShaderModule get() const noexcept { return m_module; }

private:
    VkDevice m_device;
    VkShaderModule m_module;
};

using core::RollbackOnThrow;

// Single release routine shared by the destructor and failed construction.
// Order matters: a pipeline references its layout, so destroy it first.
void destroyPipelineHandles(VkDevice device, VkPipeline& pipeline,
                            VkPipelineLayout& layout,
                            bool ownsLayout = true) noexcept {
    if (pipeline) { vkDestroyPipeline(device, pipeline, nullptr);     pipeline = VK_NULL_HANDLE; }
    if (layout) {
        if (ownsLayout) {
            vkDestroyPipelineLayout(device, layout, nullptr);
        }
        layout = VK_NULL_HANDLE;
    }
}

}  // namespace

VkPipelineLayout createPipelineLayout(
    VkDevice device,
    std::span<const VkDescriptorSetLayout> setLayouts,
    std::uint32_t pushConstantSize,
    VkShaderStageFlags pushConstantStages) {
    VkPushConstantRange pcr{};
    pcr.stageFlags = pushConstantStages;
    pcr.offset     = 0;
    pcr.size       = pushConstantSize;

    VkPipelineLayoutCreateInfo plci{};
    plci.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount         = static_cast<std::uint32_t>(setLayouts.size());
    plci.pSetLayouts            = setLayouts.empty() ? nullptr : setLayouts.data();
    plci.pushConstantRangeCount = (pushConstantSize > 0) ? 1 : 0;
    plci.pPushConstantRanges    = (pushConstantSize > 0) ? &pcr : nullptr;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    VK_CHECK(vkCreatePipelineLayout(device, &plci, nullptr, &layout));
    return layout;
}

ShaderModuleContentIdentity inspectShaderFile(
        const std::string& path, VkShaderStageFlagBits stage) {
    const auto words = readShaderWords(path, stage, kShaderInspectionMaxBytes);
    return identifyShaderWords(words.data(), words.size());
}

namespace {
void validateAuthoringWords(std::span<const std::uint32_t> words,
                            const std::string& path,
                            std::span<const std::uint32_t> requiredExactWords,
                            std::span<const std::uint32_t> requiredLiteralEditBase) {
    if (!requiredExactWords.empty() &&
        !std::equal(words.begin(), words.end(),
                    requiredExactWords.begin(), requiredExactWords.end())) {
        throw std::runtime_error("SPIR-V stage differs from accepted authoring baseline: " + path);
    }
    if (!requiredLiteralEditBase.empty() &&
        !compatibleFragmentLiteralEdit(requiredLiteralEditBase, words)) {
        throw std::runtime_error("SPIR-V fragment edit is outside accepted literal subset: " + path);
    }
}
} // namespace

GraphicsShaderContentIdentity Pipeline::inspectLiteralReload(
        const std::string& vertexPath, const std::string& fragmentPath,
        std::uint64_t maxShaderBytes) const {
    if (!hasAuthoringBaseline()) {
        throw std::runtime_error("pipeline authoring baseline has no retained SPIR-V words");
    }
    const auto resolve = [this](const std::string& path) {
        return m_ctx ? resolveContextShaderPath(*m_ctx, path) : path;
    };
    const auto vertex = readShaderWords(resolve(vertexPath), VK_SHADER_STAGE_VERTEX_BIT, maxShaderBytes);
    validateAuthoringWords(vertex, vertexPath, m_vertexShaderWords, {});
    const auto fragment = readShaderWords(resolve(fragmentPath), VK_SHADER_STAGE_FRAGMENT_BIT, maxShaderBytes);
    validateAuthoringWords(fragment, fragmentPath, {}, m_fragmentShaderWords);
    return {identifyShaderWords(vertex.data(), vertex.size()),
            identifyShaderWords(fragment.data(), fragment.size())};
}

VkShaderModule Pipeline::loadShader(
        const std::string& path,
        VkShaderStageFlagBits stage,
        ShaderModuleContentIdentity* outIdentity,
        std::uint64_t maxBytes,
        std::vector<std::uint32_t>* outWords,
        std::span<const std::uint32_t> requiredExactWords,
        std::span<const std::uint32_t> requiredLiteralEditBase,
        const ShaderModuleContentIdentity* expectedIdentity) const {
    const std::string resolvedPath = m_ctx
        ? resolveContextShaderPath(*m_ctx, path)
        : path;
    auto words = readShaderWords(resolvedPath, stage, maxBytes);
    const auto identity = (outIdentity || expectedIdentity)
        ? identifyShaderWords(words.data(), words.size())
        : ShaderModuleContentIdentity{};
    if (expectedIdentity && expectedIdentity->valid() &&
        (identity.byteCount != expectedIdentity->byteCount ||
         identity.sha256 != expectedIdentity->sha256)) {
        throw std::runtime_error("SPIR-V file changed after preflight inspection: " + path);
    }
    validateAuthoringWords(words, path, requiredExactWords, requiredLiteralEditBase);
    VkShaderModuleCreateInfo smci{};
    smci.sType    = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    smci.codeSize = words.size() * sizeof(std::uint32_t);
    smci.pCode    = words.data();

    VkShaderModule mod = VK_NULL_HANDLE;
    VK_CHECK(vkCreateShaderModule(m_ctx->device().logical(), &smci, nullptr, &mod));
    if (outIdentity) {
        *outIdentity = identity;
    }
    if (outWords) *outWords = std::move(words);
    return mod;
}

Pipeline::Pipeline(Context& ctx, const CreateInfo& info)
    : m_ctx(&ctx), m_ownsLayout(info.sharedLayout == VK_NULL_HANDLE) {
    auto& dev = ctx.device();
    RollbackOnThrow rollback([&]() noexcept {
        destroyPipelineHandles(dev.logical(), m_pipeline, m_pipelineLayout, m_ownsLayout);
    });

    // ─── Pipeline layout: push constants + descriptor set layouts ─────────
    if (info.sharedLayout != VK_NULL_HANDLE) {
        m_pipelineLayout = info.sharedLayout;
    } else {
        m_pipelineLayout = createPipelineLayout(
            dev.logical(), info.setLayouts, info.pushConstantSize, info.pushConstantStages);
    }

    // ─── Shader stages ────────────────────────────────────────────────────
    // A missing/invalid SPIR-V file throws here; the guards above release
    // the layout (and the vertex module, if the fragment load is what failed).
    GraphicsShaderContentIdentity shaderIdentity{};
    std::vector<std::uint32_t> vertexWords;
    std::vector<std::uint32_t> fragmentWords;
    if (info.authoringBaseline && !info.authoringBaseline->hasAuthoringBaseline()) {
        throw std::runtime_error("pipeline authoring baseline has no retained SPIR-V words");
    }
    const ScopedShaderModule vsMod(
        dev.logical(),
        loadShader(info.vertexShaderPath, VK_SHADER_STAGE_VERTEX_BIT,
                   info.retainShaderContentIdentity ? &shaderIdentity.vertex : nullptr,
                   info.maxShaderBytes,
                   info.retainShaderWords ? &vertexWords : nullptr,
                   info.authoringBaseline
                       ? std::span<const std::uint32_t>(info.authoringBaseline->m_vertexShaderWords)
                       : std::span<const std::uint32_t>{},
                   {},
                   info.expectedShaderContentIdentity.vertex.valid()
                       ? &info.expectedShaderContentIdentity.vertex : nullptr));
    const bool hasFragmentStage = !info.fragmentShaderPath.empty();
    if (!hasFragmentStage && info.colorFormat != VK_FORMAT_UNDEFINED) {
        throw std::invalid_argument("Pipeline: colorFormat requires a fragmentShaderPath");
    }
    const ScopedShaderModule fsMod(
        dev.logical(),
        hasFragmentStage
            ? loadShader(info.fragmentShaderPath, VK_SHADER_STAGE_FRAGMENT_BIT,
                         info.retainShaderContentIdentity ? &shaderIdentity.fragment : nullptr,
                         info.maxShaderBytes,
                         info.retainShaderWords ? &fragmentWords : nullptr,
                         {},
                         info.authoringBaseline
                             ? std::span<const std::uint32_t>(info.authoringBaseline->m_fragmentShaderWords)
                             : std::span<const std::uint32_t>{},
                         info.expectedShaderContentIdentity.fragment.valid()
                             ? &info.expectedShaderContentIdentity.fragment : nullptr)
            : VK_NULL_HANDLE);

    std::array<VkPipelineShaderStageCreateInfo, 2> stages{};
    stages[0].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage  = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = vsMod.get();
    stages[0].pName  = "main";
    if (hasFragmentStage) {
        stages[1].sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
        stages[1].stage  = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fsMod.get();
        stages[1].pName  = "main";
        stages[1].pSpecializationInfo = info.fragmentSpecializationInfo;
    }


    // ─── Vertex input ─────────────────────────────────────────────────────
    VkPipelineVertexInputStateCreateInfo vi{};
    vi.sType                           = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi.vertexBindingDescriptionCount   = static_cast<std::uint32_t>(info.vertexInput.bindings.size());
    vi.pVertexBindingDescriptions      = info.vertexInput.bindings.data();
    vi.vertexAttributeDescriptionCount = static_cast<std::uint32_t>(info.vertexInput.attributes.size());
    vi.pVertexAttributeDescriptions    = info.vertexInput.attributes.data();

    // ─── Input assembly ───────────────────────────────────────────────────
    VkPipelineInputAssemblyStateCreateInfo ia{};
    ia.sType    = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

    // ─── Viewport / scissor (dynamic) ─────────────────────────────────────
    VkPipelineViewportStateCreateInfo vp{};
    vp.sType         = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount  = 1;

    // ─── Rasterization ────────────────────────────────────────────────────
    VkPipelineRasterizationStateCreateInfo rs{};
    rs.sType       = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode    = info.cullMode;
    // Use the caller's explicit or canonical projected framebuffer winding.
    // A clip-space Y flip alone does not determine Vulkan front-face identity.
    rs.frontFace   = info.frontFace;
    rs.lineWidth   = 1.0f;

    // ─── Multisample ──────────────────────────────────────────────────────
    VkPipelineMultisampleStateCreateInfo ms{};
    ms.sType                = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = info.rasterizationSamples;
    ms.alphaToCoverageEnable =
        (info.alphaToCoverage && info.rasterizationSamples != VK_SAMPLE_COUNT_1_BIT) ? VK_TRUE : VK_FALSE;

    // ─── Depth/stencil ────────────────────────────────────────────────────
    VkPipelineDepthStencilStateCreateInfo ds{};
    ds.sType                 = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds.depthTestEnable       = info.depthTest ? VK_TRUE : VK_FALSE;
    ds.depthWriteEnable      = (info.depthTest && info.depthWrite) ? VK_TRUE : VK_FALSE;
    ds.depthCompareOp        = info.depthCompareOp;
    ds.depthBoundsTestEnable = VK_FALSE;
    ds.stencilTestEnable     = VK_FALSE;

    // ─── Color blend ──────────────────────────────────────────────────────
    // Depth-only passes (colorFormat = UNDEFINED) skip the color blend
    // attachment entirely; the dynamic-rendering colorAttachmentCount must
    // match what we declare here.
    const bool hasColor = (info.colorFormat != VK_FORMAT_UNDEFINED);

    VkPipelineColorBlendAttachmentState att{};
    att.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
                       | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
    if (info.blendMode != BlendMode::Opaque) {
        switch (info.blendMode) {
        case BlendMode::Opaque:
            att.blendEnable = VK_FALSE;
            break;
        case BlendMode::StraightAlphaOver:
            att.blendEnable         = VK_TRUE;
            att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
            break;
        case BlendMode::PremultipliedAlphaOver:
            att.blendEnable         = VK_TRUE;
            att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
            break;
        case BlendMode::Additive:
            att.blendEnable         = VK_TRUE;
            att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
            break;
        case BlendMode::AdditiveWithCoverage:
            att.blendEnable         = VK_TRUE;
            att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
            break;
        }
    } else {
        att.blendEnable = (info.alphaBlend || info.additiveBlend) ? VK_TRUE : VK_FALSE;
        if (info.alphaBlend) {
            att.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = info.accumulateAlphaCoverage
                ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ZERO;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
        } else if (info.additiveBlend) {
            att.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstColorBlendFactor = VK_BLEND_FACTOR_ONE;
            att.colorBlendOp        = VK_BLEND_OP_ADD;
            att.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            att.alphaBlendOp        = VK_BLEND_OP_ADD;
        }
    }
    const std::uint32_t totalColorAttachments =
        hasColor ? 1u + static_cast<std::uint32_t>(info.additionalColorFormats.size())
                 : 0u;
    std::vector<VkPipelineColorBlendAttachmentState> blendAtts(totalColorAttachments, att);
    const bool anyBlend = (info.blendMode != BlendMode::Opaque) || info.alphaBlend || info.additiveBlend;
    if (anyBlend && info.maskAdditionalAttachmentsForBlend) {
        for (std::size_t i = 1; i < blendAtts.size(); ++i) {
            blendAtts[i].colorWriteMask = 0;
            blendAtts[i].blendEnable    = VK_FALSE;
        }
    }
    VkPipelineColorBlendStateCreateInfo cb{};
    cb.sType           = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb.attachmentCount = totalColorAttachments;
    cb.pAttachments    = totalColorAttachments > 0 ? blendAtts.data() : nullptr;

    // ─── Dynamic state ────────────────────────────────────────────────────
    std::array<VkDynamicState, 2> dynStates = {
        VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR,
    };
    VkPipelineDynamicStateCreateInfo dyn{};
    dyn.sType             = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = static_cast<std::uint32_t>(dynStates.size());
    dyn.pDynamicStates    = dynStates.data();

    // ─── Dynamic rendering (Vk1.3) ────────────────────────────────────────
    // Build the colour-format array from the primary `colorFormat` followed
    // by any `additionalColorFormats`. Single-attachment pipelines (the
    // historical case) get a 1-element array; multi-attachment pipelines
    // (Phase 3.6 SSR opaque pass: HDR + normal G-buffer) get N+1.
    std::vector<VkFormat> colorFormats;
    if (hasColor) {
        colorFormats.reserve(1 + info.additionalColorFormats.size());
        colorFormats.push_back(info.colorFormat);
        for (VkFormat f : info.additionalColorFormats) {
            colorFormats.push_back(f);
        }
    }
    VkPipelineRenderingCreateInfo prci{};
    prci.sType                   = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    prci.colorAttachmentCount    = hasColor
                                       ? static_cast<std::uint32_t>(colorFormats.size())
                                       : 0u;
    prci.pColorAttachmentFormats = hasColor ? colorFormats.data() : nullptr;
    // depthFormat == VK_FORMAT_UNDEFINED ⇒ no depth attachment.
    // If a depth attachment is present in the render pass, prci.depthAttachmentFormat
    // must match it even if depth testing or writing is disabled (VUID-vkCmdDraw-pipeline-06184).
    prci.depthAttachmentFormat   = info.depthFormat;
    prci.viewMask                = info.viewMask;

    if (info.viewMask != 0 && !dev.supportsMultiview()) {
        throw std::invalid_argument(
            "Pipeline: viewMask requires Vulkan 1.1 multiview support");
    }

    if (info.fragmentDensityMapAttachment &&
        !deviceSupportsFragmentDensityMap(dev)) {
        throw std::invalid_argument(
            "Pipeline: fragmentDensityMapAttachment requires VK_EXT_fragment_density_map");
    }

    // ─── Pipeline ─────────────────────────────────────────────────────────
    VkGraphicsPipelineCreateInfo pci{};
    pci.sType               = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    pci.pNext               = &prci;
    pci.flags               = info.fragmentDensityMapAttachment
                                  ? VK_PIPELINE_CREATE_RENDERING_FRAGMENT_DENSITY_MAP_ATTACHMENT_BIT_EXT
                                  : 0;
    pci.stageCount          = hasFragmentStage ? 2u : 1u;
    pci.pStages             = stages.data();
    pci.pVertexInputState   = &vi;
    pci.pInputAssemblyState = &ia;
    pci.pViewportState      = &vp;
    pci.pRasterizationState = &rs;
    pci.pMultisampleState   = &ms;
    pci.pDepthStencilState  = &ds;
    pci.pColorBlendState    = &cb;
    pci.pDynamicState       = &dyn;
    pci.layout              = m_pipelineLayout;
    pci.renderPass          = VK_NULL_HANDLE;  // dynamic rendering — no render pass
    pci.subpass             = 0;

    VK_CHECK(vkCreateGraphicsPipelines(dev.logical(), ctx.pipelineCache(), 1,
                                       &pci, nullptr, &m_pipeline));
    if (info.retainShaderContentIdentity) {
        m_shaderContentIdentity = shaderIdentity;
    }
    if (info.retainShaderWords) {
        m_vertexShaderWords = std::move(vertexWords);
        m_fragmentShaderWords = std::move(fragmentWords);
    }
    rollback.commit();  // fully constructed: the destructor now owns cleanup
}   // vsMod / fsMod are released here — the pipeline keeps its own copy

Pipeline::Pipeline(Context& ctx, const ComputeCreateInfo& info) : m_ctx(&ctx) {
    auto& dev = ctx.device();
    RollbackOnThrow rollback([&]() noexcept {
        destroyPipelineHandles(dev.logical(), m_pipeline, m_pipelineLayout);
    });

    VkPushConstantRange pcr{};
    pcr.stageFlags = info.pushConstantStages;
    pcr.offset     = 0;
    pcr.size       = info.pushConstantSize;

    VkPipelineLayoutCreateInfo plci{};
    plci.sType                  = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount         = static_cast<std::uint32_t>(info.setLayouts.size());
    plci.pSetLayouts            = info.setLayouts.empty() ? nullptr : info.setLayouts.data();
    plci.pushConstantRangeCount = (info.pushConstantSize > 0) ? 1 : 0;
    plci.pPushConstantRanges    = (info.pushConstantSize > 0) ? &pcr : nullptr;
    VK_CHECK(vkCreatePipelineLayout(dev.logical(), &plci, nullptr, &m_pipelineLayout));

    const ScopedShaderModule csMod(
        dev.logical(),
        loadShader(info.computeShaderPath, VK_SHADER_STAGE_COMPUTE_BIT));
    VkPipelineShaderStageCreateInfo stage{};
    stage.sType  = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage.stage  = VK_SHADER_STAGE_COMPUTE_BIT;
    stage.module = csMod.get();
    stage.pName  = "main";
    stage.pSpecializationInfo = info.computeSpecializationInfo;

    VkComputePipelineCreateInfo cpi{};
    cpi.sType  = VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO;
    cpi.stage  = stage;
    cpi.layout = m_pipelineLayout;
    VK_CHECK(vkCreateComputePipelines(dev.logical(), ctx.pipelineCache(), 1, &cpi, nullptr, &m_pipeline));
    rollback.commit();
}

Pipeline::~Pipeline() {
    if (!m_ctx) return;
    auto dev = m_ctx->device().logical();
    if (dev == VK_NULL_HANDLE) return;
    destroyPipelineHandles(dev, m_pipeline, m_pipelineLayout, m_ownsLayout);
}

void Pipeline::bind(VkCommandBuffer cmd) const noexcept {
    vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
}

void Pipeline::setViewportAndScissor(VkCommandBuffer cmd,
                                     VkExtent2D extent,
                                     VkOffset2D offset) noexcept {

    VkViewport vp{};
    vp.x        = static_cast<float>(offset.x);
    vp.y        = static_cast<float>(offset.y);
    vp.width    = static_cast<float>(extent.width);
    vp.height   = static_cast<float>(extent.height);
    vp.minDepth = 0.0f;
    vp.maxDepth = 1.0f;
    vkCmdSetViewport(cmd, 0, 1, &vp);

    VkRect2D sc{};
    sc.offset = offset;
    sc.extent = extent;
    vkCmdSetScissor(cmd, 0, 1, &sc);
}

void Pipeline::bindAndSetViewport(VkCommandBuffer cmd, VkExtent2D extent, VkOffset2D offset) const {
    bind(cmd);
    setViewportAndScissor(cmd, extent, offset);
}

}  // namespace mgfx::vk
