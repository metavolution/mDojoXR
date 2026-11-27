#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "movement/SessionGrade.h"

// SessionGrade C++/Python parity contract.
//
// tools/report_session.py:session_grade reimplements movement/SessionGrade.h in
// Python for the review layer; the two are kept in lockstep only by a comment
// ("keep the two thresholds in lockstep with SessionGrade.h"). This test turns
// that promise into a guard using the same golden pattern as the visual
// regressions:
//
//   * a fixed table of MovementSummary inputs carries the EXPECTED (stars,
//     focus, assessedPillars) as HARDCODED literals -- asserting gradeSession()
//     reproduces them pins the C++ scorer to those values (not a tautology: the
//     expectations are authored, then checked against the live scorer);
//   * the table is serialised to the committed golden
//     tests/fixtures/session_grade_cases.json (regenerate with --update);
//   * tools/check_session_grade_parity.py reads that SAME golden and asserts the
//     Python session_grade reproduces every row.
//
// A one-sided threshold edit therefore breaks its own side: change a C++
// threshold -> gradeSession no longer matches the hardcoded expectations (this
// test fails); change a Python threshold -> the Python guard fails against the
// unchanged golden. Header-only, deterministic, no Vulkan/OpenXR. Runs with
// WORKING_DIRECTORY = repo root (set by tests/CMakeLists.txt), so the relative
// fixture path resolves.

namespace {

using mdojo::gradeSession;
using mdojo::MovementSummary;
using mdojo::SessionGrade;
using mdojo::sessionFocusLabel;

constexpr const char* kFixturePath = "tests/fixtures/session_grade_cases.json";

// One parity case: the evidence fields gradeSession reads, plus the authored
// expectation. Evidence booleans are authored inputs rather than reconstructed
// from the values: SessionGrade consumes analytics-owner evidence decisions, and
// this parity contract must prove the review layer does the same. Values stay
// clear of quantisation so C++ float and Python double agree.
struct Case {
    const char* name;
    float       reach, reachSeconds;
    bool        reachEvidence;
    float       rightM, leftM;
    bool        symmetryEvidence;
    float       asym, flowSeconds;
    bool        flowEvidence;
    float       smooth;
    uint8_t     expectStars;
    const char* expectFocus;      // must equal sessionFocusLabel(grade.focus)
    uint8_t     expectPillars;
};

const std::vector<Case>& cases() {
    static const std::vector<Case> kCases = {
        // name                            reach reachS rEv   R     L    sEv   asym   flowS fEv   smooth stars focus              pillars
        {"strong-balanced",               0.95f, 20.0f, true, 3.0f, 2.9f, true,  0.02f, 10.0f, true, 0.95f, 5, "balanced",         3},
        {"reach-gap",                     0.40f, 20.0f, true, 3.0f, 2.9f, true,  0.02f, 10.0f, true, 0.90f, 4, "reach coverage",   3},
        {"symmetry-gap",                  0.90f, 20.0f, true, 4.0f, 1.0f, true,  0.60f, 10.0f, true, 0.90f, 4, "hand symmetry",    3},
        {"smoothness-gap",                0.90f, 20.0f, true, 3.0f, 2.9f, true,  0.02f, 10.0f, true, 0.30f, 4, "swing smoothness", 3},
        {"symmetry-off-smoothness-jerky", 0.85f, 20.0f, true, 0.5f, 0.4f, false, 0.00f,  8.0f, true, 0.30f, 3, "swing smoothness", 2},
        {"reach-only",                    0.20f, 20.0f, true, 0.5f, 0.4f, false, 0.00f,  2.0f, false,0.00f, 1, "reach coverage",   1},
        {"clamp-and-cap",                 1.20f, 20.0f, true, 3.0f, 2.9f, true, -0.10f, 10.0f, true, 1.50f, 5, "balanced",         3},
        {"reach-unobserved-symmetry-only",0.10f,  2.0f, false,2.0f, 1.0f, true,  0.50f,  1.0f, false,0.00f, 3, "hand symmetry",    1},
        {"missing-offhand-is-not-symmetry",0.90f,20.0f,true, 3.0f, 0.0f, false, 0.00f, 10.0f, true, 0.90f, 5, "balanced",         2},
        {"all-zero-degenerate",           0.00f,  0.0f, false,0.0f, 0.0f, false, 0.00f,  0.0f, false,0.00f, 0, "balanced",         0},
    };
    return kCases;
}

MovementSummary movementOf(const Case& c) {
    MovementSummary m;
    m.reachEnvelopeCoverage01 = c.reach;
    m.reachTrackedSeconds     = c.reachSeconds;
    m.reachEvidenceSufficient = c.reachEvidence;
    m.rightHandTravelM        = c.rightM;
    m.leftHandTravelM         = c.leftM;
    m.handSymmetryEvidenceSufficient = c.symmetryEvidence;
    m.travelAsymmetryIndex    = c.asym;
    m.flowSampleSeconds       = c.flowSeconds;
    m.flowEvidenceSufficient  = c.flowEvidence;
    m.flowSmoothness01        = c.smooth;
    return m;
}

// Assert the live C++ scorer reproduces every hardcoded expectation.
bool selfCheck() {
    bool ok = true;
    for (const Case& c : cases()) {
        const SessionGrade g = gradeSession(movementOf(c));
        if (g.stars != c.expectStars) {
            std::fprintf(stderr, "FAIL[%s]: C++ stars %u != expected %u\n",
                         c.name, g.stars, c.expectStars);
            ok = false;
        }
        if (std::strcmp(sessionFocusLabel(g.focus), c.expectFocus) != 0) {
            std::fprintf(stderr, "FAIL[%s]: C++ focus '%s' != expected '%s'\n",
                         c.name, sessionFocusLabel(g.focus), c.expectFocus);
            ok = false;
        }
        if (g.assessedPillars != c.expectPillars) {
            std::fprintf(stderr, "FAIL[%s]: C++ pillars %u != expected %u\n",
                         c.name, g.assessedPillars, c.expectPillars);
            ok = false;
        }
    }
    return ok;
}

void f4(std::string& out, float v) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.4f", static_cast<double>(v));
    out += buf;
}

