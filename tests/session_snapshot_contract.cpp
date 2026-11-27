#include <cmath>
#include <cstdio>

#include "session/SessionSnapshot.h"
#include "gameplay/SimpleDojoMode.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool checkSnapshotStampsAppProvenance() {
    mdojo::SimpleDojoMode game;
    const mdojo::SessionSnapshot snapshot =
        mdojo::captureSessionSnapshot(game, 37, 12.5);
    if (snapshot.combat.frames != 37 || snapshot.movement.frames != 37 ||
        std::fabs(snapshot.combat.durationSeconds - 12.5) > 1.0e-9 ||
        std::fabs(snapshot.movement.durationSeconds - 12.5) > 1.0e-9) {
        return fail("snapshot did not stamp both downstream summaries consistently");
    }
    return true;
}

}  // namespace

int main() {
    if (!checkSnapshotStampsAppProvenance()) return 1;
    std::printf("session snapshot contract ok\n");
    return 0;
}
