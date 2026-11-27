#include <cstdio>
#include <cstring>

#include "app/RunObjective.h"

namespace {

bool fail(const char* message) {
    std::fprintf(stderr, "FAIL: %s\n", message);
    return false;
}

bool expectLine(int sessionSeconds, mdojo::RunObjective objective,
                uint32_t progress, double simulationTimeSeconds,
                const char* expected) {
    char actual[64] = {};
    if (!mdojo::formatRunSessionProgress(sessionSeconds, objective, progress,
                                         simulationTimeSeconds, actual, sizeof(actual))) {
        return fail("session-progress formatter unexpectedly failed");
    }
    if (std::strcmp(actual, expected) != 0) {
        std::fprintf(stderr, "FAIL: expected '%s', got '%s'\n", expected, actual);
        return false;
    }
    return true;
}

bool checkNoPolicyIsAnEmptyLine() {
    const mdojo::RunObjective none;
    if (!expectLine(0, none, 0, 0.0, "")) return false;

    // Persisted/constructed bad enum values are inactive instead of becoming
    // a fictional SCORE objective.
    const auto malformed = mdojo::RunObjective{
        .kind = static_cast<mdojo::RunObjectiveKind>(99), .goal = 8};
    return !malformed.active() || fail("unknown objective kind must be inactive");
}

bool checkSourceTimeAndObjectiveFormatting() {
    const mdojo::RunObjective score{.kind = mdojo::RunObjectiveKind::Score, .goal = 12};
    if (!expectLine(60, {}, 0, 14.8, "SESSION 00:46 LEFT")) return false;
    if (!expectLine(60, score, 5, 14.8, "SESSION 00:46 | SCORE 5/12")) return false;

    const mdojo::RunObjective wellness{
        .kind = mdojo::RunObjectiveKind::WellnessCycles, .goal = 3};
    if (!expectLine(0, wellness, 2, 0.0, "FLOW 2/3")) return false;
    return expectLine(60, wellness, 3, 61.0, "SESSION 00:00 | FLOW 3/3");
}

bool checkProgressSelectionAndBoundedFailure() {
    const mdojo::RunObjective score{.kind = mdojo::RunObjectiveKind::Score, .goal = 1};
    const mdojo::RunObjective wellness{
        .kind = mdojo::RunObjectiveKind::WellnessCycles, .goal = 1};
    if (mdojo::runObjectiveProgress(score, 7, 2) != 7 ||
        mdojo::runObjectiveProgress(wellness, 7, 2) != 2) {
        return fail("objective selected the wrong derived gameplay value");
    }

    char tiny[1] = {'x'};
    if (mdojo::formatRunSessionProgress(1, score, 1, 0.0, tiny, sizeof(tiny))) {
        return fail("truncated session-progress line reported success");
    }
    if (tiny[0] != '\0') return fail("formatter must leave even tiny storage terminated");
    return !mdojo::formatRunSessionProgress(1, score, 1, 0.0, nullptr, 0) ||
           fail("invalid output buffer reported success");
}

}  // namespace

int main() {
    if (!checkNoPolicyIsAnEmptyLine()) return 1;
    if (!checkSourceTimeAndObjectiveFormatting()) return 1;
    if (!checkProgressSelectionAndBoundedFailure()) return 1;
    std::printf("run objective contract ok\n");
    return 0;
}
