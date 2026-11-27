#pragma once

// Screen-space HUD layout for the desktop preview.
//
// Pure presentation math: reads gameplay state, emits fixed-capacity text
// lines (pixel anchor + size + color) that DojoApp replays through
// mgfx::Drawable::drawText. No mgfx/Vulkan dependencies, so tests can
// validate the layout headless. The font atlas bakes ASCII 32..126 only,
// so the HUD "symbols" are glyph-built: bars like [########--], markers
// like <HP> and <EN>.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>

#include <glm/glm.hpp>

#include "gameplay/GameSystem.h"
#include "tracking/GuidedReachCalibration.h"
#include "tracking/TrackingFrame.h"

namespace mdojo {

struct HudLine {
    char      text[64] = {};
    glm::vec2 anchorPx{0.0f};
    float     pxSize = 24.0f;
    glm::vec4 color{1.0f};
};

// A notice describes an interrupted/recovered runtime condition; normal lines
// describe ongoing context. Keeping the distinction at the fixed layout
// boundary prevents optional context from starving an actionable one-shot cue.
enum class HudLinePriority : uint8_t {
    Normal,
    Notice,
};

struct HudLayout {
    // 18 fixed lines keep the hot presentation path allocation-free. Fifteen
    // carry steady HUD/context while three are mechanically reserved for the
    // independent source-handoff, tracking-recovery, and presentation-recovery
    // notices. Dense optional context may be suppressed; actionable recovery
    // truth must not be.
    static constexpr std::size_t kMaxLines = 18;
    static constexpr std::size_t kReservedNoticeLines = 3;
    static constexpr std::size_t kMaxNormalLines =
        kMaxLines - kReservedNoticeLines;
    HudLine     lines[kMaxLines];
    std::size_t count = 0;
    std::size_t normalCount = 0;

