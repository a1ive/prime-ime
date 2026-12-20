# SPDX-License-Identifier: MPL-2.0
"""Exercise the real CMake method catalog in an isolated project without dictionaries."""
from pathlib import Path
import subprocess
import sys
import tempfile


def exercise(root, cmake, generator, make):
    module = Path(__file__).resolve().parents[1] / "cmake/methods.cmake"
    src = root / "source"
    build = root / "build"
    methods = src / "methods/new-group"
    cases = src / "tests/harness"
    methods.mkdir(parents=True)
    cases.mkdir(parents=True)
    (src / "CMakeLists.txt").write_text(f"""
cmake_minimum_required(VERSION 3.21)
project(catalog NONE)
enable_testing()
set(Python3_EXECUTABLE "{Path(sys.executable).as_posix()}")
set(PRIME_STAGE_DIR "{build.as_posix()}/stage")
set(PRIME_ASSET_DIR "{build.as_posix()}/assets")
set(_dict_outputs "{build.as_posix()}/assets/dict/shared.dict")
set(_unavailable_dicts dict/optional.dict)
include("{module.as_posix()}")
prime_method_tests()
get_property(tests DIRECTORY PROPERTY TESTS)
file(WRITE "{build.as_posix()}/tests.txt" "${{tests}}")
foreach(entry IN LISTS _dict_stage_files)
  string(REPLACE "|" ";" pair "${{entry}}")
  list(GET pair 0 dest)
  list(GET pair 1 file)
  configure_file("${{file}}" "${{PRIME_STAGE_DIR}}/${{dest}}" COPYONLY)
endforeach()
""", encoding="utf-8")

    def configure(error=None):
        args = [cmake, "-S", src, "-B", build, "-G", generator]
        if make:
            args.append("-DCMAKE_MAKE_PROGRAM=" + make)
        p = subprocess.run(args, capture_output=True, text=True)
        if error:
            assert p.returncode and error in p.stderr, (p.stdout, p.stderr)
        else:
            assert not p.returncode, (p.stdout, p.stderr)

    def check(ids, tests):
        subprocess.run([cmake, "--build", build], check=True)
        assert {p.stem for p in (build / "stage/methods").glob("*.ini")} == ids
        assert (build / "tests.txt").read_text() == tests

    custom = methods / "custom.ini"
    sample = '[METHOD]\nID=custom\nengine=phonetic\ndictionary = "dict/shared.dict"\n'
    custom.write_text(sample, encoding="utf-8-sig")
    (cases / "custom.txt").touch()
    (cases / "unused.txt").touch()
    configure()
    check({"custom"}, "harness_custom")
    other = methods / "other.ini"
    other.write_text("[method]\nid=other\nengine=hangul\n")
    check({"custom", "other"}, "harness_custom")
    (cases / "other.txt").touch()
    check({"custom", "other"}, "harness_custom;harness_other")
    # No glob change: editing just the dependency must also reconfigure.
    custom.write_text("[method]\nid=custom\nengine=mixed\ndictionary=dict/shared.dict ; main\n"
                      "table_dictionary=dict/optional.dict\n")
    check({"other"}, "harness_other")
    other.unlink()
    check(set(), "")
    custom.write_text(sample.replace("shared", "unknown"))
    configure("no build rule")
    custom.write_text(sample.replace("ID=custom", "ID=wrong"))
    configure("matching the filename")
    custom.write_text(sample)
    duplicate = src / "methods/elsewhere/custom.ini"
    duplicate.parent.mkdir()
    duplicate.write_text(sample)
    configure("duplicate method ID")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        exercise(Path(temp), *sys.argv[1:])
