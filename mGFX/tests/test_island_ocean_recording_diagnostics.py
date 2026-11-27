"""Exercise Island01's actual capture-only recording diagnostic JSON assembly.

Native drawing and frame outcomes are controlled inputs. This validates the
serialization boundary, not GPU execution or visible presentation.
"""
from pathlib import Path
import argparse
import os
import shlex
import subprocess

from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
HOST = ROOT / '3dEpiSculpTMorph/island01/island01_demo.cpp'


def extract():
    source = HOST.read_text()
    diagnostic = block(source, 'struct WaterRecordingDiagnostics {') + ';\n'
    start = '            const auto readyJson=[](const std::optional<bool>& value) {'
    end = '            snapshot["receiverSunLighting"]='
    if source.count(start) != 1 or source.count(end) != 1:
        raise AssertionError('capture diagnostics serialization boundary changed')
    assembly = source[source.index(start):source.index(end)]
    return diagnostic, assembly


PREAMBLE = r'''
#include <nlohmann/json.hpp>
#include <algorithm>
#include <array>
#include <cstdint>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
'''

TEST = r'''
struct Provenance {std::string bodyId;};
struct Publication {Provenance provenance;};
nlohmann::json provenanceJson(const Provenance& value) {return {{"bodyId",value.bodyId}};}
void require(bool value,const char* text) {if(!value)throw std::runtime_error(text);}
nlohmann::json observe(const WaterRecordingDiagnostics& waterRecording,
    const std::string& seamDiagnostic,bool pairDrawn,bool fullOceanDrawn,bool presented,
    const std::optional<Publication>& proposedOcean,const std::optional<Publication>& proposedCoast) {
    nlohmann::json snapshot;
#include "ocean_diag_json.inc"
    return snapshot.at("activeOceanRecording");
}
int main() try {
    WaterRecordingDiagnostics d; d.enabled=true;
    const std::optional<Publication> ocean=Publication{{"ocean"}},coast=Publication{{"coast"}};
    auto initial=observe(d,"",false,false,false,ocean,coast);
    require(!initial["pair"]["attempted"].get<bool>() && initial["pair"]["oceanSource"].is_null() &&
        initial["pair"]["oceanChannelReadyBefore"].is_null() && initial["pair"]["oceanDrawError"].is_null() &&
        initial["seamAdmissionDiagnostic"].is_null(),"unattempted data is not null/false");
    d.pairAttempted=true; d.pairOceanReadyBefore=false; d.pairCoastReadyBefore=true;
    d.pairOceanReadyAfter=false;d.pairCoastReadyAfter=false;
    d.pairOceanMatchesCurrent=false;d.pairCoastMatchesCurrent=true;
    d.pairCoastError.assign("coast residual external spectrum acquire");
    d.fallbackConsidered=true;d.fallbackRejectedOlder=true;d.transactionAttempted=true;
    auto failed=observe(d,"lease held",false,false,false,ocean,coast);
    require(failed["pair"]["attempted"] && !failed["pair"]["drawSucceeded"] &&
        failed["pair"]["oceanSource"]["bodyId"]=="ocean" && failed["pair"]["coastSource"]["bodyId"]=="coast" &&
        failed["pair"]["oceanChannelReadyBefore"]==false && failed["pair"]["coastChannelReadyBefore"]==true &&
        failed["pair"]["oceanSourceMatchesCurrentPublication"]==false &&
        failed["pair"]["coastSourceMatchesCurrentPublication"]==true &&
        failed["pair"]["coastDrawError"]=="coast residual external spectrum acquire" &&
        failed["pair"]["oceanDrawError"].is_null() && failed["fullOceanFallback"]["rejectedAsOlderThanSelectedPair"] &&
        !failed["fullOceanFallback"]["attempted"] && !failed["activeTransaction"]["recordingAdmitted"],
        "failed recording lost or fabricated facts");
    d.pairDrawSucceeded=true;d.horizonAttempted=true;d.horizonDrawSucceeded=true;d.transactionAdmitted=true;
    auto unselected=observe(d,"",false,false,true,ocean,coast);
    require(unselected["pair"]["drawSucceeded"] && !unselected["pair"]["selectedForSubmittedFrame"] &&
        !unselected["pair"]["presentationConfirmed"] && unselected["activeTransaction"]["recordingAdmitted"],
        "recorded draw was confused with selected/presented outcome");
    auto selected=observe(d,"",true,false,false,ocean,coast);
    require(selected["pair"]["selectedForSubmittedFrame"] && !selected["pair"]["presentationConfirmed"],
        "submitted selection was confused with presentation confirmation");
    d.fallbackAttempted=true;d.fallbackDrawSucceeded=true;d.fallbackOceanReadyBefore=true;
    d.fallbackOceanReadyAfter=false;d.fallbackOceanError.assign(std::string(300,'x'));
    auto fallback=observe(d,"",false,true,true,ocean,coast);
    require(fallback["fullOceanFallback"]["selectedForSubmittedFrame"] &&
        fallback["fullOceanFallback"]["presentationConfirmed"] &&
        fallback["fullOceanFallback"]["oceanDrawErrorTruncated"] &&
        fallback["fullOceanFallback"]["oceanDrawError"].get<std::string>().size()==255,
        "fallback outcome or bounded error was not preserved");
    std::cout << "PASS capture diagnostic null, failure, selection, presentation and bounded error contracts\n";
    return 0;
} catch(const std::exception& error) {std::cerr << error.what() << '\n';return 1;}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path,
                        default=ROOT / '.work/island-ocean-recording-diagnostics')
    args = parser.parse_args()
    scratch = args.output.resolve()
    scratch.relative_to(ROOT)
    scratch.mkdir(parents=True, exist_ok=True)
    diagnostic, assembly = extract()
    (scratch / 'ocean_diag_json.inc').write_text(assembly)
    source = scratch / 'ocean_diag_test.cpp'
    source.write_text(PREAMBLE + diagnostic + TEST)
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    binary = scratch / 'ocean_diag_test'
    subprocess.run(compiler + ['-std=c++20', '-O0', '-DNDEBUG', '-Wall', '-Wextra', '-Werror',
                   '-I' + str(scratch), str(source), '-o', str(binary)], cwd=ROOT, check=True, timeout=60)
    subprocess.run([str(binary)], cwd=ROOT, check=True, timeout=10)


if __name__ == '__main__':
    main()