    HudLine* add(HudLinePriority priority = HudLinePriority::Normal) {
        if (count >= kMaxLines ||
            (priority == HudLinePriority::Normal && normalCount >= kMaxNormalLines)) {
            return nullptr;
        }
        if (priority == HudLinePriority::Normal) ++normalCount;
        return &lines[count++];
    }
};

namespace hud {

constexpr int   kBarSlots   = 10;
constexpr float kMarginPx   = 28.0f;
constexpr float kTextPx     = 30.0f;
constexpr float kScorePx    = 40.0f;
constexpr float kComboPx    = 34.0f;
constexpr float kLineGapPx  = 40.0f;
// DejaVu Sans Mono: 0.602 em advance × ~1.17 em per stb pixel-height →
// ~0.70 of the pixel size per glyph; good enough to right-align / centre
// fixed-format strings without real font metrics.
constexpr float kGlyphAspect = 0.70f;

constexpr glm::vec4 kHpColor{0.95f, 0.25f, 0.20f, 1.0f};
constexpr glm::vec4 kEnergyColor{0.25f, 0.65f, 1.0f, 1.0f};
constexpr glm::vec4 kEnergyEmptyColor{0.55f, 0.55f, 0.60f, 1.0f};
constexpr glm::vec4 kScoreColor{1.0f, 0.85f, 0.30f, 1.0f};
constexpr glm::vec4 kComboColor{1.0f, 0.55f, 0.15f, 1.0f};
constexpr glm::vec4 kStatsColor{0.75f, 0.78f, 0.85f, 0.9f};
constexpr glm::vec4 kCriticalColor{1.0f, 0.15f, 0.10f, 1.0f};
constexpr glm::vec4 kMovementColor{0.55f, 0.90f, 0.65f, 0.85f};
// Distinct from kScoreColor (gold) so a fresh unlock reads as its own event,
// not just a louder score line.
constexpr glm::vec4 kAchievementColor{0.55f, 1.0f, 0.55f, 1.0f};
constexpr glm::vec4 kFocusColor{0.65f, 0.80f, 1.0f, 0.92f};
constexpr glm::vec4 kTrackingLiveColor{0.50f, 1.0f, 0.72f, 0.90f};
constexpr glm::vec4 kTrackingSyntheticColor{0.55f, 0.82f, 1.0f, 0.90f};
constexpr glm::vec4 kTrackingReplayColor{0.82f, 0.66f, 1.0f, 0.90f};
constexpr glm::vec4 kTrackingCautionColor{1.0f, 0.76f, 0.25f, 0.95f};
constexpr glm::vec4 kTrackingLostColor{1.0f, 0.22f, 0.16f, 0.95f};
constexpr glm::vec4 kTrackingRecoveredColor{0.42f, 1.0f, 0.78f, 0.95f};
constexpr glm::vec4 kPresentationRecoveryColor{0.45f, 0.95f, 1.0f, 0.95f};
constexpr glm::vec4 kSceneAssetReadyColor{0.58f, 0.86f, 1.0f, 0.88f};
constexpr glm::vec4 kSceneAssetFallbackColor{1.0f, 0.72f, 0.24f, 0.95f};
constexpr float     kBottomMarginPx = 44.0f;

// A non-finite numerator or maximum is unknown, even when the other operand
// would have taken the zero-maximum fallback. Preserve the ordinary float
// ratio and saturate the rare overflow of two finite operands.
inline float barFraction(float value, float maximum) noexcept {
    if (!std::isfinite(value) || !std::isfinite(maximum))
        return std::numeric_limits<float>::quiet_NaN();
    if (maximum <= 0.0f) return 0.0f;
    const float fraction = value / maximum;
    return std::isfinite(fraction) ? fraction : (value > 0.0f ? 1.0f : 0.0f);
}

// "[####------]" for value01 in 0..1; unknown values use question marks.
inline void barInto(char* out, std::size_t outSize, float value01) {
    if (!out || outSize == 0) return;
    const bool known = std::isfinite(value01);
    const int filled = known ? static_cast<int>(
        std::clamp(value01, 0.0f, 1.0f) * kBarSlots + 0.5f) : 0;
    std::size_t i = 0;
    auto put = [&](char c) { if (i + 1 < outSize) out[i++] = c; };
    put('[');
    for (int s = 0; s < kBarSlots; ++s) put(!known ? '?' : s < filled ? '#' : '-');
    put(']');
    out[i] = '\0';
}

inline float textWidthPx(const char* text, float pxSize) {
    return static_cast<float>(std::strlen(text)) * pxSize * kGlyphAspect;
}

// Keep a dynamic label inside its assigned horizontal lane without allocating
// or asking the renderer for font metrics. This is intentionally a layout
// policy, not a Drawable concern: the same fixed-width estimate already owns
// HUD centering/right alignment, and resize handling remains pure/headless.
inline float fitTextPx(const char* text, float preferredPx, float maxWidthPx) {
    if (text == nullptr || text[0] == '\0' || preferredPx <= 0.0f || maxWidthPx <= 0.0f) {
        return 0.0f;
    }
    const float naturalWidth = textWidthPx(text, preferredPx);
    return naturalWidth <= maxWidthPx ? preferredPx
                                      : preferredPx * maxWidthPx / naturalWidth;
}

}  // namespace hud

// Build the frame's HUD from a system-agnostic HudModel. fbWidth/fbHeight are
// the framebuffer size in pixels (anchors are top-left based). Both game
// systems populate a HudModel, so this builder never names a concrete mode.
inline HudLayout buildDojoHud(const HudModel& m,
                              float fbWidth, float fbHeight) {
    HudLayout layout;
    char bar[hud::kBarSlots + 4];

    // ── Top-left: hull integrity + saber energy ─────────────────────────
    if (HudLine* hp = layout.add()) {
        hud::barInto(bar, sizeof(bar), hud::barFraction(m.health, m.maxHealth));
        std::snprintf(hp->text, sizeof(hp->text), "<HP> %s %3.0f", bar, m.health);
        hp->anchorPx = {hud::kMarginPx, hud::kMarginPx};
        hp->pxSize   = hud::kTextPx;
        // Pulse towards white while the player-hit flash is live.
        hp->color = glm::mix(hud::kHpColor, glm::vec4(1.0f), m.playerHitFlash01);
    }
    if (HudLine* en = layout.add()) {
        hud::barInto(bar, sizeof(bar), hud::barFraction(m.energy, m.maxEnergy));
        std::snprintf(en->text, sizeof(en->text), "<EN> %s %3.0f", bar, m.energy);
        en->anchorPx = {hud::kMarginPx, hud::kMarginPx + hud::kLineGapPx};
        en->pxSize   = hud::kTextPx;
        en->color = m.energy > 0.0f ? hud::kEnergyColor : hud::kEnergyEmptyColor;
    }

    // ── Top-centre: score, then the flow combo while it lives ───────────
    if (HudLine* score = layout.add()) {
        std::snprintf(score->text, sizeof(score->text), "SCORE %u", m.score);
        score->pxSize   = hud::kScorePx;
        score->anchorPx = {(fbWidth - hud::textWidthPx(score->text, score->pxSize)) * 0.5f,
                           hud::kMarginPx};
        score->color = hud::kScoreColor;
    }
    if (m.combo >= 2) {
        if (HudLine* combo = layout.add()) {
            std::snprintf(combo->text, sizeof(combo->text), "COMBO x%u", m.combo);
            combo->pxSize   = hud::kComboPx;
            combo->anchorPx = {(fbWidth - hud::textWidthPx(combo->text, combo->pxSize)) * 0.5f,
                               hud::kMarginPx + hud::kLineGapPx + 6.0f};
            combo->color = hud::kComboColor;
        }
    }

    // ── Top-centre banner: current level (MeTaImmOrTaL only) ─────────────
    if (m.levelLabel[0] != '\0') {
        if (HudLine* lvl = layout.add()) {
            std::snprintf(lvl->text, sizeof(lvl->text), "%s", m.levelLabel);
            lvl->pxSize   = hud::kTextPx;
            lvl->anchorPx = {(fbWidth - hud::textWidthPx(lvl->text, lvl->pxSize)) * 0.5f,
                             hud::kMarginPx + 2.0f * hud::kLineGapPx + 12.0f};
            lvl->color = hud::kStatsColor;
        }
    }

    // ── Top-right: session stats ─────────────────────────────────────────
    // BLOCK (off-hand guard) only earns screen space once it has ever fired
    // this session -- FlowGuideMode and a marksman-only run never touch it,
    // so a permanent "BLOCK 0" would just be noise on top of DEFLECT/HITS.
    const float maxStatsWidth = fbWidth - 2.0f * hud::kMarginPx;
    // A nonzero swapchain can still be narrower than the HUD margins during
    // extreme resize/minimize transitions. Suppress this optional readout
    // rather than emitting a zero-size line with an off-screen anchor.
    if (maxStatsWidth > 0.0f) {
        if (HudLine* stats = layout.add()) {
            if (m.focusBonusPoints > 0) {
                // The full four-label spelling exceeds HudLine's fixed 64-byte
                // text budget at uint32 maxima. This compact, explicit form
                // keeps one line and one source of score provenance rather than
                // silently truncating or consuming an app-overlay slot.
                std::snprintf(stats->text, sizeof(stats->text), "DEFLECT %u HITS %u BLK %u F+%u",
                              m.deflections, m.hitsTaken, m.offHandBlocks,
                              m.focusBonusPoints);
            } else if (m.offHandBlocks > 0) {
                std::snprintf(stats->text, sizeof(stats->text), "DEFLECT %u  HITS %u  BLOCK %u",
                              m.deflections, m.hitsTaken, m.offHandBlocks);
            } else {
                std::snprintf(stats->text, sizeof(stats->text), "DEFLECT %u  HITS %u",
                              m.deflections, m.hitsTaken);
            }
            // Stats are the only top-right HUD line whose width grows with four
            // counters. Fit it to the current swapchain lane so a narrow resize
            // cannot push the focus-attribution suffix off screen.
            stats->pxSize = hud::fitTextPx(stats->text, hud::kTextPx, maxStatsWidth);
            stats->anchorPx = {fbWidth - hud::textWidthPx(stats->text, stats->pxSize) -
                                   hud::kMarginPx,
                               hud::kMarginPx};
            stats->color = hud::kStatsColor;
        }
    }

    // ── Centre: integrity depleted ───────────────────────────────────────
    if (m.health <= 0.0f) {
        if (HudLine* crit = layout.add()) {
            std::snprintf(crit->text, sizeof(crit->text), "!! SYSTEMS CRITICAL !!");
            crit->pxSize   = hud::kScorePx;
            crit->anchorPx = {(fbWidth - hud::textWidthPx(crit->text, crit->pxSize)) * 0.5f,
                              hud::kMarginPx + 3.0f * hud::kLineGapPx};
            crit->color = hud::kCriticalColor;
        }
    }

    // ── Bottom-centre: live movement coaching cue (MovementCoverage) ────
    if (m.movementPrompt[0] != '\0') {
        if (HudLine* move = layout.add()) {
            std::snprintf(move->text, sizeof(move->text), "%s", m.movementPrompt);
            move->pxSize   = hud::kTextPx;
            move->anchorPx = {(fbWidth - hud::textWidthPx(move->text, move->pxSize)) * 0.5f,
                              fbHeight - hud::kBottomMarginPx};
            move->color = hud::kMovementColor;
        }
    }

    return layout;
}

// Optional app-owned session context: source-time remaining plus, when the
// selected Wellness curriculum has a finite goal, completed stillness holds.
// It stays outside HudModel because duration/goal selection is process policy,
// whereas HudModel is gameplay's read-only state snapshot.
inline void appendSessionProgress(HudLayout& layout, const char* text) {
    if (text == nullptr || text[0] == '\0') return;
    if (HudLine* line = layout.add()) {
        std::snprintf(line->text, sizeof(line->text), "%s", text);
        line->anchorPx = {hud::kMarginPx, hud::kMarginPx + 2.0f * hud::kLineGapPx};
        line->pxSize = hud::kTextPx;
        line->color = hud::kFocusColor;
    }
}

// One bounded presentation primitive for app-owned overlays. GameSystem HUD
// state is built above; the composition root may append independent events
// (career context, achievement unlocks) without making either one gameplay
// truth. Returning false makes a full layout or empty text a harmless no-op.
// The three one-shot recovery/handoff callers use `Notice`, which consumes a
// reserved slot rather than competing with ongoing optional HUD context.
inline bool appendCenteredHudLine(HudLayout& layout, const char* text, float fbWidth,
                                  float y, const glm::vec4& color,
                                  float pxSize = hud::kTextPx,
                                  HudLinePriority priority = HudLinePriority::Normal) {
    if (text == nullptr || text[0] == '\0') return false;
    HudLine* line = layout.add(priority);
    if (line == nullptr) return false;
    std::snprintf(line->text, sizeof(line->text), "%s", text);
    line->pxSize   = pxSize;
    line->anchorPx = {(fbWidth - hud::textWidthPx(line->text, line->pxSize)) * 0.5f, y};
    line->color    = color;
    return true;
}

// Optional app-owned cue for the carried training plan. It deliberately stays
// outside HudModel: the plan is derived from career persistence in DojoApp's
// composition root, not from the per-frame GameSystem truth. `reviewOnly`
// makes a replay honest: it can show the prior career context without claiming
// the neutral replay simulation is being tuned by it.
inline void appendTrainingFocusBanner(HudLayout& layout, const char* title,
                                      bool reviewOnly, bool hasLevelBanner,
                                      float fbWidth) {
    if (title == nullptr || title[0] == '\0') return;
    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "%s%s", reviewOnly ? "REVIEW: " : "", title);
    (void)appendCenteredHudLine(
        layout, text, fbWidth,
        hud::kMarginPx + (hasLevelBanner ? 3.0f : 2.0f) * hud::kLineGapPx + 12.0f,
        hud::kFocusColor);
}

