"""Run actual island packing against its pre-optimization implementation on the host."""
from pathlib import Path
import argparse
import os
import re
import shlex

from test_island_water_switch_admission import block, run

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / '3dEpiSculpTMorph/island01/IslandSceneStage.cpp'
REFERENCE = ROOT / 'mGFX/tests/fixtures/scene-packing'


def verify_wiring(select):
    # The controlled C++ fixture invokes its five groups itself. These exact,
    # unique source seams ensure production uses the same partition, records
    # and destination ordering; this is not execution of the whole select().
    compact = re.sub(r'\s+', '', select)
    required = (
        ('partition', '(visible?mainVisible:shadowOnly).push_back(s);'),
        ('atlas union', 'if(islandCasterMayIntersect(casterEnvelope,vec3(p.x,p.y,p.z),radius)||islandAtlasCasterMayIntersect(atlasCasters,vec3(p.x,p.y,p.z),radius))cascadeOnly.push_back({&p,false,radius});'),
        ('record base', 'std::uint64_tcount=list.size();'),
        ('tree count', 'for(constauto&entry:list)if(entry.p->layer==IslandPopulationLayer::Tree)++count;'),
        ('count return', 'returncount;'),
        ('record preflight', 'conststd::uint64_trecords=recordCount(main)+recordCount(reflected)+recordCount(reflectedOnly)+recordCount(cascadeOnly);'),
        ('record limit', 'if(records>std::numeric_limits<std::uint32_t>::max()||'),
        ('byte limit', 'records>(std::numeric_limits<std::uint64_t>::max()-(1ull<<20))/(2u*sizeof(mgfx::vk::InstanceData))'),
        ('candidate reservation', 'candidateReservation_=aggregateBudget_->reserve(bytes,0,"island.scene-selection-host");'),
        ('stream reserve', 'instances_.reserve(static_cast<std::size_t>(records));'),
        ('main append', 'append(mainVisible,slots_,true);'),
        ('slot copies', 'shadowOnlySlots_=slots_;reflectionSlots_=slots_;reflectionOnlyShadowSlots_=slots_;cascadeOnlySlots_=slots_;'),
        ('shadow append', 'append(shadowOnly,shadowOnlySlots_,false);'),
        ('reflection append', 'append(reflected,reflectionSlots_,false);'),
        ('reflection-only append', 'append(reflectedOnly,reflectionOnlyShadowSlots_,false);'),
        ('cascade-only append', 'append(cascadeOnly,cascadeOnlySlots_,false);'),
    )
    positions = []
    for name, needle in required:
        if compact.count(needle) != 1:
            raise AssertionError('scene wiring changed: ' + name)
        positions.append(compact.index(needle))
    if positions != sorted(positions):
        raise AssertionError('scene wiring order changed')


