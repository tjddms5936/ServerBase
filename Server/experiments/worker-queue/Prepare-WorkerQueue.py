"""Build the six loopback-only Release variants for the worker queue comparison."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess

from instrument_queue import instrument_server


SERVER = Path(__file__).resolve().parents[2]
DEFAULT_OUTPUT = SERVER / "performance-results" / "worker-queue" / "experiment-builds"
VARIANTS = {"single": 1, "batch": 20, "swap": 0}


def find_msbuild():
    executable = shutil.which("MSBuild.exe")
    if executable:
        return Path(executable)

    program_files = Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)"))
    vswhere = program_files / "Microsoft Visual Studio" / "Installer" / "vswhere.exe"
    if vswhere.is_file():
        result = subprocess.run(
            [str(vswhere), "-latest", "-products", "*", "-requires", "Microsoft.Component.MSBuild",
             "-utf8", "-find", r"MSBuild\**\Bin\MSBuild.exe"],
            check=True, capture_output=True, encoding="utf-8",
        )
        matches = result.stdout.splitlines()
        if matches:
            return Path(matches[0])
    raise FileNotFoundError("MSBuild.exe was not found. Use Developer PowerShell or pass --msbuild.")


def stage_server(destination, paths):
    for relative in paths:
        source = SERVER / relative
        target = destination / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(source, target)

    # Keep the project's original encoding and only change the benchmark bind in the copy.
    for relative, before, after in (
        ("ServerBase/NetApp.cpp", b"StartAccept(4000,", b"StartAccept(44002,"),
        ("ServerBase/Listener.cpp", b"htonl(INADDR_ANY)", b"htonl(INADDR_LOOPBACK)"),
    ):
        target = destination / relative
        source = target.read_bytes()
        if source.count(before) != 1:
            raise ValueError(f"Expected one listener setting in {relative}")
        target.write_bytes(source.replace(before, after))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output-root", type=Path, default=DEFAULT_OUTPUT, help="a new build directory")
    parser.add_argument("--msbuild", type=Path, help="path to MSBuild.exe")
    args = parser.parse_args()
    msbuild = args.msbuild.resolve() if args.msbuild else find_msbuild()
    if not msbuild.is_file():
        parser.error(f"MSBuild.exe was not found at {msbuild}")

    tracked = subprocess.check_output(["git", "-C", str(SERVER.parent), "ls-files", "-z", "--", "Server"])
    paths = [Path(name).relative_to("Server") for name in tracked.decode("utf-8").split("\0") if name]
    paths = [relative for relative in paths if relative.parts[0] != "experiments"]
    output = args.output_root.resolve()
    if output.exists():
        parser.error(f"Build directory already exists: {output}. Select a new --output-root.")
    output.mkdir(parents=True)

    for name, limit in VARIANTS.items():
        for instrumented in (False, True):
            destination = output / (f"{name}-queue" if instrumented else name)
            stage_server(destination, paths)
            if instrumented:
                instrument_server(destination)
            targets = "Server;BenchmarkClient" if name == "single" and not instrumented else "Server"
            print(f"Building {destination.name} (WorkerQueueBatchSize={limit})", flush=True)
            subprocess.run(
                [str(msbuild), "Server.sln", f"/t:{targets}", "/p:Configuration=Release", "/p:Platform=x64",
                 f"/p:WorkerQueueBatchSize={limit}", "/m", "/nologo", "/v:minimal"],
                cwd=destination, check=True,
            )

    print(f"Release builds: {output}")


if __name__ == "__main__":
    main()
