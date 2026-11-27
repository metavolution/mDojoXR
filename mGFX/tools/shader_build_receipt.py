#!/usr/bin/env python3
"""Compile one shader and record, or check, its compiler-discovered inputs.

The receipt detects accidental drift. It is not a signature, an immutable input
snapshot, or a complete identity for the compiler's execution environment.
"""

import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


LIMITATION = ("Dependency hashes are postcompile input snapshots, not proof of an "
              "immutable snapshot or a complete executable build identity. "
              "Compiler depfiles must represent prerequisite paths unambiguously; "
              "glslc may emit unescaped whitespace in such paths, so dependency "
              "completeness cannot be proven from the depfile alone. "
              "Hashes detect accidental drift, not signed authenticity.")
REQUEST_KEYS = {"version", "compiler", "working_directory", "source", "output",
                "depfile", "arguments"}
MAX_METADATA_BYTES = 16 * 1024 * 1024


class ReceiptError(Exception):
    pass


def fail(message):
    raise ReceiptError(message)


def digest(path):
    h = hashlib.sha256()
    with open(path, "rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def read_json(path):
    # Reject duplicate keys: neither the request nor the receipt may have
    # different interpretations under different JSON parsers.
    def unique(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                fail("duplicate JSON key: " + key)
            result[key] = value
        return result

    with open(path, "rb") as stream:
        data = stream.read(MAX_METADATA_BYTES + 1)
    if len(data) > MAX_METADATA_BYTES:
        fail("JSON file is too large")
    return data, json.loads(data, object_pairs_hook=unique)


def absolute_path(value, name):
    if not isinstance(value, str) or not value or "\0" in value or not os.path.isabs(value):
        fail(name + " must be an absolute path")
    return value


def resolved(path, cwd=None):
    if cwd is not None and not os.path.isabs(path):
        path = os.path.join(cwd, path)
    return os.path.realpath(path)


def make_escape(path):
    return (path.replace("\\", "\\\\").replace("$", "$$")
            .replace("#", "\\#").replace(" ", "\\ ").replace("\t", "\\\t"))


def load_request(path):
    raw, request = read_json(path)
    if not isinstance(request, dict) or set(request) != REQUEST_KEYS or type(request["version"]) is not int or request["version"] != 1:
        fail("invalid request schema or version")
    for key in ("compiler", "working_directory", "source", "output", "depfile"):
        absolute_path(request[key], key)
    args = request["arguments"]
    if not isinstance(args, list) or any(not isinstance(x, str) or not x or "\0" in x for x in args):
        fail("arguments must be an array of nonempty strings")
    # Outputs cannot alias the request, compiler, source, or each other. This
    # also prevents removing an input while invalidating stale outputs.
    paths = [resolved(path), *(resolved(request[x]) for x in ("compiler", "source", "output", "depfile")),
             resolved(request["output"] + ".build.json")]
    if len(set(paths)) != len(paths):
        fail("request, compiler, source, output, depfile and receipt must be distinct")
    validate_arguments(request)
    return request, hashlib.sha256(raw).hexdigest()


def validate_arguments(request):
    args = request["arguments"]
    cwd = request["working_directory"]
    seen = {"-MD": 0, "-MF": 0, "-MT": 0, "-o": 0, "source": 0}
    # Options accepting a separate value. All other option arguments must be
    # joined to their option so extra positional source files cannot be hidden.
    value_options = {"-I", "-D", "-U", "-x", "-std", "--target-env",
                     "--target-spv", "-fshader-stage", "-fentry-point"}
    i = 0
    while i < len(args):
        arg = args[i]
        if arg in ("-MF", "-MT", "-o"):
            seen[arg] += 1
            if i + 1 >= len(args):
                fail("missing value for " + arg)
            value = args[i + 1]
            expected = request[{"-MF": "depfile", "-o": "output", "-MT": "output"}[arg]]
            if (value != make_escape(expected) if arg == "-MT" else
                    resolved(value, cwd) != resolved(expected)):
                fail(arg + " does not match request")
            i += 2
            continue
        if arg == "-MD":
            seen[arg] += 1
        elif arg in value_options:
            if i + 1 >= len(args) or args[i + 1].startswith("@"):
                fail("missing or invalid option value for " + arg)
            i += 2
            continue
        elif arg.startswith("@") or arg == "--" or arg.startswith(("-MF", "-MT", "-MQ", "-MJ", "-MMD", "-MD", "-MM", "-M", "-o", "--output", "--dependency")):
            fail("unsupported or conflicting compiler argument: " + arg)
        elif not arg.startswith("-"):
            if resolved(arg, cwd) != resolved(request["source"]):
                fail("unexpected compiler input: " + arg)
            seen["source"] += 1
        i += 1
    if any(count != 1 for count in seen.values()):
        fail("compiler arguments must specify exactly one source, -MD, -MF, -MT and -o")


def parse_depfile(path, cwd, output, source):
    with open(path, "rb") as stream:
        data = stream.read(MAX_METADATA_BYTES + 1)
    if len(data) > MAX_METADATA_BYTES:
        fail("depfile is too large")
    data = os.fsdecode(data)
    # Collapse only Make line continuations, then require a single rule.
    data = data.replace("\\\r\n", " ").replace("\\\n", " ")
    lines = [line for line in data.splitlines() if line.strip()]
    if len(lines) != 1:
        fail("depfile must contain exactly one rule")
    line = lines[0]
    words, word, targets = [], [], None
    i = 0
    while i < len(line):
        ch = line[i]
        if ch == "\\":
            i += 1
            if i >= len(line) or line[i] not in " \t#:\\":
                fail("invalid depfile escape")
            word.append(line[i])
        elif ch == "$":
            i += 1
            if i >= len(line) or line[i] != "$":
                fail("depfile variables are not supported")
            word.append("$")
        elif ch == "#":
            fail("unescaped # in depfile")
        elif ch == ":":
            if targets is not None:
                fail("multiple depfile rules or unescaped colon")
            if word:
                words.append("".join(word))
                word = []
            targets, words = words, []
        elif ch in " \t":
            if word:
                words.append("".join(word))
                word = []
        else:
            word.append(ch)
        i += 1
    if word:
        words.append("".join(word))
    if targets is None or len(targets) != 1 or resolved(targets[0], cwd) != resolved(output) or not words:
        fail("depfile target or prerequisites do not match request")
    deps = sorted({resolved(name, cwd) for name in words})
    if resolved(source) not in deps:
        fail("depfile omits primary source")
    return [{"path": name, "sha256": digest(name)} for name in deps]


def compiler_info(request):
    if not os.path.isdir(request["working_directory"]):
        fail("working_directory is not a directory")
    path = resolved(request["compiler"])
    if not os.path.isfile(path) or not os.access(path, os.X_OK):
        fail("compiler is not an executable file")
    before = digest(path)
    with tempfile.TemporaryFile() as stdout:
        subprocess.run([request["compiler"], "--version"], cwd=request["working_directory"],
                       stdout=stdout, check=True)
        stdout.seek(0)
        version = stdout.read(MAX_METADATA_BYTES + 1)
    if len(version) > MAX_METADATA_BYTES:
        fail("compiler version output is too large")
    if digest(path) != before or resolved(request["compiler"]) != path:
        fail("compiler changed while obtaining version")
    return {"path": path, "sha256": before, "version_stdout": version.decode("utf-8")}


def make_receipt(request, request_hash, compiler, module):
    return {"version": 1, "request_sha256": request_hash, "compiler": compiler,
            "invocation": {"executable": request["compiler"],
                           "working_directory": request["working_directory"], "arguments": request["arguments"]},
            "module": {"path": request["output"], "sha256": digest(module)},
            "depfile": {"path": request["depfile"], "sha256": digest(request["depfile"])},
            "dependencies": parse_depfile(request["depfile"], request["working_directory"],
                                          request["output"], request["source"]),
            "limitation": LIMITATION}


def remove_files(paths):
    for path in paths:
        try:
            os.unlink(path)
        except FileNotFoundError:
            pass


def compile_shader(request_path):
    request, request_hash = load_request(request_path)
    receipt_path = request["output"] + ".build.json"
    artifacts = (receipt_path, request["output"], request["depfile"])
    # Remove stale artifacts before invocation so a successful exit without
    # producing fresh files cannot accidentally certify an earlier build.
    remove_files(artifacts)
    try:
        compile_fresh(request, request_hash, receipt_path)
    except BaseException:
        # A failed postcheck is still a failed build; leave no output which a
        # timestamp-based build system could mistake for a successful result.
        remove_files(artifacts)
        raise


def compile_fresh(request, request_hash, receipt_path):
    compiler = compiler_info(request)
    if not os.path.isfile(request["source"]):
        fail("source is not a file")
    source_before = digest(request["source"])
    subprocess.run([request["compiler"], *request["arguments"]], cwd=request["working_directory"], check=True)
    if resolved(request["compiler"]) != compiler["path"] or digest(compiler["path"]) != compiler["sha256"]:
        fail("compiler changed during compilation")
    if digest(request["source"]) != source_before:
        fail("primary source changed during compilation")
    receipt = make_receipt(request, request_hash, compiler, request["output"])
    if next(dep["sha256"] for dep in receipt["dependencies"] if dep["path"] == resolved(request["source"])) != source_before:
        fail("primary source changed while creating receipt")
    temp_path = None
    try:
        with tempfile.NamedTemporaryFile("w", encoding="utf-8", dir=os.path.dirname(receipt_path),
                                         prefix=".shader-receipt-", delete=False) as stream:
            temp_path = stream.name
            json.dump(receipt, stream, indent=2, ensure_ascii=True)
            stream.write("\n")
        os.replace(temp_path, receipt_path)
        temp_path = None
    finally:
        if temp_path is not None:
            os.unlink(temp_path)


def verify_shader(request_path, receipt_path, module_path, expected_output=None):
    request, request_hash = load_request(request_path)
    # A copied module may have another location, but its receipt must still
    # identify the particular build output selected by the caller.
    if expected_output is not None:
        absolute_path(expected_output, "expected_output")
        if os.path.normcase(os.path.normpath(request["output"])) != os.path.normcase(os.path.normpath(expected_output)):
            fail("request output does not match selected build output")
    _, receipt = read_json(receipt_path or request["output"] + ".build.json")
    expected = make_receipt(request, request_hash, compiler_info(request), module_path or request["output"])
    # Exact structural equality rejects missing, extra, and incorrectly typed
    # fields as well as all changed hashes and invocation details.
    if receipt != expected or not isinstance(receipt, dict) or type(receipt.get("version")) is not int:
        fail("receipt does not match current request, compiler or artifacts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    compile_parser = sub.add_parser("compile")
    compile_parser.add_argument("--request", required=True)
    verify_parser = sub.add_parser("verify")
    verify_parser.add_argument("--request", required=True)
    verify_parser.add_argument("--receipt")
    verify_parser.add_argument("--module")
    verify_parser.add_argument("--expected-output",
                               help="require this absolute original build output, even when verifying a copy")
    args = parser.parse_args()
    try:
        if args.command == "compile":
            compile_shader(args.request)
        else:
            verify_shader(args.request, args.receipt, args.module, args.expected_output)
    except (ReceiptError, OSError, ValueError, UnicodeError, subprocess.SubprocessError) as exc:
        print("shader build receipt: " + str(exc), file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
