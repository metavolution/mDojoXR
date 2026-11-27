#include "TextureAdoptionPlan.h"
#include "DomainTextureArrayPlanner.h"

#include <algorithm>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "mgfx/core/TaskGraph.h"
#include "mgfx/scene/AssetValidation.h"
#include "mgfx/scene/TextureDecode.h"
#include "mgfx/scene/TextureMipChain.h"
#include "mgfx/vk/AsyncUploader.h"
#include "mgfx/vk/Context.h"
#include "mgfx/vk/Image.h"
#include "../scene/TexturePreparationWorkspace.h"
#include "MaterialClassifier.h"
#include "AdoptionJobWindow.h"

namespace mgfx::scene_adopt {

VkSamplerAddressMode toVkWrap(scene::TextureSource::Wrap w) noexcept {
    switch (w) {
        case scene::TextureSource::Wrap::ClampToEdge:  return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case scene::TextureSource::Wrap::MirrorRepeat: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case scene::TextureSource::Wrap::Repeat:       /* fallthrough */
        default:                                        return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

VkFilter toVkFilter(scene::TextureSource::Filter f) noexcept {
    return f == scene::TextureSource::Filter::Nearest
        ? VK_FILTER_NEAREST : VK_FILTER_LINEAR;
}

namespace {
VkSamplerMipmapMode toVkMipFilter(scene::TextureSource::MipFilter filter) {
    switch (filter) {
        case scene::TextureSource::MipFilter::Linear: return VK_SAMPLER_MIPMAP_MODE_LINEAR;
        case scene::TextureSource::MipFilter::Nearest:
        case scene::TextureSource::MipFilter::Disabled: return VK_SAMPLER_MIPMAP_MODE_NEAREST;
    }
    throw std::invalid_argument("Engine::adopt: invalid texture mip-filter intent");
}
}

VkFormat toVkFormat(scene::TexturePayloadFormat format) {
    switch (format) {
        case scene::TexturePayloadFormat::Rgba8Unorm: return VK_FORMAT_R8G8B8A8_UNORM;
        case scene::TexturePayloadFormat::Rgba8Srgb: return VK_FORMAT_R8G8B8A8_SRGB;
        case scene::TexturePayloadFormat::Bc5Unorm: return VK_FORMAT_BC5_UNORM_BLOCK;
        case scene::TexturePayloadFormat::Bc7Unorm: return VK_FORMAT_BC7_UNORM_BLOCK;
        case scene::TexturePayloadFormat::Bc7Srgb: return VK_FORMAT_BC7_SRGB_BLOCK;
        case scene::TexturePayloadFormat::Astc4x4Unorm: return VK_FORMAT_ASTC_4x4_UNORM_BLOCK;
        case scene::TexturePayloadFormat::Astc4x4Srgb: return VK_FORMAT_ASTC_4x4_SRGB_BLOCK;
        case scene::TexturePayloadFormat::Astc6x6Unorm: return VK_FORMAT_ASTC_6x6_UNORM_BLOCK;
        case scene::TexturePayloadFormat::Astc6x6Srgb: return VK_FORMAT_ASTC_6x6_SRGB_BLOCK;
        case scene::TexturePayloadFormat::EacR11G11Unorm: return VK_FORMAT_EAC_R11G11_UNORM_BLOCK;
    }
    throw std::invalid_argument("unsupported scene texture payload format");
}

std::string preparedTextureCacheKey(
    const scene::TextureSource& source,
    const scene::TexturePayload& payload) {
    if (source.verifiedContentSha256.empty()) return {};
    const auto contentSha256 = payload.contentSha256();
    if (contentSha256.empty() ||
        std::string_view{source.verifiedContentSha256} != contentSha256) {
        throw std::invalid_argument(
            "Engine::adopt: verified content SHA-256 does not match cooked texture bytes");
    }

    std::string key;
    key.reserve(contentSha256.size() + 96u);
    key.append(contentSha256.data(), contentSha256.size());
    auto append = [&key](auto value) {
        key.push_back('|');
        key.append(std::to_string(static_cast<long long>(value)));
    };
    append(static_cast<std::int32_t>(payload.format()));
    append(payload.width());
    append(payload.height());
    append(payload.mipLevels());
    append(static_cast<std::int32_t>(source.role));
    append(source.sRGB ? 1 : 0);
    append(static_cast<std::int32_t>(source.wrapU));
    append(static_cast<std::int32_t>(source.wrapV));
    append(static_cast<std::int32_t>(source.mag));
    append(static_cast<std::int32_t>(source.min));
    append(static_cast<std::int32_t>(source.mip));
    append(static_cast<std::int32_t>(payload.normalEncoding()));
    return key;
}

scene::TextureContentRecord textureContentRecord(const scene::TexturePayload& payload) {
    static_assert(static_cast<std::int32_t>(scene::TextureSource::Role::Color) == 0 &&
                  static_cast<std::int32_t>(scene::TextureSource::Role::LinearColor) == 1 &&
                  static_cast<std::int32_t>(scene::TextureSource::Role::ScalarData) == 2 &&
                  static_cast<std::int32_t>(scene::TextureSource::Role::Normal) == 3 &&
                  static_cast<std::int32_t>(scene::TextureSource::Role::Anisotropy) == 4,
                  "Content schema v1 records the existing cooked-role values");
    scene::TextureContentRecord record;
    const auto digest = payload.contentSha256();
    if (digest.size() != record.sha256.size()) return record;
    std::copy(digest.begin(), digest.end(), record.sha256.begin());
    record.byteCount = payload.bytes().size();
    record.width = payload.width();
    record.height = payload.height();
    record.mipLevels = payload.mipLevels();
    record.format = toVkFormat(payload.format());
    record.role = static_cast<std::int32_t>(payload.role());
    record.sourceDecodeSucceeded = payload.sourceDecodeSucceeded();
    return record;
}

void completeTextureContentFacts(
    scene::TextureContentFacts& facts,
    const std::vector<std::shared_ptr<vk::Image>>& images) {
    bool known = facts.textureSlots <= scene::TextureContentFacts::kMaxTextures &&
        facts.textures.size() == facts.textureSlots && images.size() == facts.textureSlots;
    if (known) {
        for (std::size_t i = 0; i < images.size(); ++i) {
            const auto& image = images[i];
            const auto& content = facts.textures[i];
            if (!content.valid() || !image || image->width() != content.width ||
                image->height() != content.height || image->depth() != 1 ||
                image->format() != content.format || image->mipLevels() != content.mipLevels) {
                known = false;
                break;
            }
        }
    }
    facts.known = known;
    if (!known) facts.textures.clear();
}

TextureCachePublicationGuard::~TextureCachePublicationGuard() noexcept {
    if (!m_active) return;
    for (const auto& key : m_insertedKeys) {
        m_cache->erase(key);
    }
}

void TextureCachePublicationGuard::publish(
    const std::string& key,
    const std::shared_ptr<vk::Image>& image) {
    if (key.empty() || !image) return;
    auto [it, inserted] = m_cache->emplace(key, image);
    if (!inserted) {
        if (it->second.expired()) {
            // Track before the nonthrowing weak assignment, so allocation
            // failure leaves the existing cache entry untouched.
            m_insertedKeys.push_back(key);
            it->second = image;
        }
        return;
    }
    try {
        m_insertedKeys.push_back(key);
    } catch (...) {
        // Remove this untracked insertion; the guard still owns earlier keys.
        m_cache->erase(it);
        throw;
    }
}

DomainArrayCoalescingPlan buildDomainTextureArrayPlan(
    const scene::Scene& s,
    vk::Context& ctx,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    bool allowCoreDomainArray,
    bool allowTexturedUnlitDomainArray) {
    DomainArrayCoalescingPlan plan{};
    if ((!allowCoreDomainArray && !allowTexturedUnlitDomainArray) ||
        !s.skins.empty() ||
        s.materials.size() < 2u ||
        ctx.device().logical() == VK_NULL_HANDLE ||
        ctx.device().properties().limits.maxImageArrayLayers <
            kMaxDomainArrayMaterialSlices) {
        return plan;
    }

    const auto effectiveDimension = std::min(
        limits.maxDimension, ctx.device().properties().limits.maxImageDimension2D);
    if (effectiveDimension == 0u) return plan;

    enum RoleMask : std::uint8_t {
        kRoleNone = 0u,
        kRoleAlbedo = 1u << 0,
        kRoleNormal = 1u << 1,
        kRoleMrao = 1u << 2,
        kRoleDisallowed = 1u << 3,
    };
    std::vector<std::uint8_t> texRoleMask(s.textures.size(), kRoleNone);
    const auto markTexRole = [&](scene::TextureIndex idx, std::uint8_t role) {
        if (idx == scene::kNoTexture || idx < 0 ||
            static_cast<std::size_t>(idx) >= s.textures.size()) {
            return;
        }
        texRoleMask[static_cast<std::size_t>(idx)] |= role;
    };
    for (const auto& md : s.materials) {
        markTexRole(md.baseColor, kRoleAlbedo);
        markTexRole(md.normal, kRoleNormal);
        markTexRole(md.metallicRoughness, kRoleMrao);
        if (md.occlusion != scene::kNoTexture && md.occlusion != md.metallicRoughness) {
            markTexRole(md.occlusion, kRoleDisallowed);
        }
        for (const scene::TextureIndex ext : {
                 md.emissive, md.transmissionTex, md.specularTex, md.specularColorTex,
                 md.thicknessTex, md.iridescenceTex, md.iridescenceThicknessTex,
                 md.sheenColorTex, md.sheenRoughnessTex, md.clearcoatTex,
                 md.clearcoatRoughnessTex, md.clearcoatNormalTex, md.anisotropyTex}) {
            markTexRole(ext, kRoleDisallowed);
        }
    }

    std::vector<std::uint8_t> materialUsedByStatic(s.materials.size(), 0u);
    for (const auto& o : s.objects) {
        if (o.hasSkinning || o.numJoints > 0u || o.nodePose.nodeIndex >= 0 ||
            o.mesh < 0 || static_cast<std::size_t>(o.mesh) >= s.meshes.size() ||
            o.material < 0 || static_cast<std::size_t>(o.material) >= s.materials.size()) {
            continue;
        }
        const auto& md = s.materials[static_cast<std::size_t>(o.material)];
        if (md.alphaMode == scene::AlphaMode::Opaque && !md.analyticUnlitGuides &&
            ((allowCoreDomainArray && !md.unlit) ||
             (allowTexturedUnlitDomainArray && isOpaqueUnlitTexturedDomainArrayCandidate(md)))) {
            materialUsedByStatic[static_cast<std::size_t>(o.material)] = 1u;
        }
    }

    struct RoleSignature {
        bool present = false;
        std::uint32_t width = 0;
        std::uint32_t height = 0;
        VkFormat format = VK_FORMAT_UNDEFINED;
        std::uint32_t mipLevels = 0;
        VkFilter magFilter = VK_FILTER_LINEAR;
        VkFilter minFilter = VK_FILTER_LINEAR;
        VkSamplerMipmapMode mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
        float maxLod = VK_LOD_CLAMP_NONE;
        VkSamplerAddressMode addressU = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        VkSamplerAddressMode addressV = VK_SAMPLER_ADDRESS_MODE_REPEAT;
        float maxAnisotropy = 0.0f;
        scene::TextureIndex exemplarIndex = scene::kNoTexture;

        [[nodiscard]] bool matches(const RoleSignature& other) const noexcept {
            return width == other.width && height == other.height &&
                   format == other.format && mipLevels == other.mipLevels &&
                   magFilter == other.magFilter && minFilter == other.minFilter &&
                   mipmapMode == other.mipmapMode && maxLod == other.maxLod &&
                   addressU == other.addressU && addressV == other.addressV &&
                   maxAnisotropy == other.maxAnisotropy;
        }
    };

    const float qualityAnisotropy = materialSamplerAnisotropy(qualityTier);
    const auto buildRoleSig = [&](scene::TextureIndex idx, std::uint8_t expectedRole,
                                  RoleSignature& out) -> bool {
        if (idx == scene::kNoTexture) {
            out = RoleSignature{};
            return true;
        }
        if (idx < 0 || static_cast<std::size_t>(idx) >= s.textures.size()) return false;
        const auto u = static_cast<std::size_t>(idx);
        if (texRoleMask[u] != expectedRole) return false;
        const auto& ts = s.textures[u];
        if (!ts.preparedPayload) return false;
        const auto& p = *ts.preparedPayload;
        if (p.width() == 0u || p.height() == 0u ||
            p.width() > effectiveDimension || p.height() > effectiveDimension ||
            !scene::texturePayloadSupportsMipFilter(p, ts.mip) ||
            !scene::validateTexturePayload(p).ok) {
            return false;
        }
        const VkFormat vkFmt = toVkFormat(p.format());
        if (!ctx.device().supportsTextureFormat(vkFmt, true)) return false;

        out.present = true;
        out.width = p.width();
        out.height = p.height();
        out.format = vkFmt;
        out.mipLevels = p.mipLevels();
        out.magFilter = toVkFilter(ts.mag);
        out.minFilter = toVkFilter(ts.min);
        out.mipmapMode = toVkMipFilter(ts.mip);
        out.maxLod = (ts.mip == scene::TextureSource::MipFilter::Disabled)
            ? 0.0f : VK_LOD_CLAMP_NONE;
        out.addressU = toVkWrap(ts.wrapU);
        out.addressV = toVkWrap(ts.wrapV);
        const bool anisotropyUseful =
            (ts.role == scene::TextureSource::Role::Color ||
             ts.role == scene::TextureSource::Role::LinearColor) &&
            ts.mip != scene::TextureSource::MipFilter::Disabled &&
            ts.min == scene::TextureSource::Filter::Linear &&
            ts.mag == scene::TextureSource::Filter::Linear;
        out.maxAnisotropy = (anisotropyUseful && qualityAnisotropy > 0.0f &&
                             ctx.device().supportsAnisotropy())
            ? std::min(qualityAnisotropy,
                       ctx.device().properties().limits.maxSamplerAnisotropy)
            : 0.0f;
        out.exemplarIndex = idx;
        return true;
    };

    struct CandidateMaterial {
        std::uint32_t materialIndex = 0;
        bool doubleSided = false;
        bool unlit = false;
        bool hasAnyTexture = false;
        RoleSignature roles[3]{};
    };

    std::vector<CandidateMaterial> texturedCandidates;
    std::vector<CandidateMaterial> untexturedCandidates;
    for (std::size_t m = 0; m < s.materials.size(); ++m) {
        if (!materialUsedByStatic[m]) continue;
        const auto& md = s.materials[m];
        if (md.alphaMode != scene::AlphaMode::Opaque || md.analyticUnlitGuides) {
            continue;
        }
        if (md.unlit) {
            if (!allowTexturedUnlitDomainArray ||
                !isOpaqueUnlitTexturedDomainArrayCandidate(md)) {
                continue;
            }
            CandidateMaterial cand{};
            cand.materialIndex = static_cast<std::uint32_t>(m);
            cand.doubleSided = md.doubleSided;
            cand.unlit = true;
            if (!buildRoleSig(md.baseColor, kRoleAlbedo, cand.roles[0]) ||
                !cand.roles[0].present) {
                continue;
            }
            cand.hasAnyTexture = true;
            texturedCandidates.push_back(cand);
            continue;
        }
        if (!allowCoreDomainArray ||
            md.transmission != 0.0f || md.clearcoat != 0.0f ||
            md.iridescenceFactor != 0.0f || md.anisotropyStrength != 0.0f ||
            md.sheenColorFactor != math::vec3(0.0f) ||
            (md.occlusion != scene::kNoTexture && md.occlusion != md.metallicRoughness)) {
            continue;
        }
        bool hasExtTex = false;
        for (const scene::TextureIndex ext : {
                 md.emissive, md.transmissionTex, md.specularTex, md.specularColorTex,
                 md.thicknessTex, md.iridescenceTex, md.iridescenceThicknessTex,
                 md.sheenColorTex, md.sheenRoughnessTex, md.clearcoatTex,
                 md.clearcoatRoughnessTex, md.clearcoatNormalTex, md.anisotropyTex}) {
            if (ext != scene::kNoTexture) {
                hasExtTex = true;
                break;
            }
        }
        if (hasExtTex) continue;

        CandidateMaterial cand{};
        cand.materialIndex = static_cast<std::uint32_t>(m);
        cand.doubleSided = md.doubleSided;
        cand.unlit = false;
        if (!buildRoleSig(md.baseColor, kRoleAlbedo, cand.roles[0]) ||
            !buildRoleSig(md.normal, kRoleNormal, cand.roles[1]) ||
            !buildRoleSig(md.metallicRoughness, kRoleMrao, cand.roles[2])) {
            continue;
        }
        cand.hasAnyTexture =
            cand.roles[0].present || cand.roles[1].present || cand.roles[2].present;
        if (cand.hasAnyTexture) {
            texturedCandidates.push_back(cand);
        } else {
            untexturedCandidates.push_back(cand);
        }
    }

    if (texturedCandidates.size() + untexturedCandidates.size() < 2u) {
        return plan;
    }

    struct GroupBuilder {
        bool doubleSided = false;
        bool unlit = false;
        RoleSignature roles[3]{};
        std::vector<std::uint32_t> materialIndices;
    };
    std::vector<GroupBuilder> builders;
    std::vector<std::int32_t> texClaimedGroup(s.textures.size(), -1);

    const auto tryInsertCandidate = [&](const CandidateMaterial& cand) {
        const auto& md = s.materials[cand.materialIndex];
        const scene::TextureIndex matTex[3] = {
            md.baseColor, md.normal, md.metallicRoughness};
        std::int32_t forcedGroup = -1;
        for (int r = 0; r < 3; ++r) {
            if (matTex[r] == scene::kNoTexture) continue;
            const std::int32_t existing = texClaimedGroup[static_cast<std::size_t>(matTex[r])];
            if (existing >= 0) {
                if (forcedGroup >= 0 && forcedGroup != existing) return;
                forcedGroup = existing;
            }
        }

        const auto compatibleWith = [&](const GroupBuilder& g) noexcept {
            if (g.unlit != cand.unlit ||
                g.doubleSided != cand.doubleSided ||
                g.materialIndices.size() >= kMaxDomainArrayMaterialSlices) {
                return false;
            }
            for (int r = 0; r < 3; ++r) {
                if (g.roles[r].present && cand.roles[r].present &&
                    !g.roles[r].matches(cand.roles[r])) {
                    return false;
                }
            }
            return true;
        };

        std::size_t chosen = builders.size();
        if (forcedGroup >= 0) {
            const auto fg = static_cast<std::size_t>(forcedGroup);
            if (!compatibleWith(builders[fg])) return;
            chosen = fg;
        } else {
            for (std::size_t gi = 0; gi < builders.size(); ++gi) {
                if (compatibleWith(builders[gi])) {
                    chosen = gi;
                    break;
                }
            }
            if (chosen == builders.size()) {
                GroupBuilder fresh{};
                fresh.doubleSided = cand.doubleSided;
                fresh.unlit = cand.unlit;
                builders.push_back(std::move(fresh));
            }
        }

        auto& dst = builders[chosen];
        for (int r = 0; r < 3; ++r) {
            if (!dst.roles[r].present && cand.roles[r].present) {
                dst.roles[r] = cand.roles[r];
            }
            if (matTex[r] != scene::kNoTexture) {
                texClaimedGroup[static_cast<std::size_t>(matTex[r])] =
                    static_cast<std::int32_t>(chosen);
            }
        }
        dst.materialIndices.push_back(cand.materialIndex);
    };

    for (const auto& cand : texturedCandidates) tryInsertCandidate(cand);
    for (const auto& cand : untexturedCandidates) tryInsertCandidate(cand);

    plan.materialToGroup.assign(s.materials.size(), DomainArrayCoalescingPlan::kNotCoalesced);
    plan.materialToSlice.assign(s.materials.size(), 0u);
    plan.preallocatedLayerViews.assign(s.textures.size(), nullptr);
    plan.arrayTextureAliasOf.assign(s.textures.size(), -1);

    for (const auto& b : builders) {
        if (b.materialIndices.size() < 2u) continue;
        DomainArrayGroupPlan group{};
        group.doubleSided = b.doubleSided;
        group.materialIndices = b.materialIndices;

        const auto allocateRoleArray = [&](int r) -> std::shared_ptr<vk::Image> {
            if (!b.roles[r].present) return nullptr;
            std::vector<std::uint32_t> primaryTexIndices;
            std::unordered_map<std::string, std::uint32_t> keyToPrimary;
            for (const std::uint32_t matIdx : b.materialIndices) {
                const auto& md = s.materials[matIdx];
                const scene::TextureIndex tIdx = (r == 0) ? md.baseColor
                    : (r == 1) ? md.normal : md.metallicRoughness;
                if (tIdx == scene::kNoTexture) continue;
                const auto u = static_cast<std::size_t>(tIdx);
                if (std::find(primaryTexIndices.begin(), primaryTexIndices.end(),
                              static_cast<std::uint32_t>(u)) != primaryTexIndices.end() ||
                    plan.arrayTextureAliasOf[u] >= 0) {
                    continue;
                }
                const auto& ts = s.textures[u];
                if (ts.preparedPayload && !ts.verifiedContentSha256.empty()) {
                    const std::string key = preparedTextureCacheKey(ts, *ts.preparedPayload);
                    auto [it, inserted] =
                        keyToPrimary.emplace(key, static_cast<std::uint32_t>(u));
                    if (!inserted) {
                        plan.arrayTextureAliasOf[u] = static_cast<std::int32_t>(it->second);
                        continue;
                    }
                }
                primaryTexIndices.push_back(static_cast<std::uint32_t>(u));
            }
            if (primaryTexIndices.empty()) return nullptr;

            const auto& sig = b.roles[r];
            vk::Image::CreateInfo info{};
            info.width = sig.width;
            info.height = sig.height;
            info.format = sig.format;
            info.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            info.aspect = VK_IMAGE_ASPECT_COLOR_BIT;
            info.magFilter = sig.magFilter;
            info.minFilter = sig.minFilter;
            info.mipmapMode = sig.mipmapMode;
            info.maxLod = sig.maxLod;
            info.addressU = sig.addressU;
            info.addressV = sig.addressV;
            info.addressW = sig.addressU;
            info.maxAnisotropy = sig.maxAnisotropy;
            info.generateMips = false;
            info.explicitMipLevels = sig.mipLevels;
            info.arrayLayers = static_cast<std::uint32_t>(primaryTexIndices.size());
            info.force2DArrayView = true;

            auto arrayOwner = std::make_shared<vk::Image>(ctx, info);
            for (std::uint32_t layer = 0; layer < primaryTexIndices.size(); ++layer) {
                plan.preallocatedLayerViews[primaryTexIndices[layer]] =
                    vk::Image::makeLayer2DView(arrayOwner, layer);
            }
            return arrayOwner;
        };

        group.albedoArrayOwner = allocateRoleArray(0);
        group.normalArrayOwner = allocateRoleArray(1);
        group.mraoArrayOwner = allocateRoleArray(2);

        const auto groupIndex = static_cast<std::uint32_t>(plan.groups.size());
        for (std::size_t si = 0; si < group.materialIndices.size(); ++si) {
            const std::uint32_t matIdx = group.materialIndices[si];
            plan.materialToGroup[matIdx] = groupIndex;
            plan.materialToSlice[matIdx] = static_cast<std::uint16_t>(si);
        }
        plan.groups.push_back(std::move(group));
    }

    if (plan.groups.empty()) {
        plan = DomainArrayCoalescingPlan{};
    }
    return plan;
}

DomainArrayCoalescingPlan buildDomainArrayCoalescingPlan(
    const scene::Scene& s,
    vk::Context& ctx,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    bool allowDomainArrayCoalescing) {
    return buildDomainTextureArrayPlan(
        s, ctx, qualityTier, limits,
        allowDomainArrayCoalescing, allowDomainArrayCoalescing);
}

static TextureAdoptionState prepareCandidateTexturesImpl(
    const scene::Scene& s,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    std::span<const scene::ImageProbe> admittedProbes,
    std::span<TextureInputAdmission> admittedInputs,
    const DomainArrayCoalescingPlan* domainArrayPlan = nullptr) {
    if (!admittedProbes.empty() && admittedProbes.size() != s.textures.size()) {
        throw std::invalid_argument("Engine::adopt: texture probe admission size mismatch");
    }
    static_assert(scene::TextureContentFacts::kMaxTextures ==
                  scene::MaterialTextureAssignments::kMaxTextures);

    // Unique prepared generations otherwise leave expired entries; prune only
    // on the adoption owner thread.
    std::erase_if(sceneTextureCache, [](const auto& entry) { return entry.second.expired(); });

    TextureAdoptionState state{};
    state.decodeFailures = std::make_shared<std::vector<std::uint8_t>>(s.textures.size(), 0u);
    state.textureContent = std::make_shared<scene::TextureContentFacts>();
    state.textureContent->textureSlots = s.textures.size();
    if (s.textures.size() <= scene::TextureContentFacts::kMaxTextures) {
        state.textureContent->textures.resize(s.textures.size());
    }
    state.textureNormalEncodings = std::make_shared<std::vector<scene::TextureNormalEncoding>>(
        s.textures.size(), scene::TextureNormalEncoding::Direction);
    state.textureCacheKeys.resize(s.textures.size());
    state.textureAliasOf.assign(s.textures.size(), -1);
    state.textureUploaded.assign(s.textures.size(), 0u);

    const auto mipReductions = classifyTextureMipReductions(s);
    const auto plannedNormalEncodings = selectSceneNormalMipEncodings(mipReductions, limits.adoptNormalMeanMips);

    std::unordered_map<std::string, std::size_t> candidateTextureOwners;
    handle.textures->resize(s.textures.size(), nullptr);

    vk::Context* ctxPtr = &ctx;
    vk::AsyncUploader* uploaderPtr = &uploader;
    if (limits.maxDecodedBytes < 4 || limits.maxDimension == 0)
        throw std::invalid_argument("Engine::adopt: invalid texture preparation limits");
    const auto effectiveDimension = std::min(
        limits.maxDimension, ctx.device().properties().limits.maxImageDimension2D);
    if (!effectiveDimension)
        throw std::runtime_error("Engine::adopt: device has no supported texture dimension");
    for (std::size_t i = 0; i < s.textures.size(); ++i) {
        scene::TextureSource ts = s.textures[i];
        // Validate even when a prepared image is satisfied by a cache hit.
        const VkSamplerMipmapMode mipMode = toVkMipFilter(ts.mip);
        if (ts.preparedPayload &&
            (ts.preparedPayload->width() > effectiveDimension ||
             ts.preparedPayload->height() > effectiveDimension))
            throw scene::TextureDecodeCapacityError("prepared texture exceeds dimension limit");
        if (ts.preparedPayload &&
            !scene::texturePayloadSupportsMipFilter(*ts.preparedPayload, ts.mip)) {
            throw std::invalid_argument(
                "Engine::adopt: mip-filtered sampling requires a complete payload mip chain");
        }
        if (ts.preparedPayload &&
            ts.preparedPayload->normalEncoding() == scene::TextureNormalEncoding::Rgba8Mean &&
            mipReductions[i] != TextureMipReduction::NormalMean) {
            throw std::invalid_argument(
                "Engine::adopt: prepared mean-normal payload requires exclusive linear normal-map use");
        }
        if (!ts.verifiedContentSha256.empty() && !ts.preparedPayload) {
            throw std::invalid_argument(
                "Engine::adopt: verified texture content requires an immutable prepared payload");
        }

        (*state.decodeFailures)[i] = ts.preparedPayload &&
            !ts.preparedPayload->sourceDecodeSucceeded() ? 1u : 0u;
        if (ts.preparedPayload) {
            (*state.textureNormalEncodings)[i] = ts.preparedPayload->normalEncoding();
        }
        if (ts.preparedPayload && i < state.textureContent->textures.size()) {
            state.textureContent->textures[i] = textureContentRecord(*ts.preparedPayload);
        }

        if (domainArrayPlan && i < domainArrayPlan->arrayTextureAliasOf.size() &&
            domainArrayPlan->arrayTextureAliasOf[i] >= 0) {
            state.textureAliasOf[i] = domainArrayPlan->arrayTextureAliasOf[i];
            continue;
        }
        std::shared_ptr<vk::Image> preallocatedArrayView =
            (domainArrayPlan && i < domainArrayPlan->preallocatedLayerViews.size())
                ? domainArrayPlan->preallocatedLayerViews[i]
                : nullptr;

        if (!preallocatedArrayView && ts.preparedPayload && !ts.verifiedContentSha256.empty()) {
            state.textureCacheKeys[i] = preparedTextureCacheKey(ts, *ts.preparedPayload);
            auto cached = sceneTextureCache.find(state.textureCacheKeys[i]);
            if (cached != sceneTextureCache.end()) {
                if (auto image = cached->second.lock()) {
                    (*handle.textures)[i] = std::move(image);
                    continue;
                }
                sceneTextureCache.erase(cached);
            }

            const auto [owner, inserted] =
                candidateTextureOwners.emplace(state.textureCacheKeys[i], i);
            if (!inserted) {
                state.textureAliasOf[i] = static_cast<std::int32_t>(owner->second);
                continue;
            }
        }

        scene::ImageProbe probe{};
        scene::ImageInput input;
        scene::TextureDecodeLimits decodeLimits{limits.maxDecodedBytes, effectiveDimension};
        std::size_t decodedBytes = 0;
        std::size_t workspaceBytes = 0;
        const auto requestedNormalEncoding = plannedNormalEncodings[i];
        if (!ts.preparedPayload) {
            if (!admittedInputs.empty()) {
                probe = admittedInputs[i].probe;
                input = std::move(admittedInputs[i].input);
            } else {
                input = scene::ImageInput(ts.uri);
                probe = admittedProbes.empty() ? input.probe(decodeLimits) : admittedProbes[i];
            }
            const auto footprint = scene::detail::rgba8MipFootprint(
                probe.width, probe.height, ts.mip != scene::TextureSource::MipFilter::Disabled);
            decodedBytes = footprint.baseBytes;
            const auto mipMetadata = std::size_t(footprint.levels) *
                (sizeof(scene::TextureMipSlice) + sizeof(vk::ImageUploadRegion) +
                 sizeof(VkBufferImageCopy));
            const std::size_t meanScratchBytes =
                (footprint.levels > 1u &&
                 requestedNormalEncoding == scene::TextureNormalEncoding::Rgba8Mean)
                    ? scene::normalMeanScratchBytes(probe.width, probe.height)
                    : 0u;
            workspaceBytes = scene::detail::checkedWorkspaceAdd(
                scene::detail::checkedWorkspaceAdd(
                    scene::detail::checkedWorkspaceAdd(decodedBytes, footprint.chainBytes),
                    mipMetadata),
                meanScratchBytes);
            // A changed source cannot legitimately exceed its admitted probe.
            decodeLimits.maxDecodedBytes = std::min(decodeLimits.maxDecodedBytes, decodedBytes);
            decodeLimits.maxDimension = std::min(decodeLimits.maxDimension,
                                                 std::max(probe.width, probe.height));
        }
        // Prepared uploads use the same job cap as decoded textures and later
        // mesh uploads. Cache hits and aliases above enqueue no work.
        state.textureUploaded[i] = 1u;
        uploadJobs.enqueue(taskGraph,
            [ctxPtr, uploaderPtr, qualityTier, ts, mipMode, i, probe, decodeLimits,
             input = std::move(input),
             preallocatedArrayView = std::move(preallocatedArrayView),
             requestedNormalEncoding, texVec = handle.textures,
             decodeFailures = state.decodeFailures,
             textureContent = state.textureContent,
             textureNormalEncodings = state.textureNormalEncodings]() mutable {
                std::shared_ptr<const scene::TexturePayload> payload = ts.preparedPayload;
                if (!payload) {
                    const auto decoded = [&] {
                        // Empty the stored task capture before decoding, so
                        // future-owned callable state cannot retain the lease.
                        auto decodingInput = std::move(input);
                        return decodingInput.decode(decodeLimits);
                    }();
                    if (decoded.ok && (decoded.width != probe.width || decoded.height != probe.height))
                        throw scene::TextureDecodeCapacityError("texture extent changed after admission probe");
                    (*decodeFailures)[i] = decoded.ok ? 0u : 1u;
                    payload = std::make_shared<scene::TexturePayload>(
                        scene::TexturePayload::fromDecodedRgba8(decoded, ts, requestedNormalEncoding));
                }
                const auto payloadValidation = scene::validateTexturePayload(*payload);
                if (!payloadValidation.ok) {
                    throw std::runtime_error(
                        "Engine::adopt: invalid prepared texture payload: " +
                        payloadValidation.diagnostic);
                }
                (*textureNormalEncodings)[i] = payload->normalEncoding();

                vk::Image::CreateInfo info;
                info.width      = payload->width();
                info.height     = payload->height();
                info.format     = toVkFormat(payload->format());
                info.usage      = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                info.aspect     = VK_IMAGE_ASPECT_COLOR_BIT;
                info.magFilter  = toVkFilter(ts.mag);
                info.minFilter  = toVkFilter(ts.min);
                info.mipmapMode = mipMode;
                if (ts.mip == scene::TextureSource::MipFilter::Disabled)
                    info.maxLod = 0.0f;
                info.addressU   = toVkWrap(ts.wrapU);
                info.addressV   = toVkWrap(ts.wrapV);
                info.addressW   = toVkWrap(ts.wrapU);
                const float qualityAnisotropy = materialSamplerAnisotropy(qualityTier);
                const bool anisotropyUseful =
                    (ts.role == scene::TextureSource::Role::Color ||
                     ts.role == scene::TextureSource::Role::LinearColor) &&
                    ts.mip != scene::TextureSource::MipFilter::Disabled &&
                    ts.min == scene::TextureSource::Filter::Linear &&
                    ts.mag == scene::TextureSource::Filter::Linear;
                info.maxAnisotropy = (anisotropyUseful && qualityAnisotropy > 0.0f &&
                                      ctxPtr->device().supportsAnisotropy())
                    ? std::min(qualityAnisotropy,
                               ctxPtr->device().properties().limits.maxSamplerAnisotropy)
                    : 0.0f;
                info.generateMips = false;
                info.explicitMipLevels = payload->mipLevels();

                if (!ctxPtr->device().supportsTextureFormat(info.format, true)) {
                    throw std::runtime_error(
                        std::string("Engine::adopt: texture format unsupported for sampled upload: ") +
                        scene::texturePayloadFormatName(payload->format()));
                }

                auto image = preallocatedArrayView
                    ? std::move(preallocatedArrayView)
                    : std::make_shared<vk::Image>(*ctxPtr, info);

                std::vector<vk::ImageUploadRegion> regions;
                regions.reserve(payload->mips().size());
                for (const auto& mip : payload->mips()) {
                    vk::ImageUploadRegion reg{};
                    reg.dataOffset = mip.offset;
                    reg.dataSize = mip.size;
                    reg.extent = {mip.width, mip.height, 1};
                    reg.mipLevel = mip.level;
                    reg.baseArrayLayer = 0;
                    reg.layerCount = 1;
                    regions.push_back(reg);
                }

                uploaderPtr->uploadImageRegions(
                    *image,
                    payload->bytes().data(), payload->bytes().size(), regions,
                    kTextureConsumerStage, kTextureConsumerAccess);
                if (!ts.preparedPayload && i < textureContent->textures.size()) {
                    textureContent->textures[i] = textureContentRecord(*payload);
                }

                (*texVec)[i] = std::move(image);
            }, decodedBytes, workspaceBytes);
    }

    return state;
}

TextureAdoptionState prepareCandidateTextures(
    const scene::Scene& s,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    std::span<const scene::ImageProbe> admittedProbes) {
    return prepareCandidateTexturesImpl(s, ctx, taskGraph, uploader, qualityTier,
        limits, sceneTextureCache, handle, uploadJobs, admittedProbes, {});
}

TextureAdoptionState prepareAdmittedCandidateTextures(
    const scene::Scene& s,
    vk::Context& ctx,
    core::TaskGraph& taskGraph,
    vk::AsyncUploader& uploader,
    QualityTier qualityTier,
    const TextureAdoptionLimits& limits,
    TextureCachePublicationGuard::Cache& sceneTextureCache,
    scene::SceneHandle& handle,
    AdoptionJobWindow& uploadJobs,
    std::vector<TextureInputAdmission> admittedInputs,
    const DomainArrayCoalescingPlan* domainArrayPlan) {
    if (admittedInputs.size() != s.textures.size()) {
        throw std::invalid_argument("Engine::adopt: texture input admission size mismatch");
    }
    return prepareCandidateTexturesImpl(s, ctx, taskGraph, uploader, qualityTier,
        limits, sceneTextureCache, handle, uploadJobs, {}, admittedInputs,
        domainArrayPlan);
}

void finalizeAdoptedTextures(
    TextureAdoptionState& state,
    scene::SceneHandle& handle) {
    handle.failedTextureDecodes = static_cast<std::uint32_t>(
        std::count(state.decodeFailures->begin(), state.decodeFailures->end(), std::uint8_t{1}));

    for (std::size_t i = 0; i < state.textureAliasOf.size(); ++i) {
        if (state.textureAliasOf[i] < 0) continue;
        const auto owner = static_cast<std::size_t>(state.textureAliasOf[i]);
        if (owner >= handle.textures->size() || !(*handle.textures)[owner]) {
            throw std::runtime_error(
                "Engine::adopt: prepared texture alias owner did not publish an image");
        }
        (*handle.textures)[i] = (*handle.textures)[owner];
        if (state.textureNormalEncodings &&
            owner < state.textureNormalEncodings->size() &&
            i < state.textureNormalEncodings->size()) {
            (*state.textureNormalEncodings)[i] = (*state.textureNormalEncodings)[owner];
        }
    }

    completeTextureContentFacts(*state.textureContent, *handle.textures);
    handle.textureContent = std::move(state.textureContent);

    handle.textureSampling = scene::TextureSamplingFacts::begin();
    for (const auto& image : *handle.textures) {
        handle.textureSampling.observe(
            image ? image->samplerState() : nullptr,
            image ? image->format() : VK_FORMAT_UNDEFINED,
            image ? image->mipLevels() : 0);
    }
}

} // namespace mgfx::scene_adopt
