#include "../3dEpiSculpTMorph/SculptureOscDecoder.h"
#include "../3dEpiSculpTMorph/SculptureRemoteServer.h"
#include "../3dEpiSculpTMorph/SculptureEventBus.h"

#include <cassert>
#include <cmath>
#include <iostream>
#include <vector>
#include <cstring>

using namespace epi_sculpt;

namespace {

// Helper to build a standard 4-byte padded OSC binary buffer
std::vector<uint8_t> buildOscPacket(const std::string& address, const std::string& typeTag, const std::vector<uint8_t>& payload) {
    std::vector<uint8_t> packet;

    // 1. Append address with null termination and 4-byte padding
    for (char c : address) packet.push_back(static_cast<uint8_t>(c));
    packet.push_back(0);
    while (packet.size() % 4 != 0) packet.push_back(0);

    // 2. Append typetag string with null termination and 4-byte padding
    if (!typeTag.empty()) {
        for (char c : typeTag) packet.push_back(static_cast<uint8_t>(c));
        packet.push_back(0);
        while (packet.size() % 4 != 0) packet.push_back(0);
    }

    // 3. Append payload
    packet.insert(packet.end(), payload.begin(), payload.end());
    return packet;
}

void appendBigEndianInt(std::vector<uint8_t>& buf, int32_t val) {
    uint32_t u = 0;
    std::memcpy(&u, &val, 4);
    buf.push_back(static_cast<uint8_t>((u >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(u & 0xFF));
}

void appendBigEndianFloat(std::vector<uint8_t>& buf, float val) {
    uint32_t u = 0;
    std::memcpy(&u, &val, 4);
    buf.push_back(static_cast<uint8_t>((u >> 24) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 16) & 0xFF));
    buf.push_back(static_cast<uint8_t>((u >> 8) & 0xFF));
    buf.push_back(static_cast<uint8_t>(u & 0xFF));
}

} // namespace

int main() {
    std::cout << "[TestEpiSculptOsc] Starting zero-dependency OSC decoder & remote protocol checks...\n";

    // Test 1: OSC Binary Decoder (int, float, string arguments)
    {
        std::vector<uint8_t> payload;
        appendBigEndianInt(payload, 42);
        appendBigEndianFloat(payload, 3.14159f);

        auto packet = buildOscPacket("/epi/test/cmd", ",if", payload);

        OscMessage msg;
        bool ok = SculptureOscDecoder::parseMessage(packet, msg);
        assert(ok);
        assert(msg.address == "/epi/test/cmd");
        assert(msg.args.size() == 2);
        assert(msg.getInt(0) == 42);
        assert(std::abs(msg.getFloat(1) - 3.14159f) < 1e-4f);
        std::cout << "  OSC Binary Decoder successfully parsed /epi/test/cmd (int, float).\n";
    }

    // Test 2: Event Bus Dispatch via SculptureRemoteServer
    {
        SculptureEventBus eventBus;
        std::size_t receivedPreset = 999;
        std::uint32_t receivedLearnMask = 0;
        float receivedMutationStrength = 0.0f;
        bool receivedCameraCycle = false;
        bool receivedCapture = false;
        bool receivedSonifyCycle = false;
        float receivedSonifyVolume = 0.0f;
        bool receivedStrategyCycle = false;
        bool receivedScaleCycle = false;

        eventBus.subscribe([&](const SculptureEvent& event) {
            std::visit([&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, EventPresetSelect>) {
                    receivedPreset = ev.index;
                } else if constexpr (std::is_same_v<T, EventLearnStage>) {
                    receivedLearnMask = ev.maskBit;
                } else if constexpr (std::is_same_v<T, EventMutation>) {
                    if (ev.action == EventMutation::Action::StepMutation) {
                        receivedMutationStrength = ev.strength;
                    }
                } else if constexpr (std::is_same_v<T, EventCameraModeCycle>) {
                    receivedCameraCycle = true;
                } else if constexpr (std::is_same_v<T, EventCapture>) {
                    receivedCapture = true;
                } else if constexpr (std::is_same_v<T, EventSonificationModeCycle>) {
                    receivedSonifyCycle = true;
                } else if constexpr (std::is_same_v<T, EventSonificationVolume>) {
                    receivedSonifyVolume = ev.targetVolume;
                } else if constexpr (std::is_same_v<T, EventRenderStrategyCycle>) {
                    receivedStrategyCycle = true;
                } else if constexpr (std::is_same_v<T, EventResolutionScaleCycle>) {
                    receivedScaleCycle = true;
                }
            }, event);
        });

        SculptureRemoteServer server(eventBus, 19001);

        // Send /epi/preset/select 3
        {
            std::vector<uint8_t> payload;
            appendBigEndianInt(payload, 3);
            auto p = buildOscPacket("/epi/preset/select", ",i", payload);
            server.processDatagram(p);
            assert(receivedPreset == 3);
        }

        // Send /epi/learn/stage 0x3E
        {
            std::vector<uint8_t> payload;
            appendBigEndianInt(payload, 0x3E);
            auto p = buildOscPacket("/epi/learn/stage", ",i", payload);
            server.processDatagram(p);
            assert(receivedLearnMask == 0x3E);
        }

        // Send /epi/mutate/step 0.45f
        {
            std::vector<uint8_t> payload;
            appendBigEndianFloat(payload, 0.45f);
            auto p = buildOscPacket("/epi/mutate/step", ",f", payload);
            server.processDatagram(p);
            assert(std::abs(receivedMutationStrength - 0.45f) < 1e-4f);
        }

        // Send /epi/camera/cycle
        {
            auto p = buildOscPacket("/epi/camera/cycle", "", {});
            server.processDatagram(p);
            assert(receivedCameraCycle);
        }

        // Send /epi/capture
        {
            auto p = buildOscPacket("/epi/capture", "", {});
            server.processDatagram(p);
            assert(receivedCapture);
        }

        // Send /epi/sonify/mode
        {
            auto p = buildOscPacket("/epi/sonify/mode", "", {});
            server.processDatagram(p);
            assert(receivedSonifyCycle);
        }

        // Send /epi/sonify/volume 0.75f
        {
            std::vector<uint8_t> payload;
            appendBigEndianFloat(payload, 0.75f);
            auto p = buildOscPacket("/epi/sonify/volume", ",f", payload);
            server.processDatagram(p);
            assert(std::abs(receivedSonifyVolume - 0.75f) < 1e-4f);
        }

        // Send /epi/strategy/cycle
        {
            auto p = buildOscPacket("/epi/strategy/cycle", "", {});
            server.processDatagram(p);
            assert(receivedStrategyCycle);
        }

        // Send /epi/scale/cycle
        {
            auto p = buildOscPacket("/epi/scale/cycle", "", {});
            server.processDatagram(p);
            assert(receivedScaleCycle);
        }

        assert(server.packetCount() == 9);
        std::cout << "  SculptureRemoteServer event bus dispatch verified across 9 OSC endpoints.\n";
    }

