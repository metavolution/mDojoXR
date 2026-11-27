"""Exercise the real wetness dispatcher against a controllable OpenCL queue."""
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from test_island_water_switch_admission import block

ROOT = Path(__file__).resolve().parents[2]
SCULPT = ROOT / "3dEpiSculpTMorph"


def main():
    # Bound this static check to the fixed-step branch. It checks call order,
    # not runtime behavior of the complete producer or a real GPU scheduler.
    source = (SCULPT / "ExperimentSprinklerProducer.cpp").read_text()
    body = block(source, "if (!particleDispatcher_->advance(controls.simulation))")
    del body  # Assert the advance boundary is unique before checking its context.
    start = source.index("if (!particleDispatcher_->advance(controls.simulation))")
    end = source.index("groundWetnessDispatcher_->readback(latestGroundWetness_)", start)
    stage = source[start:end]
    ordered = ["particleDispatcher_->advance(", "groundWetnessDispatcher_->enqueueUpdate(",
               "particleDispatcher_->spawnImpactSprinkler(", "particleDispatcher_->readback(",
               "groundWetnessDispatcher_->completeUpdate("]
    positions = [stage.index(s) for s in ordered]
    assert positions == sorted(positions) and len(set(positions)) == len(positions)
    assert all(stage.count(s) == 1 for s in ordered)

    init = block(source, "bool ExperimentSprinklerProducer::initializeOpenCl(")
    reset = block(source, "void ExperimentSprinklerProducer::reset(")
    init_guard = block(init, "if (groundWetnessDispatcher_ && !groundWetnessDispatcher_->finishPendingWork())")
    reset_guard = block(reset, "if (groundWetnessDispatcher_ && !groundWetnessDispatcher_->finishPendingWork())")
    assert "return false;" in init_guard and "requiresReset_ = true;" in init_guard
    assert "return;" in reset_guard
    assert init.index(init_guard) < init.index("particleDispatcher_ = std::move(dispatcher)")
    assert reset.index(reset_guard) < reset.index("particleDispatcher_->clear()")
    host = (SCULPT / "ExperimentRouteHost.h").read_text()
    host_guard = block(host, "if (!producer_.commitKernelReload(std::move(*prepared)))")
    assert "throw std::runtime_error(" in host_guard
    assert host.index(host_guard) < host.index("sourceCommitted = true;", host.index(host_guard))
    producer_commit = block(source, "bool ExperimentSprinklerProducer::commitKernelReload(")

    work_root = ROOT / ".work"
    work_root.mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="wetness-overlap-", dir=work_root) as scratch:
        binary = Path(scratch) / "contract"
        (Path(scratch) / "sprinkler_commit.inc").write_text(producer_commit + "\n")
        env = dict(os.environ, TMPDIR=scratch)
        command = shlex.split(os.environ.get("CXX", "c++")) + [
            "-std=c++23", "-O0", "-UNDEBUG", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=undefined", "-fno-sanitize-recover=undefined", "-ffunction-sections",
            "-fdata-sections", "-Wl,--gc-sections", "-DCL_TARGET_OPENCL_VERSION=120",
            "-I" + str(SCULPT), "-I" + scratch, str(ROOT / "mGFX/tests/test_sprinkler_wetness_overlap.cpp"),
            str(SCULPT / "ExperimentGroundWetnessOpenClDispatcher.cpp"), "-o", str(binary)]
        subprocess.run(command, cwd=ROOT, env=env, check=True, timeout=60)
        subprocess.run([str(binary)], cwd=ROOT, env=env, check=True, timeout=10)
    print("producer fixed-step, initialization/reset and host guards checked statically; commit method exercised with sinks")


if __name__ == "__main__":
    main()
