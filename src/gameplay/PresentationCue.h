#pragma once

// PresentationCue — a tiny, backend-free fact emitted by gameplay.
//
// A mode or CombatArena reports that something worth announcing happened at a
// world position. Audio, haptics, and visual effects may consume that fact,
// but none can change the rule outcome that produced it. Keeping this type in
// the common gameplay layer prevents non-combat modes from depending on the
// combat implementation merely to use the shared presentation boundary.

#include <glm/glm.hpp>

namespace mdojo {

enum class CueId {
    MarksmanCharge,  // §2.2 ranged telegraph — the "charge whine" before a shot
    BuzzsawRev,      // §3.2 melee telegraph — the readable "revving" warning
    BuzzsawLunge,    // the commit: the drone whooshes toward the player
    BoltFire,        // a marksman bolt leaves the barrel
    BoltDeflect,     // the saber turned a bolt
    DroneDestroyed,  // a drone died (deflect-kill or contact-kill)
    PlayerHit,       // a bolt or lunge reached the player
    OffHandBlock,    // a raised off-hand guard stopped a bolt (no damage, no kill)
    PracticeTargetHit, // a free-play saber cut scored its deterministic practice target
    PracticeRoundComplete, // bounded target-drill cadence reached its next five-hit milestone
    BasicDrillComplete, // Reach -> Defense -> Mixed training cycle completed
    BasicPlayerDefeated, // Basic hull reached zero and entered its bounded recovery gap
    BasicPlayerRecovered, // Basic recovery completed and the player returned at full hull
    WellnessStationReached, // a guided wellness reach station was completed
    // Emitted only when wellness begins a deliberate paced pause, not as a
    // background metronome. Audio and future haptics may consume it directly.
    WellnessBreathInhale,
    WellnessBreathExhale,
    WellnessHoldComplete,   // a guided wellness stillness hold was completed
    // App-owned presentation acknowledgement for a newly active derived
    // movement prompt. It never changes the analytics/rules decision and is
    // intentionally not persisted as recorder or gameplay truth.
    MovementPrompt,
    // App-owned acknowledgement that the reach map is sufficiently calibrated
    // to suggest one concrete next direction. Its position matches the visual
    // reach-focus beacon; it remains transient presentation, never a rule or
    // recorded event.
    ReachFocus,
    // App-owned acknowledgements of the explicit live-XR body reach
    // calibration protocol. Tracking remains the only calibration authority;
    // these cues merely make its read-only state transitions audible.
    ReachCalibrationSampling,
    ReachCalibrationCommitted,
    ReachCalibrationRejected,
    // Experimental exact-solid physical interception without model severance.
    // An admitted core/assisted stop is not a clean cut or a drone destruction.
    MeleeStopUngraded,
    // Deliberate research-arcade *modeled* cut. Separate from ordinary kills
    // so sound/haptics cannot imply measured physical severance.
    ModeledArcadeCut,
    // App-owned stable tracking-return acknowledgement, not a health recovery,
    // measured motion/contact, score event, or persisted gameplay fact.
    TrackingResumed,
};

struct PresentationCue {
    CueId     id;
    glm::vec3 position{0.0f};  // world position of the event, for spatialization
    // Completed BoltDeflect facts. Other cues leave these at zero/false.
    // Virtual impulse is N*s; it is not a measured force or operator effort.
    float impactImpulseNs = 0.0f;
    float kineticEnergyJ = 0.0f;
    bool impactMotionAvailable = false;
    bool assistedContact = false;
    bool impactEnergyValid = false; // zero energy is valid; an absent payload is not
};

}  // namespace mdojo
