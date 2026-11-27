#include "../../3dEpiSculpTMorph/SculptureCaptureAdmission.h"
#include <cassert>
#include <stdexcept>
#include <vector>

using namespace epi_sculpt;
using namespace mgfx::vk;

int main() {
    SculptureCaptureAdmission intent;
    std::vector<SculptureCaptureAdmission::Request> attempts;
    CaptureAdmission result = CaptureAdmission::Accepted;
    const auto submit = [&](auto request) { attempts.push_back(request); return result; };
    assert(!intent.admit(submit));
    intent.onEvent(EventCapture{});
    intent.onEvent(EventSnapshotControl{});
    assert(attempts.empty()); // Both event paths record intent only.
    result = CaptureAdmission::Busy;
    assert(intent.admit(submit) == result && intent.snapshotPending());
    result = CaptureAdmission::Accepted;
    assert(intent.admit(submit) == result && !intent.snapshotPending());
    assert(!intent.admit(submit));
    assert(attempts.size() == 2);

    intent.onEvent(EventSequenceRecorderControl{EventSequenceRecorderControl::Action::Start});
    for (unsigned i = 0; i != 3; ++i) {
        assert(intent.admit(submit) == CaptureAdmission::Accepted);
        assert(attempts.back().kind == SculptureCaptureAdmission::Kind::Sequence);
        assert(attempts.back().sequenceIndex == i);
    }
    intent.onEvent(EventSequenceRecorderControl{EventSequenceRecorderControl::Action::Start});
    assert(intent.nextSequenceIndex() == 3); // Repeated Start is idempotent.
    result = CaptureAdmission::Busy;
    intent.admit(submit);
    assert(intent.nextSequenceIndex() == 3);
    intent.onEvent(EventCapture{});
    result = CaptureAdmission::Accepted;
    intent.admit(submit);
    assert(attempts.back().kind == SculptureCaptureAdmission::Kind::Snapshot);
    assert(intent.nextSequenceIndex() == 3);
    intent.admit(submit);
    assert(attempts.back().sequenceIndex == 3);
    intent.onEvent(EventSequenceRecorderControl{EventSequenceRecorderControl::Action::Stop});
    assert(!intent.admit(submit));
    intent.onEvent(EventToggleState{EventToggleState::Target::RecordSequence});
    assert(intent.recording() && intent.nextSequenceIndex() == 0);
    intent.onEvent(EventSequenceRecorderControl{EventSequenceRecorderControl::Action::Toggle});
    assert(!intent.recording());

    for (auto failure : {CaptureAdmission::Closed, CaptureAdmission::Invalid}) {
        intent.onEvent(EventCapture{});
        intent.onEvent(EventSequenceRecorderControl{});
        result = failure;
        assert(intent.admit(submit) == failure);
        assert(!intent.snapshotPending() && !intent.recording());
        assert(!intent.admit(submit));
    }
    intent.onEvent(EventCapture{});
    try {
        intent.admit([](auto) -> CaptureAdmission { throw std::runtime_error("metadata"); });
        assert(false);
    } catch (const std::runtime_error&) {}
    assert(intent.snapshotPending());

    // Use the real lifecycle with the app's production completion adapter.
    CaptureLifecycle lifecycle(1);
    CaptureLifecycle* activeLifecycle = &lifecycle;
    unsigned saved = 0;
    const auto admit = [&](auto) {
        return activeLifecycle->request(SculptureCaptureAdmission::completedOnly(
            [&](const CaptureResult&) { ++saved; }));
    };
    assert(intent.admit(admit) == CaptureAdmission::Accepted);
    intent.onEvent(EventCapture{});
    assert(intent.admit(admit) == CaptureAdmission::Busy);
    lifecycle.stop(CaptureStatus::Cancelled);
    assert(saved == 0);
    assert(intent.admit(admit) == CaptureAdmission::Closed);
    assert(!intent.snapshotPending());
    CaptureLifecycle freshLifecycle(1);
    activeLifecycle = &freshLifecycle;
    intent.onEvent(EventCapture{});
    assert(intent.admit(admit) == CaptureAdmission::Accepted);
    assert(freshLifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM}));
    freshLifecycle.markSubmitted(0);
    std::uint8_t pixels[4]{};
    freshLifecycle.complete(0, pixels);
    freshLifecycle.complete(0, pixels);
    assert(saved == 1);
    intent.onEvent(EventCapture{});
    intent.admit(admit);
    assert(freshLifecycle.beginRecording(0, {1, 1, VK_FORMAT_R8G8B8A8_UNORM}));
    freshLifecycle.markSubmitted(0);
    freshLifecycle.complete(0, nullptr);
    assert(saved == 1);
}