// Optional extra line the app loop appends when a fresh achievement unlock is
// on screen. Achievements and training focus are both app-owned presentation
// glue, but have independent data ownership; reserve separate lines for them.
inline void appendAchievementBanner(HudLayout& layout, const char* text, float fbWidth) {
    (void)appendCenteredHudLine(layout, text, fbWidth,
                                hud::kMarginPx + 4.0f * hud::kLineGapPx,
                                hud::kAchievementColor);
}

// Startup asset adoption is immutable scene provenance. It stays outside
// HudModel because rules never decide whether authored geometry or a
// procedural fallback was rendered.
inline void appendSceneAssetStatus(HudLayout& layout, const char* text,
                                   bool fallbackActive, float fbWidth) {
    (void)appendCenteredHudLine(layout, text, fbWidth,
                                hud::kMarginPx + 5.0f * hud::kLineGapPx,
                                fallbackActive ? hud::kSceneAssetFallbackColor
                                               : hud::kSceneAssetReadyColor,
                                hud::kTextPx);
}

// A High-tier ambient probe changes only a quarantined presentation shader.
// Keep its identity visibly attached to an inspected frame without allowing
// this app policy to enter gameplay HUD truth or the simulation.
inline void appendMeshAmbientProbeStatus(HudLayout& layout, const char* probe,
                                         float fbWidth) {
    if (probe == nullptr || probe[0] == '\0' || std::strcmp(probe, "stable") == 0) return;
    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "AMBIENT PROBE: %s", probe);
    (void)appendCenteredHudLine(layout, text, fbWidth,
                                hud::kMarginPx + 6.0f * hud::kLineGapPx,
                                hud::kFocusColor, hud::kTextPx);
}

