"""Compile and exercise the current Engine receiver admission with negative controls."""
from pathlib import Path
import argparse
import subprocess
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--output', type=Path, default=ROOT / 'docu/audits/2026-11-02/island-water-goal/receiver-engine-fixture')
    args = parser.parse_args()
    output = args.output.resolve(); output.relative_to(ROOT); output.mkdir(parents=True, exist_ok=True)
    source = (ROOT / 'mGFX/src/Engine.cpp').read_text()
    header = (ROOT / 'mGFX/include/mgfx/WaterReceiverSurface.h').read_text()
    predicate = '#include <mgfx/MeshLightingContract.h>\n' + \
        block(header, '[[nodiscard]] inline bool waterReceiverIorSupported(') + '\n' + \
        block(header, '[[nodiscard]] inline bool waterReceiverHasExtinction(')
    method = block(source, 'bool Engine::setWaterReceiverSurfaces(').replace('Engine::setWaterReceiverSurfaces', 'FakeEngine::setWaterReceiverSurfaces', 1)
    mutations = [('baseline', method, True),
                 ('ior-cutoff', method.replace('!waterReceiverIorSupported(s.ior)', 's.ior <= 1.0f || s.ior > 3.0f', 1), False),
                 ('zero-extinction', method.replace('if (s.nx && !waterReceiverHasExtinction(s)) s = {};', '(void)s;', 1), False),
                 ('descriptor-alignment', method.replace('v.offset%alignment || ix.offset%alignment ||', '', 1), False)]
    for name, body, expected in mutations:
        if name != 'baseline' and body == method:
            raise AssertionError('negative-control boundary changed: ' + name)
        (output / 'water_receiver_engine_admission.inc').write_text(predicate + '\n' + body + '\n')
        binary = output / name
        subprocess.run(['c++', '-std=c++23', '-O0', '-I', str(output), '-I', str(ROOT / 'mGFX/include'),
                        str(ROOT / 'mGFX/tests/test_water_receiver_engine_admission.cpp'), '-o', str(binary)], check=True)
        result = subprocess.run([str(binary)], capture_output=True, text=True)
        if (result.returncode == 0) != expected:
            raise AssertionError(f'{name}: {result.returncode}: {result.stderr}')
        print(name + (': PASS' if expected else ': expected rejection'))
    (output / 'water_receiver_engine_admission.inc').write_text(predicate + '\n' + method + '\n')

if __name__ == '__main__':
    main()
