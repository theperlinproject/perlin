#!/usr/bin/env python3
"""Exercise a built Perlin against pinned, disposable Bedrock Dedicated Servers."""

import argparse
import json
import math
import os
from pathlib import Path
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time
from urllib.error import URLError
import zipfile

from bds_fixtures import matrix_cases
from runtime_smoke import free_port, request, start_display, wait_token

PACK_ID = "76a8f3e5-5f27-4ae3-96b6-59ac892e5c4a"
MODULE_ID = "03135f54-89d1-4078-a20d-1d9c5aff9d22"
PACK_TEXT = "perlin.smoke.marker=Perlin BDS fixture\n"
PLAYER = "PerlinSmoke"


def configure_server(server, port):
    properties = {
        "server-name": PLAYER,
        "level-name": PLAYER,
        "level-seed": "1",
        "client-side-chunk-generation-enabled": "false",
        "content-log-console-output-enabled": "true",
        "gamemode": "creative",
        "force-gamemode": "true",
        "online-mode": "false",
        "allow-list": "false",
        "allow-cheats": "true",
        "default-player-permission-level": "operator",
        "enable-lan-visibility": "true",
        "transport": "nethernet",
        "server-ip": "127.0.0.1",
        "server-public-ip": "127.0.0.1",
        "server-port": str(port),
        "view-distance": "6",
        "tick-distance": "4",
        "max-threads": "2",
        "texturepack-required": "true",
    }
    config = server / "server.properties"
    lines = [line for line in config.read_text().splitlines() if line.split("=", 1)[0].strip() not in properties]
    lines.extend(f"{key}={value}" for key, value in properties.items())
    config.write_text("\n".join(lines) + "\n")

    pack = server / "resource_packs/perlin_smoke"
    (pack / "texts").mkdir(parents=True)
    (pack / "manifest.json").write_text(json.dumps({
        "format_version": 2,
        "header": {"name": PLAYER, "description": "Test resource pack", "uuid": PACK_ID,
                   "version": [1, 0, 0], "min_engine_version": [1, 20, 0]},
        "modules": [{"type": "resources", "uuid": MODULE_ID, "version": [1, 0, 0]}],
    }))
    (pack / "texts/en_US.lang").write_text(PACK_TEXT)
    (pack / "texts/languages.json").write_text('["en_US"]')
    world = server / "worlds" / PLAYER
    world.mkdir(parents=True)
    (world / "world_resource_packs.json").write_text(json.dumps([{"pack_id": PACK_ID, "version": [1, 0, 0]}]))


def launch(args, cwd, env, log, stdin=None):
    with log.open("wb") as stream:
        return subprocess.Popen(args, cwd=cwd, env=env, stdin=stdin, stdout=stream, stderr=subprocess.STDOUT,
                                start_new_session=os.name != "nt")


def stop(process):
    try:
        process.wait(timeout=5)
    except subprocess.TimeoutExpired:
        if os.name == "nt":
            process.kill()
        else:
            os.killpg(process.pid, signal.SIGKILL)
        process.wait()


def wait_for(description, timeout, processes, read, condition):
    deadline = time.monotonic() + timeout
    last = None
    while time.monotonic() < deadline:
        for name, process in processes:
            if process.poll() is not None:
                raise RuntimeError(f"{name} exited with status {process.returncode} while waiting for {description}")
        try:
            value = read()
        except (URLError, OSError, ValueError) as error:
            last = str(error)
        else:
            if condition(value):
                return value
            last = (value.get("error") or value.get("commandError")) if isinstance(value, dict) else None
        time.sleep(0.2)
    raise RuntimeError(f"timed out waiting for {description}" + (f": {last}" if last else ""))


def expect_pack(data):
    archives = list((data / "server_packs").glob(f"{PACK_ID}*.zip"))
    if len(archives) != 1:
        raise RuntimeError("BDS did not deliver the fixture resource pack")
    with zipfile.ZipFile(archives[0]) as archive:
        if archive.read("texts/en_US.lang").decode() != PACK_TEXT:
            raise RuntimeError("downloaded pack has the wrong payload")