// Presentation-only provenance for the desktop preview. This deliberately
// reads the canonical frame but never changes it: an operator can see whether
// a session is driven by live XR, desktop input, scripted mock, or replay and
// which poses are actually valid without confusing that status with gameplay
// authority.
enum class TrackingHudSource : uint8_t {
    LiveXR,
    Desktop,
    MockSaber,
    MockGuardDrill,
    Replay,
};

// Presentation classification only. The right controller is the active saber
// hand for the current desktop harness, so a missing head or right pose is a
// clear loss condition; a missing left pose remains an actionable caution for
// symmetry/guard work without stopping the run or mutating tracking truth.
enum class TrackingHudHealth : uint8_t {
    Ready,
    OffHandUntracked,
    SaberUntracked,
    HeadUntracked,
    HeadAndSaberUntracked,
};

inline TrackingHudHealth trackingHudHealthForFrame(const TrackingFrame& frame) {
    const bool head = frame.headsetTracked != 0;
    const bool saber = frame.rightControllerTracked != 0;
    if (!head && !saber) return TrackingHudHealth::HeadAndSaberUntracked;
    if (!head) return TrackingHudHealth::HeadUntracked;
    if (!saber) return TrackingHudHealth::SaberUntracked;
    if (frame.leftControllerTracked == 0) return TrackingHudHealth::OffHandUntracked;
    return TrackingHudHealth::Ready;
}

