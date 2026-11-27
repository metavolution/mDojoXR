#include <cassert>

#include "app/QuestHapticFeedback.h"

int main() {
    using namespace mdojo;

    const auto target = questHapticPulseForCue(CueId::PracticeTargetHit);
    assert(target.has_value());
    assert(target->hand == QuestHapticHand::Right);
    assert(target->amplitude > 0.0f);
    assert(target->durationSeconds > 0.0f);

    const auto block = questHapticPulseForCue(CueId::OffHandBlock);
    assert(block.has_value());
    assert(block->hand == QuestHapticHand::Left);

    const auto damage = questHapticPulseForCue(CueId::PlayerHit);
    assert(damage.has_value());
    assert(damage->hand == QuestHapticHand::Both);

    // Telegraphs stay visual/audio-only so haptics do not become continuous
    // warning noise or a second gameplay channel.
    assert(!questHapticPulseForCue(CueId::MarksmanCharge).has_value());
    assert(!questHapticPulseForCue(CueId::MovementPrompt).has_value());

    return 0;
}
