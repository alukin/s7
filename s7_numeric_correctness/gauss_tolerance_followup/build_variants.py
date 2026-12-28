#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Recompile only the Gauss runtime translation unit in isolated Linux variants."""

import argparse
import re
import shlex
import shutil
import subprocess
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
S7L2 = HERE.parent.parent / "s7l2"

import sys
sys.path.insert(0, str(HERE.parent))
from run import read, sha, write_json


def unique(lines, predicate):
    matches = [line for line in lines if predicate(line)]
    if len(matches) != 1:
        raise RuntimeError(f"Expected one Ninja command, found {len(matches)}")
    return shlex.split(matches[0])


def replace_operand(command, option, value):
    command[command.index(option) + 1] = str(value)


def literal(value):
    if not re.fullmatch(r"(?:0|[1-9][0-9]*)(?:e-[0-9]+)?", value):
        raise ValueError(f"Unsupported experiment constant: {value}")
    return value


def build_variants(build, out, plan, jobs):
    out.mkdir(parents=True, exist_ok=True)
    trace = out / "trace"
    libraries = list((build / "s7core").glob("libs7core.so.*.*.*"))
    if len(libraries) != 1:
        raise RuntimeError("Expected a configured and built Linux headless S7 tree")
    original = libraries[0]
    target = str(original.relative_to(build))
    lines = subprocess.check_output(["ninja", "-C", build, "-t", "commands", target], text=True).splitlines()
    compilation = unique(lines, lambda line: " -c " in line and line.endswith("/s7core/src/runtime.cpp"))
    link = unique(lines, lambda line: " -shared " in line and f" -o {target} " in line)
    if link[:2] != [":", "&&"] or link[-2:] != ["&&", ":"]:
        raise RuntimeError("Unrecognized Ninja linker command")
    link = [arg for arg in link[2:-2] if not arg.startswith("-Wl,--dependency-file=")]
    runtime_object = compilation[compilation.index("-o") + 1]
    runtime_source = Path(compilation[compilation.index("-c") + 1])
    original_text = runtime_source.read_text()
    tolerance_line = "constexpr double atol = 1e-13, rtol = 1e-13;"
    rounding_line = "16*std::numeric_limits<double>::epsilon()*magnitude)/stage.region.step_seconds;"
    if original_text.count(tolerance_line) != 1 or original_text.count(rounding_line) != 1:
        raise RuntimeError("The Gauss tolerance expression differs from the frozen baseline")
    soname = next(arg.split(",")[-1] for arg in link if arg.startswith("-Wl,-soname,"))
    baseline_revision = subprocess.check_output(["git", "-C", S7L2, "rev-parse", "HEAD"], text=True).strip()
    if baseline_revision != plan["baseline_sha"]:
        raise RuntimeError("Checked-out revision does not match the frozen tolerance experiment")
    subprocess.run([
        compilation[0], "-std=c++26", "-O3", "-DNDEBUG",
        f"-I{S7L2 / 's7tests'}", f"-I{S7L2 / 's7core/include'}", f"-I{S7L2 / 's7observe/include'}",
        HERE.parent / "trace.cpp", f"-L{build / 's7observe'}", f"-L{build / 's7core'}",
        "-Wl,-rpath,$ORIGIN", "-ls7observe", "-ls7core", "-lboost_json", "-o", trace
    ], check=True)

    def verify_library(executable, library):
        dependencies = subprocess.check_output(["ldd", executable], text=True)
        if str(library) not in dependencies:
            raise RuntimeError(f"{executable} did not resolve its isolated runtime")

    untouched = out / "original-build"
    untouched.mkdir(exist_ok=True)
    shutil.copy2(original, untouched / soname)
    original_trace = untouched / "trace"
    shutil.copy2(trace, original_trace)
    verify_library(original_trace, untouched / soname)

    def variant(settings):
        directory = out / settings["id"]
        directory.mkdir(exist_ok=True)
        atol = literal(settings["atol_rtol"])
        floor = literal(settings["rounding_factor"])
        source = directory / "runtime.cpp"
        source.write_text(original_text.replace(tolerance_line, f"constexpr double atol = {atol}, rtol = {atol};")
                          .replace(rounding_line, rounding_line.replace("16*", f"{floor}*", 1)))
        local_object = directory / "runtime.o"
        assembly = compilation.copy()
        for flag, value in (("-c", source), ("-o", local_object), ("-MT", local_object),
                            ("-MF", directory / "runtime.o.d")):
            replace_operand(assembly, flag, value)
        subprocess.run(assembly, cwd=build, check=True)
        local_link = link.copy()
        local_link[local_link.index(runtime_object)] = str(local_object)
        library = directory / soname
        replace_operand(local_link, "-o", library)
        subprocess.run(local_link, cwd=build, check=True)
        executable = directory / "trace"
        shutil.copy2(trace, executable)
        verify_library(executable, library)
        return {**settings, "source_sha256": sha(source.read_bytes()), "library_sha256": sha(library.read_bytes()),
                "compile_command": assembly, "link_command": local_link}

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        rows = list(pool.map(variant, plan["variants"]))
    write_json(out / "builds.json", {
        "revision": baseline_revision,
        "original_runtime_sha256": sha(original_text.encode()),
        "original_library_sha256": sha(original.read_bytes()),
        "trace_sha256": sha(trace.read_bytes()),
        "compiler_version": subprocess.check_output([compilation[0], "--version"], text=True).splitlines()[0],
        "variants": rows,
    })
    print(f"Built {len(rows)} isolated variants and retained the original-build control.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=S7L2 / "build-numeric-research")
    parser.add_argument("--out", type=Path, default=HERE.parent / "out/gauss-tolerance-followup/builds")
    parser.add_argument("--plan", type=Path, default=HERE / "plan.json")
    parser.add_argument("--jobs", type=int, default=3)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    build_variants(args.build.resolve(), args.out.resolve(), read(args.plan), args.jobs)


if __name__ == "__main__":
    main()