// Replay is a presentation mode, not a replacement for the captured source.
// Outside replay, derive the label from canonical frame truth so the HUD
// cannot drift from recorder/review provenance when a new source is added.
inline TrackingHudSource trackingHudSourceForFrame(const TrackingFrame& frame,
                                                   bool replayPresentation) {
    if (replayPresentation) return TrackingHudSource::Replay;
    switch (static_cast<TrackingSourceKind>(frame.sourceKind)) {
        case TrackingSourceKind::LiveXR:         return TrackingHudSource::LiveXR;
        case TrackingSourceKind::Desktop:        return TrackingHudSource::Desktop;
        case TrackingSourceKind::MockGuardDrill: return TrackingHudSource::MockGuardDrill;
        case TrackingSourceKind::MockSaber:      return TrackingHudSource::MockSaber;
    }
    return TrackingHudSource::LiveXR;  // invalid values are rejected at persistence ingress
}

inline const char* trackingHudHealthName(TrackingHudHealth health) {
    switch (health) {
        case TrackingHudHealth::Ready: return "OK";
        case TrackingHudHealth::OffHandUntracked: return "OFFHAND UNTRACKED";
        case TrackingHudHealth::SaberUntracked: return "SABER LOST";
        case TrackingHudHealth::HeadUntracked: return "HEAD LOST";
        case TrackingHudHealth::HeadAndSaberUntracked: return "HEAD+SABER LOST";
    }
    return "UNKNOWN";
}

