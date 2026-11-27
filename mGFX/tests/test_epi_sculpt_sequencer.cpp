#include "../3dEpiSculpTMorph/SculpturePresets.h"
#include "../3dEpiSculpTMorph/SculptureSerializer.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <sstream>

using namespace epi_sculpt;

int main() {
    std::cout << "[TestEpiSculptSequencer] Starting sequencer and spline continuity verification...\n";

    // Test 1: Basic keyframe addition and duration
    {
        SculptureSequencer sequencer;
        assert(sequencer.keyframeCount() == 0 && "Initial sequencer must be empty");

        sequencer.addKeyframe(0, 2.0f, KeyframeEasing::CatmullRom);
        sequencer.addKeyframe(1, 3.0f, KeyframeEasing::Smoothstep);
        sequencer.addKeyframe(2, 4.0f, KeyframeEasing::Linear);

        assert(sequencer.keyframeCount() == 3 && "Must have 3 keyframes");
        assert(std::abs(sequencer.totalDuration() - 9.0f) < 1e-4f && "Total duration must equal 9.0 seconds");
        std::cout << "  Keyframes: 3, Total Duration: " << sequencer.totalDuration() << "s\n";
    }

    // Test 2: Time seeking and timeline position
    {
        SculptureSequencer sequencer;
        sequencer.addKeyframe(0, 2.0f); // 0.0 - 2.0
        sequencer.addKeyframe(1, 3.0f); // 2.0 - 5.0
        sequencer.addKeyframe(2, 4.0f); // 5.0 - 9.0
        sequencer.play(true);

        sequencer.seek(1.0f);
        assert(sequencer.currentIndex() == 0 && "1.0s should be in keyframe 0");

        sequencer.seek(3.5f);
        assert(sequencer.currentIndex() == 1 && "3.5s should be in keyframe 1");

        sequencer.seek(7.0f);
        assert(sequencer.currentIndex() == 2 && "7.0s should be in keyframe 2");

        sequencer.seek(10.0f); // Wraps around (10 % 9 = 1.0s)
        assert(sequencer.currentIndex() == 0 && "10.0s in loop mode should wrap to keyframe 0");
        std::cout << "  Timeline seek checks passed.\n";
    }

    // Test 3: C1-continuity verification of Catmull-Rom spline at keyframe boundaries
    {
        SculptureSequencer sequencer;
        sequencer.addKeyframe(0, 4.0f, KeyframeEasing::CatmullRom);
        sequencer.addKeyframe(1, 4.0f, KeyframeEasing::CatmullRom);
        sequencer.addKeyframe(2, 4.0f, KeyframeEasing::CatmullRom);
        sequencer.addKeyframe(3, 4.0f, KeyframeEasing::CatmullRom);
        sequencer.play(true);

        const float boundaryTime = 4.0f; // Boundary between keyframe 0 and keyframe 1
        const float eps = 0.001f;

        // Sample before boundary
        sequencer.seek(boundaryTime - eps);
        sequencer.update(0.0f);
        float pBefore = sequencer.currentParams().pre.scaleReal;

        sequencer.seek(boundaryTime - 2.0f * eps);
        sequencer.update(0.0f);
        float pBefore2 = sequencer.currentParams().pre.scaleReal;
        float derivBefore = (pBefore - pBefore2) / eps;

        // Sample after boundary
        sequencer.seek(boundaryTime + eps);
        sequencer.update(0.0f);
        float pAfter = sequencer.currentParams().pre.scaleReal;

        sequencer.seek(boundaryTime + 2.0f * eps);
        sequencer.update(0.0f);
        float pAfter2 = sequencer.currentParams().pre.scaleReal;
        float derivAfter = (pAfter2 - pAfter) / eps;

        float derivDiff = std::abs(derivBefore - derivAfter);
        std::cout << "  Boundary derivative before: " << derivBefore 
                  << ", after: " << derivAfter 
                  << ", diff: " << derivDiff << "\n";

        assert(derivDiff < 0.05f && "Catmull-Rom spline must maintain continuous first derivative (C1 continuity)");
    }

    // Test 4: .episeq playlist deserialization
    {
        std::string playlist = 
            "# Cinematic Demo Playlist\n"
            "LOOP true\n"
            "PRESET 0 3.0 CatmullRom\n"
            "PRESET 1 4.5 Smoothstep\n"
            "PRESET \"Fourth-Axis Cathedral\" 5.0 Linear\n";

        SculptureSequencer seq;
        bool loaded = SculptureSerializer::deserializeSequence(playlist, seq);
        assert(loaded && "Playlist deserialization must succeed");
        assert(seq.keyframeCount() == 3 && "Must load 3 keyframes");
        assert(std::abs(seq.totalDuration() - 12.5f) < 1e-4f && "Total duration must equal 12.5 seconds");
        std::cout << "  .episeq playlist deserialization passed (3 keyframes, 12.5s total).\n";
    }

    std::cout << "[TestEpiSculptSequencer] All sequencer tests passed successfully!\n";
    return 0;
}