def gameplay(port, token, processes, timeout, phases):
    def state():
        return json.loads(request(port, token, "/state", timeout=2)[1])

    def send(op, **fields):
        return json.loads(request(port, token, "/command", {"op": op, **fields}, timeout=2)[1])

    def wait(description, condition):
        return wait_for(description, timeout, processes, state, condition)

    def server_command(text):
        replies = state()["commandReplies"]
        send("command", text=text)
        result = wait(text, lambda sample: sample.get("commandReplies", 0) > replies)
        if not result["lastCommandSuccess"]:
            raise RuntimeError(f"{text} failed on BDS: {result['lastCommandOutput']}")

    initial = wait("initialized player on a settled terrain column",
                   lambda sample: all(sample.get(key) for key in ("connected", "initialized", "columnSettled", "onGround")))
    phases.append("playable")
    x, y, z = (math.floor(axis) for axis in initial["position"])
    floor = y + 6
    server_command(f"/fill {x - 10} {floor} {z - 10} {x + 10} {floor} {z + 10} minecraft:stone")
    start = [x + 0.5, floor + 1, z + 0.5]
    server_command(f"/tp @s {start[0]} {start[1]} {start[2]} 0 0")
    wait("standing on the test platform", lambda sample: sample.get("onGround")
         and math.dist(start, sample["position"]) < 0.15)

    send("input", actions=["key.forward"])
    try:
        walking = wait("two blocks of forward movement", lambda sample: math.dist(start, sample["position"]) >= 2)
    finally:
        send("release")
    moved = wait("movement settled", lambda sample: sample.get("tick", 0) >= walking["tick"] + 8)
    x, y, z = moved["position"]
    server_command(f"/testfor @s[x={x:.3f},y={y:.3f},z={z:.3f},r=0.75]")
    phases.append("server-confirmed movement")

    bx, by, bz = math.floor(x), floor, math.floor(z)
    target = [bx + 0.5, by + 1, bz + 0.5]
    server_command(f"/tp @s {target[0]} {target[1]} {target[2]} 0 0")
    wait("standing above the test block", lambda sample: sample.get("onGround")
         and math.dist(target, sample["position"]) < 0.1)
    send("probe", x=bx, y=by, z=bz)
    server_command(f"/setblock {bx} {by} {bz} minecraft:gold_block")
    wait("BDS block update", lambda sample: sample.get("probeLoaded") and sample.get("probeName") == "minecraft:gold_block")
    send("look", yaw=moved["yaw"], pitch=-89)
    wait("downward camera aim", lambda sample: sample.get("pitch", 0) <= -88)
    send("input", actions=["key.attack"], ticks=5)
    wait("block break in Perlin", lambda sample: sample.get("probeLoaded") and sample.get("probeName") == "minecraft:air")
    server_command(f"/testforblock {bx} {by} {bz} minecraft:air")
    phases.append("server-confirmed block interaction")


def run_case(case, args, folder, display, phases):
    version, protocol, archive = case
    server = folder / "server"
    server.mkdir()
    with zipfile.ZipFile(archive) as source:
        source.extractall(server)
    port = free_port()
    configure_server(server, port)
    server_log, client_log = folder / "bds.log", folder / "perlin.log"
    server_env = dict(os.environ)
    if args.wine:
        server_env.update(WINEPREFIX=str(args.wine_prefix), WINEDEBUG="-all")
        command = [str(args.wine), "bedrock_server.exe"]
    elif os.name == "nt":
        command = [str(server / "bedrock_server.exe")]
    else:
        executable = server / "bedrock_server"
        executable.chmod(0o755)
        server_env["LD_LIBRARY_PATH"] = str(server)
        command = [str(executable)]
    bds = launch(command, server, server_env, server_log, subprocess.PIPE)
    try:
        started = wait_for("BDS startup", args.timeout, [("BDS", bds)],
                           lambda: server_log.read_text(errors="replace"), lambda log: "Server started." in log)
        if not re.search(r"\bVersion: " + re.escape(version) + r"\s", started):
            raise RuntimeError(f"archive did not start BDS {version}")
        phases.append("BDS version verified")
        data = folder / "data"
        data.mkdir()
        if args.samples:
            shutil.copytree(args.samples, data / "bedrock-samples")
        (data / "options.json").write_text(json.dumps({
            "eulaAccepted": True, "maxFps": 60, "backgroundFps": 60, "renderDistance": 6,
            "bedrockSamplesDir": str(data / "bedrock-samples"), "discordPresence": False,
            "discordJoin": False, "autoUpdate": False,
        }))
        env = dict(os.environ, PERLIN_DATA_DIR=str(data), SDL_AUDIODRIVER="dummy")
        if display:
            env["DISPLAY"] = display
        control = free_port()
        client = launch([str(args.perlin), "--accept-eula", "--hidden", "--offline", "--name", PLAYER,
                         "--control-port", str(control), "--nethernet", "--join", f"http://127.0.0.1:{port}"],
                        args.perlin.parent, env, client_log)
        token = None
        try:
            token = wait_token(client_log, client, time.time() + args.timeout)
            if not token:
                raise RuntimeError(f"Perlin control did not start (exit={client.poll()})")
            processes = [("BDS", bds), ("Perlin", client)]
            markers = (("NetworkSettings threshold=", "network settings"),
                       (f"sending Login (protocol {protocol})", "wire protocol negotiated"),
                       ("ResourcePacksInfo (1 packs)", "fixture pack advertised"),
                       ("ResourcePackStack", "pack stack"),
                       ("StartGame gameVersion=", "world start"),
                       ("SetLocalPlayerAsInitialized", "player initialization"))
            for marker, phase in markers:
                wait_for(phase, args.timeout, processes, lambda: client_log.read_text(errors="replace"),
                         lambda log: marker in log)
                phases.append(phase)
            expect_pack(data)
            phases.append("downloaded resource pack payload verified")
            gameplay(control, token, processes, args.timeout, phases)
        finally:
            if token and client.poll() is None:
                try:
                    request(control, token, "/command", {"op": "shutdown"}, timeout=2)
                except OSError:
                    pass
            stop(client)
    finally:
        if bds.poll() is None:
            try:
                bds.stdin.write(b"stop\n")
                bds.stdin.flush()
            except OSError:
                pass
        bds.stdin.close()
        stop(bds)