inline void appendTrackingStatus(HudLayout& layout, const TrackingFrame& frame,
                                 TrackingHudSource source, float fbWidth,
                                 float fbHeight, bool recordingFailed = false) {
    const char* sourceLabel = "MOCK SABER";
    glm::vec4 color = hud::kTrackingSyntheticColor;
    switch (source) {
        case TrackingHudSource::LiveXR:
            sourceLabel = "LIVE XR";
            color = hud::kTrackingLiveColor;
            break;
        case TrackingHudSource::Desktop:
            sourceLabel = "DESKTOP";
            break;
        case TrackingHudSource::Replay:
            sourceLabel = "REPLAY";
            color = hud::kTrackingReplayColor;
            break;
        case TrackingHudSource::MockGuardDrill:
            sourceLabel = "MOCK GUARD";
            break;
        case TrackingHudSource::MockSaber:
            break;
    }

    const TrackingHudHealth health = trackingHudHealthForFrame(frame);
    if (health == TrackingHudHealth::OffHandUntracked) {
        color = hud::kTrackingCautionColor;
    } else if (health != TrackingHudHealth::Ready) {
        color = hud::kTrackingLostColor;
    }
    // A best-effort recorder may fail while canonical capture and gameplay
    // correctly continue. Surface that independent loss on the already
    // reserved tracking-provenance line instead of adding another competing
    // overlay or treating it as a tracking failure.
    if (recordingFailed) color = hud::kTrackingLostColor;

    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "TRACK %s %s H%c L%c R%c%s", sourceLabel,
                  trackingHudHealthName(health),
                  frame.headsetTracked ? '+' : '-',
                  frame.leftControllerTracked ? '+' : '-',
                  frame.rightControllerTracked ? '+' : '-',
                  recordingFailed ? " REC FAILED" : "");
    (void)appendCenteredHudLine(layout, text, fbWidth,
                                fbHeight - hud::kBottomMarginPx - hud::kLineGapPx,
                                color, hud::kTextPx);
}

// A stateful app-side observer decides when recovery occurred; this pure HUD
// helper only renders that already-resolved fact. It never infers health from
// stale frames, so the recorder-owned TrackingFrame remains authoritative.
inline bool appendTrackingRecoveryBanner(HudLayout& layout, bool recovered,
                                         float fbWidth, float fbHeight) {
    return recovered && appendCenteredHudLine(
                            layout, "TRACKING RESTORED - RESUME TRAINING",
                            fbWidth, fbHeight * 0.52f,
                            hud::kTrackingRecoveredColor, hud::kTextPx,
                            HudLinePriority::Notice);
}

// A source handoff is valid canonical capture, but its poses belong to a new
// motion segment. The app has already reset the relevant domain/presentation
// histories; this one-shot cue explains that tactical discontinuity without
// treating it as tracking loss or granting the HUD any authority over input.
inline bool appendTrackingTransitionBanner(HudLayout& layout, bool pending,
                                           float fbWidth, float fbHeight) {
    return pending && appendCenteredHudLine(
                          layout, "SOURCE HANDOFF - MOTION HISTORY RESET",
                          fbWidth, fbHeight * 0.47f,
                          hud::kTrackingCautionColor, hud::kTextPx,
                          HudLinePriority::Notice);
}

// Source changes are recorder truth and can alter how a movement aggregate is
// interpreted. Surface the already-observed count without feeding it back into
// rules: the player/operator can immediately see that this run is mixed-source.
inline void appendTrackingSourceContinuity(HudLayout& layout, uint32_t transitions,
                                           float fbWidth, float fbHeight) {
    if (transitions == 0) return;
    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "SOURCE CHANGES: %u - REVIEW MIXED INPUT", transitions);
    (void)appendCenteredHudLine(layout, text, fbWidth, fbHeight * 0.42f,
                                hud::kTrackingCautionColor, hud::kTextPx);
}