def extracts():
    source = SOURCE.read_text()
    select = block(source, 'void IslandSceneStage::select(')
    verify_wiring(select)
    constructor = block(source, 'IslandSceneStage::IslandSceneStage(')
    # The host fixture constructs the same slot layout without native mesh
    # uploads. Stop explicitly if the actual constructor no longer does so.
    for statement in (
        'for (unsigned l = 1; l <= kIslandPopulationLayerCount; ++l) for (unsigned v = 0; v < 3; ++v)',
        'for (unsigned detail = 0; detail < (hasDetailVariants(layer) ? 2u : 1u); ++detail)',
        'slots_.push_back({upload(engine_, *mesh), layer, v, detail != 0});',
        'if (layer == IslandPopulationLayer::Tree)',
        'slots_.push_back({upload(engine_,*bark),layer,v,false,true});',
        'slots_.push_back({upload(engine_,*accent),layer,v,false,false,true});',
    ):
        if constructor.count(statement) != 1:
            raise AssertionError('scene slot constructor changed: ' + statement)
    helpers = '\n'.join(block(source, marker) for marker in (
        'bool isBankStyleGrass(', 'bool isGrass(', 'bool hasDetailVariants('))
    append = block(select, '    const auto append=[&](') + ';\n'
    start = '    std::vector<Selected> reflectedOnly;\n'
    end = '    // Existing main and reflection lists already carry shadow draw masks.'
    if select.count(start) != 1 or select.count(end) != 1:
        raise AssertionError('island reflected-only extraction boundaries changed')
    classification = start + select.split(start, 1)[1].split(end, 1)[0]
    return helpers, append, classification, select


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / '.work/scene-packing-contract')
    parser.add_argument('--glm-include', type=Path, help='GLM include root if not in compiler defaults')
    parser.add_argument('--negative-controls', action='store_true')
    args = parser.parse_args()
    output = args.output.resolve()
    output.relative_to(ROOT)
    output.mkdir(parents=True, exist_ok=True)
    helpers, append, classification, select = extracts()
    (output / 'scene_helpers.inc').write_text(helpers)
    for name in ('previous_append.inc', 'previous_reflected_only.inc', 'previous_helpers.inc'):
        (output / name).write_text((REFERENCE / name).read_text())
    compiler = shlex.split(os.environ.get('CXX', 'c++'))
    glm_roots = ([str(args.glm_include)] if args.glm_include else
                 os.environ.get('MGFX_TEST_GLM_INCLUDE', '').split('|'))
    glm_flags = [flag for root in glm_roots if root for flag in ('-I', root)]

    def variant(name, candidate, reflected, failure=None, current_helpers=helpers):
        (output / 'current_append.inc').write_text(candidate)
        (output / 'current_reflected_only.inc').write_text(reflected)
        (output / 'scene_helpers.inc').write_text(current_helpers)
        binary = output / ('negative-control' if failure else 'contract')
        run(compiler + ['-std=c++20', '-O0', '-DNDEBUG', '-Wall', '-Wextra',
            '-I', str(ROOT / '3dEpiSculpTMorph'), '-I', str(ROOT / 'mGFX/include'),
            '-I', str(output)] + glm_flags +
            [str(ROOT / 'mGFX/tests/test_island_scene_packing.cpp'), '-o', str(binary)])
        result = run([str(binary)], expected_success=failure is None)
        if failure and (result.returncode != 1 or failure not in result.stderr):
            raise AssertionError(name + ' failed outside intended assertion: ' + result.stderr)
        print(name + ': ' + ('expected rejection: ' + failure if failure else result.stdout.strip()), flush=True)

    def mutation(text, old, new):
        if text.count(old) != 1:
            raise AssertionError('mutation boundary changed: ' + old)
        return text.replace(old, new, 1)

    try:
        variant('contract', append, classification)
        if args.negative_controls:
            for name, old, new, reason in (
                ('wrong-destination', 'append(reflectedOnly,reflectionOnlyShadowSlots_,false);',
                 'append(reflected,reflectionOnlyShadowSlots_,false);', 'reflection-only append'),
                ('wrong-preflight', 'recordCount(main)+recordCount(reflected)+recordCount(reflectedOnly)+recordCount(cascadeOnly)',
                 'recordCount(main)+recordCount(reflected)+recordCount(reflectedOnly)+recordCount(reflected)', 'record preflight'),
            ):
                try:
                    verify_wiring(mutation(select, old, new))
                except AssertionError as error:
                    if reason not in str(error):
                        raise
                    print(name + ': expected rejection: ' + str(error), flush=True)
                else:
                    raise AssertionError(name + ': source guard did not reject the defect')
            variant('wrong-transform', mutation(append,
                'glm::scale(instance.model,vec3(p.scale))', 'glm::scale(instance.model,vec3(p.scale*1.01f))'),
                classification, 'slot payload mismatch')
            variant('remove-bark', mutation(append,
                'if (p.layer==IslandPopulationLayer::Tree) instances_[barkNext[bucket]++]=instance;', ''),
                classification, 'slot payload mismatch')
            variant('forget-reflection-overlap', append, mutation(classification,
                'for (const auto& s:main) inMain[static_cast<std::size_t>(s.p-first)]=1u;', ''),
                'reflected membership mismatch')
            variant('allocate-for-empty-reflection', append, mutation(classification,
                'if (!reflected.empty()) {', 'if (true) {'), 'empty reflection allocated membership')
            variant('wrong-layer-helper', append, classification, 'slot payload mismatch', mutation(helpers,
                'l==IslandPopulationLayer::BankGrass || l==IslandPopulationLayer::EmergentGrass',
                'l==IslandPopulationLayer::BankGrass'))
    finally:
        (output / 'scene_helpers.inc').write_text(helpers)
        (output / 'current_append.inc').write_text(append)
        (output / 'current_reflected_only.inc').write_text(classification)


if __name__ == '__main__':
    main()