def case_argument(value):
    match = re.fullmatch(r"(\d+\.\d+\.\d+\.\d+):(\d+)=(.+)", value)
    if not match:
        raise argparse.ArgumentTypeError("expected BDS_VERSION:PROTOCOL=ARCHIVE.zip")
    return match[1], int(match[2]), Path(match[3]).resolve()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("perlin", type=Path, help="Already built executable")
    cases = parser.add_mutually_exclusive_group(required=True)
    cases.add_argument("--case", action="append", type=case_argument, help="BDS_VERSION:PROTOCOL=ARCHIVE.zip")
    cases.add_argument("--cache", type=Path, help="Download and reuse the pinned matrix archives in this directory")
    parser.add_argument("--wine", type=Path, help="Wine executable for Windows BDS on macOS/Linux")
    parser.add_argument("--wine-prefix", type=Path, help="Dedicated disposable BDS Wine prefix")
    parser.add_argument("--samples", type=Path, help="Copy an existing bedrock-samples directory into the test profile")
    parser.add_argument("--timeout", type=int, default=90, help="Seconds allowed per phase")
    parser.add_argument("--out", type=Path, required=True, help="Directory for the JSON report and redacted logs")
    args = parser.parse_args()
    if bool(args.wine) != bool(args.wine_prefix) or (sys.platform == "darwin" and not args.wine):
        parser.error("provide --wine and --wine-prefix together; macOS requires Wine for BDS")
    args.perlin = args.perlin.resolve(strict=True)
    if args.wine:
        args.wine = args.wine.resolve(strict=True)
        args.wine_prefix = args.wine_prefix.resolve()
    if args.cache:
        distribution = "win" if args.wine or os.name == "nt" else "linux"
        try:
            args.case = matrix_cases(args.cache.resolve(), distribution)
        except (OSError, ValueError, KeyError) as error:
            parser.error(str(error))
    if args.timeout <= 0 or len({version for version, _, _ in args.case}) != len(args.case):
        parser.error("use a positive timeout and one archive per BDS version")
    args.out.mkdir(parents=True, exist_ok=True)
    display_proc, display = None, None
    if sys.platform.startswith("linux"):
        display_proc, display = start_display()
        if not display:
            parser.error("install Xvfb or set PERLIN_SMOKE_USE_DISPLAY=1 for the current X11 display")
    results = []
    try:
        for case in args.case:
            version, protocol, _ = case
            phases = []
            result = {"version": version, "protocol": protocol, "phases": phases}
            with tempfile.TemporaryDirectory(prefix="perlin-bds-smoke-") as temp:
                folder = Path(temp)
                try:
                    run_case(case, args, folder, display, phases)
                except (OSError, RuntimeError, ValueError, KeyError, zipfile.BadZipFile) as error:
                    result["error"] = str(error)
                for name in ("bds.log", "perlin.log"):
                    log = folder / name
                    if log.exists():
                        redacted = re.sub(r"(token=|X-Perlin-Token: |identity:)[0-9A-Za-z._-]+", r"\1[redacted]",
                                          log.read_text(errors="replace"))
                        redacted = re.sub(r"^\[discord\].*\n", "", redacted, flags=re.MULTILINE)
                        (args.out / f"{version}-{name}").write_text(redacted)
            results.append(result)
            print(f"BDS {version} ({protocol}): {result.get('error', 'passed')}", flush=True)
    finally:
        if display_proc:
            display_proc.terminate()
            display_proc.wait()
    (args.out / "report.json").write_text(json.dumps(results, indent=2) + "\n")
    return int(any("error" in result for result in results))


if __name__ == "__main__":
    sys.exit(main())