// Adaptive target placement deliberately fades in as recorder-derived reach
// coverage warms up. Show that confidence only while it is incomplete: this
// makes an early-run target placement explainable without letting presentation
// affect analytics, rules, or recorder truth.
inline void appendReachMapCalibration(HudLayout& layout, bool hintValid,
                                      float confidence, float fbWidth, float fbHeight) {
    if (!hintValid) return;
    const float clamped = std::clamp(confidence, 0.0f, 1.0f);
    if (clamped >= 1.0f) return;
    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "REACH MAP: CALIBRATING %u%%",
                  static_cast<unsigned>(clamped * 100.0f + 0.5f));
    (void)appendCenteredHudLine(layout, text, fbWidth, fbHeight * 0.34f,
                                hud::kFocusColor, hud::kTextPx);
}

// Guided body-reach acquisition is tracking-owned protocol state, distinct
// from the analytics reach-map warm-up above. The HUD explains that protocol
// read-only so an operator knows *why* no calibrated amplitude evidence exists
// yet, without presentation gaining any ability to accept/reject a sample.
inline const char* guidedReachCalibrationRejectionLabel(
    GuidedReachCalibrationRejection rejection) noexcept {
    switch (rejection) {
        case GuidedReachCalibrationRejection::None:
            return "RETRY";
        case GuidedReachCalibrationRejection::TrackingUnavailable:
            return "TRACKING LOST - RETRY";
        case GuidedReachCalibrationRejection::InvalidRadius:
            return "INVALID POSE - RETRY";
        case GuidedReachCalibrationRejection::HoldTooShort:
            return "HOLD LONGER - RETRY";
        case GuidedReachCalibrationRejection::HoldTooLong:
            return "RELEASE SOONER - RETRY";
        case GuidedReachCalibrationRejection::Unstable:
            return "HOLD STEADIER - RETRY";
    }
    return "RETRY";
}

inline void appendGuidedReachCalibration(
    HudLayout& layout, const GuidedReachCalibrationState& calibration,
    float fbWidth, float fbHeight) {
    if (calibration.phase == GuidedReachCalibrationPhase::Disabled) return;

    char text[sizeof(HudLine::text)] = {};
    glm::vec4 color = hud::kFocusColor;
    switch (calibration.phase) {
        case GuidedReachCalibrationPhase::Disabled:
            return;
        case GuidedReachCalibrationPhase::Unavailable:
            std::snprintf(text, sizeof(text), "REACH CAL: LIVE XR + B ACTION REQUIRED");
            color = hud::kTrackingCautionColor;
            break;
        case GuidedReachCalibrationPhase::Armed:
            std::snprintf(text, sizeof(text),
                          "REACH CAL: HOLD B AT COMFORTABLE FULL REACH");
            break;
        case GuidedReachCalibrationPhase::Sampling:
            if (!calibration.stableSoFar) {
                std::snprintf(text, sizeof(text),
                              "REACH CAL: TOO MUCH MOTION - RELEASE TO RETRY");
                color = hud::kTrackingCautionColor;
            } else {
                const unsigned progress = static_cast<unsigned>(
                    std::clamp(calibration.minimumHoldProgress, 0.0f, 1.0f) * 100.0f + 0.5f);
                std::snprintf(text, sizeof(text), "REACH CAL: HOLD STEADY %u%%  %.2fm",
                              progress, static_cast<double>(calibration.candidateReferenceM));
                color = hud::kMovementColor;
            }
            break;
        case GuidedReachCalibrationPhase::Rejected:
            std::snprintf(text, sizeof(text), "REACH CAL: %s",
                          guidedReachCalibrationRejectionLabel(calibration.rejection));
            color = hud::kTrackingCautionColor;
            break;
        case GuidedReachCalibrationPhase::Committed:
            std::snprintf(text, sizeof(text), "REACH CAL: SAVED %.2fm - HOLD B TO RETAKE",
                          static_cast<double>(calibration.lastCommittedReferenceM));
            break;
    }

    (void)appendCenteredHudLine(layout, text, fbWidth, fbHeight * 0.26f,
                                color, hud::kTextPx);
}

// Once the reach map has observed a full warm-up window, make its selected
// body-relative cell explicit in text as well as the world-space beacon. This
// is a read-only analytics explanation: it never retargets gameplay, and an
// immediate corrective prompt deliberately takes precedence over this quieter
// next-practice suggestion.
inline const char* reachFocusSectorLabel(uint8_t sector) {
    static constexpr const char* kLabels[] = {
        "FRONT", "FRONT-RIGHT", "RIGHT", "BACK-RIGHT",
        "BACK", "BACK-LEFT", "LEFT", "FRONT-LEFT",
    };
    return sector < 8 ? kLabels[sector] : nullptr;
}

