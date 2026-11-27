#pragma once

#include <string>
#include <span>
#include "gameplay/combat/AttackExposure.h"
#include "persistence/BoundedFormat.h"

namespace mdojo {
inline bool appendAttackCountsJson(std::string& result, const AttackExposureCounts& b) {
    char chunk[384];
    if (!formatInto(chunk, sizeof(chunk),
        "\"admitted\":%u,\"launched\":%u,\"resolved\":%u,"
        "\"cancelledBeforeLaunch\":%u,\"cancelledAfterLaunch\":%u,\"charging\":%u,\"hostile\":%u}",
        b.admitted, b.launched, b.resolved, b.cancelledBeforeLaunch,
        b.cancelledAfterLaunch, b.charging, b.hostile)) return false;
    result += chunk;
    return true;
}
inline bool appendAttackHistogramJson(std::string& result, std::span<const std::uint32_t> values) {
    char chunk[16];
    result += "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (!formatInto(chunk, sizeof(chunk), "%s%u", i ? "," : "", values[i])) return false;
        result += chunk;
    }
    result += "]";
    return true;
}
[[nodiscard]] inline std::string attackExposureJson(const AttackExposureSummary& s, bool& ok) {
    ok = false;
    if (!validAttackExposure(s)) return {};
    char chunk[512]; // reusable downstream chunk, not a large native-frame buffer
    if (!formatInto(chunk, sizeof(chunk),
        "{\"available\":%s,\"policy\":\"%s\",\"laneCount\":%u,"
        "\"lastActorLifetime\":%llu,\"lastAttackId\":%llu,\"rejectedAdmissions\":%u,\"blockCount\":%u,\"lastContinuity\":%u,\"buckets\":[",
        s.available ? "true" : "false", kAttackExposurePolicyName,
        static_cast<unsigned>(kAttackAuthoredLanes),
        static_cast<unsigned long long>(s.lastActorLifetime),
        static_cast<unsigned long long>(s.lastAttackId), s.rejectedAdmissions, s.blockCount, s.lastContinuity)) return {};
    std::string result(chunk);
    for (std::size_t i = 0; i < s.buckets.size(); ++i) {
        const auto& b = s.buckets[i];
        if (!formatInto(chunk, sizeof(chunk),
            "%s{\"kind\":\"%s\",\"authoredLane\":%u,\"admitted\":%u,\"launched\":%u,"
            "\"resolved\":%u,\"cancelledBeforeLaunch\":%u,\"cancelledAfterLaunch\":%u,"
            "\"charging\":%u,\"hostile\":%u}", i ? "," : "",
            i < kAttackAuthoredLanes + 1 ? "ranged" : "melee",
            static_cast<unsigned>(i % (kAttackAuthoredLanes + 1)),
            b.admitted, b.launched, b.resolved, b.cancelledBeforeLaunch,
            b.cancelledAfterLaunch, b.charging, b.hostile)) return {};
        result += chunk;
    }
    result += "],\"blocks\":[";
    for (std::size_t i = 0; i < s.blockCount; ++i) {
        const auto& b = s.blocks[i];
        if (!formatInto(chunk, sizeof(chunk),
            "%s{\"blockIndex\":%u,\"firstAttackId\":%llu,\"lastAttackId\":%llu,"
            "\"firstContinuity\":%u,\"lastContinuity\":%u,\"segmentCount\":%u,\"kinds\":[",
            i ? "," : "", static_cast<unsigned>(i + 1),
            static_cast<unsigned long long>(b.firstAttackId), static_cast<unsigned long long>(b.lastAttackId),
            b.firstContinuity, b.lastContinuity, b.segmentCount)) return {};
        result += chunk;
        for (std::size_t kind = 0; kind < 2; ++kind) {
            result += kind == 0 ? "{\"kind\":\"ranged\"," : ",{\"kind\":\"melee\",";
            if (!appendAttackCountsJson(result, b.kinds[kind])) return {};
        }
        result += "],\"warningBearings\":";
        if (!appendAttackHistogramJson(result, b.warningBearings)) return {};
        result += ",\"commitBearings\":";
        if (!appendAttackHistogramJson(result, b.commitBearings)) return {};
        result += ",\"resolutions\":";
        if (!appendAttackHistogramJson(result, b.resolutions)) return {};
        result += ",\"resolutionsByKind\":[";
        for (std::size_t kind = 0; kind < 2; ++kind) {
            if (kind != 0) result += ",";
            if (!appendAttackHistogramJson(result, b.resolutionsByKind[kind])) return {};
        }
        result += "],\"cutFollowups\":{";
        if (!formatInto(chunk, sizeof(chunk),
            "\"started\":%u,\"pending\":%u,\"outcomes\":",
            b.cutFollowups.started, b.cutFollowups.pending)) return {};
        result += chunk;
        if (!appendAttackHistogramJson(result, b.cutFollowups.outcomes)) return {};
        result += "}}";
    }
    result += "]}";
    ok = true;
    return result;
}
} // namespace mdojo