    // Test 3: Network Socket Lifecycle
    {
        SculptureEventBus eventBus;
        SculptureRemoteServer server(eventBus, 19002);
        bool started = server.start();
        assert(started);
        assert(server.isRunning());
        assert(server.port() == 19002);

        server.stop();
        assert(!server.isRunning());
        std::cout << "  SculptureRemoteServer UDP socket lifecycle validated.\n";
    }

    // Test 4: SculptureOscEncoder Binary Roundtrip
    {
        std::vector<OscArg> args;
        args.emplace_back(1337);
        args.emplace_back(2.71828f);
        args.emplace_back(std::string("CalabiYau"));

        const auto encoded = SculptureOscEncoder::encodeMessage("/epi/codec/test", args);
        assert(!encoded.empty());
        assert(encoded.size() % 4 == 0); // Strict 4-byte boundary

        OscMessage decoded;
        bool ok = SculptureOscDecoder::parseMessage(encoded, decoded);
        assert(ok);
        assert(decoded.address == "/epi/codec/test");
        assert(decoded.args.size() == 3);
        assert(decoded.getInt(0) == 1337);
        assert(std::abs(decoded.getFloat(1) - 2.71828f) < 1e-4f);
        assert(decoded.getString(2) == "CalabiYau");
        std::cout << "  SculptureOscEncoder binary serialization & roundtrip verified.\n";
    }

    // Test 5: New Timeline, Sequence & Palette OSC Endpoints
    {
        SculptureEventBus eventBus;
        bool receivedTimelinePlay = false;
        std::string receivedSeqSession = "";
        std::uint8_t receivedPaletteMode = 99;

        eventBus.subscribe([&](const SculptureEvent& event) {
            std::visit([&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, EventTimelineControl>) {
                    if (ev.action == EventTimelineControl::Action::Play) {
                        receivedTimelinePlay = true;
                    }
                } else if constexpr (std::is_same_v<T, EventSequenceRecorderControl>) {
                    if (ev.action == EventSequenceRecorderControl::Action::Start) {
                        receivedSeqSession = ev.sessionName;
                    }
                } else if constexpr (std::is_same_v<T, EventPaletteAgentControl>) {
                    if (ev.action == EventPaletteAgentControl::Action::SetMode) {
                        receivedPaletteMode = ev.mode;
                    }
                }
            }, event);
        });

        SculptureRemoteServer server(eventBus, 19003);

        // 1. /epi/timeline/play
        server.processDatagram(SculptureOscEncoder::encodeMessage("/epi/timeline/play", {}));
        assert(receivedTimelinePlay);

        // 2. /epi/sequence/start "take_01"
        server.processDatagram(SculptureOscEncoder::encodeString("/epi/sequence/start", "take_01"));
        assert(receivedSeqSession == "take_01");

        // 3. /epi/palette/mode 2
        server.processDatagram(SculptureOscEncoder::encodeInt("/epi/palette/mode", 2));
        assert(receivedPaletteMode == 2);

