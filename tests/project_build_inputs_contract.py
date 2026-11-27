"""Offline contracts for project-local CMake observations, without a build."""
import copy
import hashlib
import json
import sys
import tempfile
import time
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from project_build_inputs import build_input_fingerprint, validate_build_input_fingerprint


def seal(record):
    """Recompute the digest so structural checks are tested independently."""
    payload = {key: value for key, value in record.items() if key != 'sha256'}
    encoded = json.dumps(payload, sort_keys=True, separators=(',', ':'),
                         ensure_ascii=True).encode()
    record['sha256'] = hashlib.sha256(encoded).hexdigest()


class BuildInputsContract(unittest.TestCase):
    def setUp(self):
        work = ROOT / 'docu' / 'work-tmp'
        work.mkdir(parents=True, exist_ok=True)
        self.temporary = tempfile.TemporaryDirectory(prefix='build-input-contract-', dir=work)
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.binary = self.root / 'build' / 'bin' / 'fixture'
        self.binary.parent.mkdir(parents=True)
        self.binary.write_bytes(b'fixture executable one')
        (self.root / 'mGFX').mkdir()
        (self.root / 'CMakeLists.txt').write_text('cmake_minimum_required(VERSION 3.20)\n')
        (self.root / 'mGFX/CMakeLists.txt').write_text(
            'FetchContent_Declare(stb\n GIT_REPOSITORY https://example.invalid/stb.git\n'
            ' GIT_TAG master\n)\n')
        self.cache = self.root / 'build/CMakeCache.txt'
        self.compiler = self.root / 'build/CMakeFiles/3.31.6/CMakeCXXCompiler.cmake'

    def observe(self):
        return build_input_fingerprint(self.binary, self.root)

    def write_observed_files(self):
        self.cache.write_text(
            'CMAKE_BUILD_TYPE:STRING=Release\n'
            'CMAKE_CACHE_MAJOR_VERSION:INTERNAL=3\n'
            'CMAKE_CACHE_MINOR_VERSION:INTERNAL=31\n'
            'CMAKE_CACHE_PATCH_VERSION:INTERNAL=6\n'
            'FETCHCONTENT_SOURCE_DIR_STB:PATH=/external/not-opened/stb\n')
        self.compiler.parent.mkdir(parents=True)
        self.compiler.write_text('set(CMAKE_CXX_COMPILER_ID "GNU")\n'
                                 'set(CMAKE_CXX_COMPILER_VERSION "15.2.0")\n')

    def test_absent_facts_and_binary_identity(self):
        unknown = self.observe()
        self.assertIsNone(unknown['cache']['path'])
        self.assertIsNone(unknown['cache']['values']['CMAKE_BUILD_TYPE'])
        self.assertIsNone(unknown['compiler']['path'])
        self.assertIsNone(unknown['compiler']['values']['CMAKE_CXX_COMPILER_ID'])
        self.assertIsNone(unknown['declarations']['resolvedDependencyRevisions'])
        dep = unknown['declarations']['fetchContent'][0]
        self.assertEqual((dep['name'], dep['requestedRef'], dep['resolvedRevision']),
                         ('stb', 'master', None))
        self.assertEqual(self.observe(), unknown)
        self.binary.write_bytes(b'fixture executable two')
        self.assertEqual(self.observe(), unknown)
        self.assertEqual(validate_build_input_fingerprint(unknown), unknown['sha256'])

    def test_observed_files_change_fingerprint(self):
        unknown = self.observe()
        self.write_observed_files()
        observed = self.observe()
        self.assertNotEqual(observed['sha256'], unknown['sha256'])
        self.assertEqual(observed['cache']['values']['CMAKE_BUILD_TYPE'], 'Release')
        self.assertEqual(observed['cache']['values']['FETCHCONTENT_SOURCE_DIR_STB'],
                         '/external/not-opened/stb')
        self.assertEqual(observed['compiler']['values']['CMAKE_CXX_COMPILER_ID'], 'GNU')
        self.assertEqual(observed['compiler']['values']['CMAKE_CXX_COMPILER_VERSION'], '15.2.0')
        self.assertIsNone(observed['compiler']['values']['CMAKE_CXX_COMPILER_TARGET'])
        self.assertEqual(validate_build_input_fingerprint(observed), observed['sha256'])
        self.assertEqual(self.observe(), observed)

        cache_bytes = self.cache.read_bytes()
        self.cache.write_bytes(cache_bytes.replace(b'Release', b'Debug'))
        changed_cache = self.observe()
        self.assertEqual(changed_cache['cache']['values']['CMAKE_BUILD_TYPE'], 'Debug')
        self.assertNotEqual(changed_cache['sha256'], observed['sha256'])
        self.cache.write_bytes(cache_bytes)
        self.assertEqual(self.observe(), observed)

        compiler_bytes = self.compiler.read_bytes()
        self.compiler.write_bytes(compiler_bytes.replace(b'15.2.0', b'15.3.0'))
        changed_compiler = self.observe()
        self.assertEqual(changed_compiler['compiler']['values']['CMAKE_CXX_COMPILER_VERSION'], '15.3.0')
        self.assertNotEqual(changed_compiler['sha256'], observed['sha256'])
        self.compiler.write_bytes(compiler_bytes)
        self.assertEqual(self.observe(), observed)

        declaration = self.root / 'mGFX/CMakeLists.txt'
        declaration.write_bytes(declaration.read_bytes().replace(b'GIT_TAG master', b'GIT_TAG next'))
        changed_declaration = self.observe()
        self.assertEqual(changed_declaration['declarations']['fetchContent'][0]['requestedRef'], 'next')
        self.assertNotEqual(changed_declaration['sha256'], observed['sha256'])

    def test_validator_rejects_stale_digest(self):
        self.write_observed_files()
        malformed = copy.deepcopy(self.observe())
        malformed['cache']['values']['CMAKE_BUILD_TYPE'] = 'Debug'
        with self.assertRaisesRegex(ValueError, 'content digest'):
            validate_build_input_fingerprint(malformed)

    def test_validator_rejects_unsafe_or_invented_facts(self):
        self.write_observed_files()
        observed = self.observe()
        malformed = copy.deepcopy(observed)
        malformed['cache']['path'] = '../outside/CMakeCache.txt'
        seal(malformed)
        with self.assertRaises(ValueError):
            validate_build_input_fingerprint(malformed)
        malformed = copy.deepcopy(observed)
        malformed['declarations']['resolvedDependencyRevisions'] = {'stb': 'invented'}
        seal(malformed)
        with self.assertRaises(ValueError):
            validate_build_input_fingerprint(malformed)
        malformed = copy.deepcopy(observed)
        malformed['declarations']['fetchContent'][0]['resolvedRevision'] = 'invented'
        seal(malformed)
        with self.assertRaises(ValueError):
            validate_build_input_fingerprint(malformed)

    def test_deadline_and_path_confinement(self):
        with self.assertRaises(TimeoutError):
            build_input_fingerprint(self.binary, self.root, deadline=time.monotonic() - 1)
        with self.assertRaises(ValueError):
            build_input_fingerprint(self.root.parent / 'outside-fixture', self.root)
        self.write_observed_files()
        self.cache.unlink()
        self.cache.symlink_to(self.compiler)
        with self.assertRaises(ValueError):
            self.observe()


if __name__ == '__main__':
    unittest.main()