// Deterministic, one-case-per-line JSON. Both languages agree on the values;
// only the C++ side ever writes this file, so byte-stable formatting is enough.
std::string renderGolden() {
    std::string s;
    s += "{\n";
    s += "  \"_generated_by\": \"tests/session_grade_parity_contract.cpp\",\n";
    s += "  \"_note\": \"C++<->Python SessionGrade parity golden; regenerate with --update, never hand-edit\",\n";
    s += "  \"flowVerdictMinSeconds\": ";  f4(s, mdojo::FlowQuality::kMinVerdictSeconds); s += ",\n";
    s += "  \"reachVerdictMinSeconds\": "; f4(s, mdojo::ReachCoverage::kWarmupSeconds);     s += ",\n";
    s += "  \"sessionStrongPillar01\": ";  f4(s, mdojo::kSessionStrongPillar01);          s += ",\n";
    s += "  \"sessionMinTravelM\": ";      f4(s, mdojo::kSessionMinTravelM);              s += ",\n";
    s += "  \"cases\": [\n";
    const auto& cs = cases();
    for (std::size_t i = 0; i < cs.size(); ++i) {
        const Case& c = cs[i];
        s += "    { \"name\": \"";              s += c.name; s += "\"";
        s += ", \"reachEnvelopeCoverage01\": "; f4(s, c.reach);
        s += ", \"reachTrackedSeconds\": ";       f4(s, c.reachSeconds);
        s += ", \"reachEvidenceSufficient\": ";   s += (c.reachEvidence ? "true" : "false");
        s += ", \"rightHandTravelM\": ";          f4(s, c.rightM);
        s += ", \"leftHandTravelM\": ";         f4(s, c.leftM);
        s += ", \"handSymmetryEvidenceSufficient\": ";
        s += c.symmetryEvidence ? "true" : "false";
        s += ", \"travelAsymmetryIndex\": ";    f4(s, c.asym);
        s += ", \"flowSampleSeconds\": ";       f4(s, c.flowSeconds);
        s += ", \"flowEvidenceSufficient\": ";
        s += c.flowEvidence ? "true" : "false";
        s += ", \"flowSmoothness01\": ";        f4(s, c.smooth);
        s += ", \"expectStars\": ";             s += std::to_string(c.expectStars);
        s += ", \"expectFocus\": \"";           s += c.expectFocus; s += "\"";
        s += ", \"expectAssessedPillars\": ";   s += std::to_string(c.expectPillars);
        s += " }";
        s += (i + 1 < cs.size()) ? ",\n" : "\n";
    }
    s += "  ]\n";
    s += "}\n";
    return s;
}

std::string rstrip(const std::string& s) {
    std::size_t end = s.size();
    while (end > 0 && (s[end - 1] == '\n' || s[end - 1] == '\r' ||
                       s[end - 1] == ' '  || s[end - 1] == '\t')) {
        --end;
    }
    return s.substr(0, end);
}

}  // namespace

int main(int argc, char** argv) {
    bool update = false;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--update") == 0) update = true;
    }

    if (!selfCheck()) {
        std::fprintf(stderr, "session grade parity: C++ scorer disagrees with the "
                             "hardcoded expectations -- fix the table or the scorer.\n");
        return 1;
    }

    const std::string golden = renderGolden();

    if (update) {
        std::ofstream out(kFixturePath, std::ios::binary | std::ios::trunc);
        if (!out) {
            std::fprintf(stderr, "FAIL: cannot open %s for writing\n", kFixturePath);
            return 1;
        }
        out << golden;
        std::printf("session grade parity golden updated: %s\n", kFixturePath);
        return 0;
    }

    std::ifstream in(kFixturePath, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "FAIL: golden %s missing -- run this binary with --update "
                             "from the repo root to generate it\n", kFixturePath);
        return 1;
    }
    std::stringstream buf;
    buf << in.rdbuf();
    if (rstrip(buf.str()) != rstrip(golden)) {
        std::fprintf(stderr,
            "FAIL: %s is out of date with movement/SessionGrade.h.\n"
            "Regenerate it (session_grade_parity_contract --update) after a deliberate\n"
            "grade change, then keep tools/report_session.py in lockstep.\n", kFixturePath);
        return 1;
    }

    std::printf("session grade parity (C++ side) ok: %zu cases\n", cases().size());
    return 0;
}