        std::cout << "  SculptureRemoteServer timeline, sequence, and palette event dispatch verified.\n";
    }

    // Test 6: Bidirectional Telemetry Endpoint Configuration
    {
        SculptureEventBus eventBus;
        SculptureRemoteServer server(eventBus, 19004);
        server.setTargetEndpoint("127.0.0.1", 19005);
        assert(server.targetHost() == "127.0.0.1");
        assert(server.targetPort() == 19005);

        // Calling broadcastTelemetry should be safe even before socket starts
        server.broadcastTelemetry(60.0f, 0.42f, 10.5f, 0.5f, 124.0f, true, "Cue 2");
        std::cout << "  SculptureRemoteServer target endpoint & telemetry broadcast validated.\n";
    }

    // Test 7: 2D Morph Space OSC Endpoints Dispatch
    {
        SculptureEventBus eventBus;
        bool receivedToggle = false;
        float receivedX = -1.0f;
        float receivedY = -1.0f;
        std::uint8_t receivedMode = 99;
        float receivedSpeed = -1.0f;
        float receivedPower = -1.0f;
        std::string receivedBankName = "";
        bool receivedBankCycle = false;
        bool receivedSync = false;
        std::string receivedBindCategory = "";

        eventBus.subscribe([&](const SculptureEvent& event) {
            std::visit([&](const auto& ev) {
                using T = std::decay_t<decltype(ev)>;
                if constexpr (std::is_same_v<T, EventMorphSpaceControl>) {
                    switch (ev.action) {
                    case EventMorphSpaceControl::Action::ToggleActive:
                        receivedToggle = true;
                        break;
                    case EventMorphSpaceControl::Action::SetCursor:
                        receivedX = ev.cursorX;
                        receivedY = ev.cursorY;
                        break;
                    case EventMorphSpaceControl::Action::SetMotionMode:
                        receivedMode = ev.mode;
                        break;
                    case EventMorphSpaceControl::Action::SetMotionSpeed:
                        receivedSpeed = ev.speed;
                        break;
                    case EventMorphSpaceControl::Action::SetShepardPower:
                        receivedPower = ev.shepardPower;
                        break;
                    case EventMorphSpaceControl::Action::LoadBank:
                        receivedBankName = ev.bankName;
                        break;
                    case EventMorphSpaceControl::Action::CycleBank:
                        receivedBankCycle = true;
                        break;
                    case EventMorphSpaceControl::Action::SyncCategory:
                        receivedSync = true;
                        break;
                    case EventMorphSpaceControl::Action::BindCategory:
                        receivedBindCategory = ev.category;
                        break;
                    default:
                        break;
                    }
                }
            }, event);
        });

        SculptureRemoteServer server(eventBus, 19006);

        // 1. /epi/morphspace/toggle
        server.processDatagram(SculptureOscEncoder::encodeMessage("/epi/morphspace/toggle", {}));
        assert(receivedToggle);

        // 2. /epi/morphspace/cursor 0.35f 0.72f
        {
            std::vector<OscArg> args;
            args.push_back(0.35f);
            args.push_back(0.72f);
            server.processDatagram(SculptureOscEncoder::encodeMessage("/epi/morphspace/cursor", args));
            assert(std::abs(receivedX - 0.35f) < 1e-4f);
            assert(std::abs(receivedY - 0.72f) < 1e-4f);
        }

        // 3. /epi/morphspace/motion 3 (Orbital)
        server.processDatagram(SculptureOscEncoder::encodeInt("/epi/morphspace/motion", 3));
        assert(receivedMode == 3);

        // 4. /epi/morphspace/speed 1.8f
        server.processDatagram(SculptureOscEncoder::encodeFloat("/epi/morphspace/speed", 1.8f));
        assert(std::abs(receivedSpeed - 1.8f) < 1e-4f);

        // 5. /epi/morphspace/power 2.5f
        server.processDatagram(SculptureOscEncoder::encodeFloat("/epi/morphspace/power", 2.5f));
        assert(std::abs(receivedPower - 2.5f) < 1e-4f);

        // 6. /epi/morphspace/bank "cosmological"
        server.processDatagram(SculptureOscEncoder::encodeString("/epi/morphspace/bank", "cosmological"));
        assert(receivedBankName == "cosmological");

        // 7. /epi/morphspace/bank/cycle
        server.processDatagram(SculptureOscEncoder::encodeMessage("/epi/morphspace/bank/cycle", {}));
        assert(receivedBankCycle);

        // 8. /epi/morphspace/sync
        server.processDatagram(SculptureOscEncoder::encodeMessage("/epi/morphspace/sync", {}));
        assert(receivedSync);

        // 9. /epi/morphspace/bind "dimensional"
        server.processDatagram(SculptureOscEncoder::encodeString("/epi/morphspace/bind", "dimensional"));
        assert(receivedBindCategory == "dimensional");

        // 10. broadcastTelemetry with morph space parameters
        server.broadcastTelemetry(60.0f, 0.5f, 12.0f, 0.25f, 128.0f, false, "Test", true, 0.35f, 0.72f, "Dimensional Quad");

        std::cout << "  SculptureRemoteServer 2D morph space OSC endpoints dispatch verified.\n";
    }

    std::cout << "[TestEpiSculptOsc] All tests passed successfully!\n";
    return 0;
}