inline const char* reachFocusBandLabel(uint8_t band) {
    static constexpr const char* kLabels[] = {"LOW", "MID", "HIGH", "OVERHEAD"};
    return band < 4 ? kLabels[band] : nullptr;
}

inline void appendReachFocusGuidance(HudLayout& layout, const ReachFocusHint& hint,
                                     MovementPromptId prompt, const TrackingFrame& frame,
                                     float fbWidth, float fbHeight) {
    if (!hint.valid || hint.confidence < 1.0f || prompt != MovementPromptId::None ||
        frame.headsetTracked == 0 || frame.rightControllerTracked == 0) {
        return;
    }
    const char* sector = reachFocusSectorLabel(hint.sector);
    const char* band = reachFocusBandLabel(hint.band);
    if (sector == nullptr || band == nullptr) return;

    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "REACH FOCUS: %s %s", sector, band);
    (void)appendCenteredHudLine(layout, text, fbWidth, fbHeight * 0.34f,
                                hud::kFocusColor, hud::kTextPx);
}

// Mirror of appendReachFocusGuidance for bilateral off-hand workspace deficits:
// when BilateralSpatialSymmetry has sufficient evidence and identifies a weak
// left-hand cell (and no immediate corrective MovementPromptId is active),
// surface a concise read-only coaching cue naming the anatomical sector + band.
inline void appendBilateralSymmetryGuidance(HudLayout& layout,
                                            const BilateralSpatialDeficit& deficit,
                                            MovementPromptId prompt,
                                            const TrackingFrame& frame,
                                            float fbWidth, float fbHeight) {
    if (!deficit.valid || deficit.deficit01 <= 0.0f || prompt != MovementPromptId::None ||
        frame.headsetTracked == 0 || frame.leftControllerTracked == 0 ||
        frame.rightControllerTracked == 0) {
        return;
    }
    const char* sector = reachFocusSectorLabel(deficit.sector);
    const char* band = reachFocusBandLabel(deficit.band);
    if (sector == nullptr || band == nullptr) return;

    char text[sizeof(HudLine::text)] = {};
    std::snprintf(text, sizeof(text), "LEFT SYMMETRY FOCUS: %s %s", sector, band);
    (void)appendCenteredHudLine(layout, text, fbWidth, fbHeight * 0.30f,
                                hud::kMovementColor, hud::kTextPx);
}

// A lost headset pose pauses world-anchored game rules: rewards, target or
// curriculum progression, and head-relative combat decisions must not advance
// from stale/default coordinates. Keep that consequence visible in the HUD so
// a desktop-preview operator understands why an otherwise animated scene has
// briefly stopped progressing. This is presentation only; TrackingFrame stays
// the recorder truth and each rule retains its own validity gate.
inline void appendWorldInteractionPause(HudLayout& layout, const TrackingFrame& frame,
                                        float fbWidth, float fbHeight) {
    if (frame.headsetTracked != 0) return;
    (void)appendCenteredHudLine(layout, "HEAD LOST - WORLD RULES PAUSED", fbWidth,
                                fbHeight * 0.5f, hud::kTrackingLostColor,
                                hud::kComboPx);
}

// A renderer rebuild result is presentation provenance, not simulation truth.
// Show it only on the first submitted frame after recovery: while the target
// is suspended there is deliberately no command recording available to draw a
// HUD, and displaying it after recovery tells the desktop operator exactly
// what changed without implying a tracking or gameplay interruption.
inline bool appendPresentationRecoveryBanner(HudLayout& layout, bool recovered,
                                             float fbWidth, float fbHeight) {
    return recovered && appendCenteredHudLine(
                            layout, "PRESENTATION TARGETS REBUILT", fbWidth,
                            fbHeight * 0.58f, hud::kPresentationRecoveryColor,
                            hud::kComboPx, HudLinePriority::Notice);
}

}  // namespace mdojo
